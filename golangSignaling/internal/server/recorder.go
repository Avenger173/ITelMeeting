package server

import (
	"context"
	"crypto/rand"
	"encoding/json"
	"log"
	"net/http"
	"time"

	"github.com/golang-jwt/jwt/v5"
)

type recorderRun struct {
	startCancel context.CancelFunc
	id          string
	meeting     *meetingSession
	worker      *Client
	state       string
	timer       *time.Timer
	requests    map[uint64]context.CancelFunc
}

type recorderControl struct {
	RunID     string `json:"run_id,omitempty"`
	Type      string `json:"type"`
	Action    string `json:"action"`
	RequestID string `json:"request_id"`
}

type recorderMember struct {
	User       string `json:"user"`
	Stream     string `json:"stream"`
	Generation string `json:"generation"`
	Audio      bool   `json:"audio"`
}

func (h *Hub) recorderMembersLocked(run *recorderRun) []recorderMember {
	members := []recorderMember{}
	for client := range h.clients {
		if client.meeting == run.meeting && client.info != nil && !client.closing && !h.memberBlockedLocked(run.meeting.Room, client.info.User) {
			members = append(members, recorderMember{User: client.info.User, Stream: client.info.Stream, Generation: client.info.RTCSession, Audio: client.info.Audio})
		}
	}
	return members
}

func (h *Hub) stopRecorderLocked(room string) {
	run := h.recorders[room]
	if run == nil {
		return
	}
	delete(h.recorders, room)
	if run.startCancel != nil {
		run.startCancel()
	}
	if run.timer != nil {
		run.timer.Stop()
	}
	for _, cancel := range run.requests {
		cancel()
	}
	if run.worker != nil {
		worker := run.worker
		go func() {
			_ = worker.conn.Close()
			if h.rtcAdmin != nil {
				ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
				defer cancel()
				if err := h.rtcAdmin.RemoveParticipant(ctx, room, "__sm_recorder_"+run.id); err != nil {
					log.Printf("[RTC recorder] SFU removal not confirmed room=%q", room)
				}
			}
		}()
	}
}

func (h *Hub) prepareRecorder(client *Client, action string) (map[string]any, string) {
	return h.prepareRecorderRun(client, action, "")
}

func (h *Hub) prepareRecorderRun(client *Client, action, expectedRun string) (map[string]any, string) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if client.closing || !client.auth.Authed || client.info == nil || client.meeting == nil || client.info.User != client.auth.User {
		return nil, "not_joined"
	}
	room := client.info.Room
	if h.roomHostStream[room] != client.info.Stream || h.memberBlockedLocked(room, client.info.User) {
		return nil, "forbidden"
	}
	if action == "stop" {
		if run := h.recorders[room]; run != nil && expectedRun != "" && run.id != expectedRun {
			return nil, "stale_recorder"
		}
		h.stopRecorderLocked(room)
		return map[string]any{"type": "recorder_result", "state": "off", "room": room}, ""
	}
	if action != "prepare" {
		return nil, "bad_action"
	}
	if !h.rtc.RecorderEnabled {
		return nil, "recorder_disabled"
	}
	if !h.rtc.Enabled || !h.rtc.AdmissionEnabled {
		return nil, "admission_required"
	}
	if h.recorders[room] != nil {
		return nil, "recorder_busy"
	}
	run := &recorderRun{id: rand.Text(), meeting: client.meeting, state: "awaiting_worker", requests: make(map[uint64]context.CancelFunc)}
	metadata, _ := json.Marshal(map[string]string{"smartmeet_recorder": run.id, "smartmeet_meeting": run.meeting.ID})
	now := time.Now()
	claims := jwt.MapClaims{
		"iss": h.rtc.APIKey, "sub": "__sm_recorder_" + run.id, "iat": now.Unix(), "nbf": now.Add(-5 * time.Second).Unix(),
		"exp": now.Add(5 * time.Minute).Unix(), "jti": rand.Text(), "metadata": string(metadata),
		"video": map[string]any{"roomJoin": true, "room": room, "canPublish": false, "canSubscribe": true, "canPublishData": false, "canUpdateOwnMetadata": false, "hidden": true},
	}
	token, err := jwt.NewWithClaims(jwt.SigningMethodHS256, claims).SignedString([]byte(h.rtc.APISecret))
	if err != nil {
		return nil, "unavailable"
	}
	h.recorders[room] = run
	run.timer = time.AfterFunc(30*time.Second, func() {
		h.mu.Lock()
		if h.recorders[room] == run && run.worker == nil {
			h.stopRecorderLocked(room)
		}
		h.mu.Unlock()
		h.broadcastMembers(room)
	})
	return map[string]any{"type": "recorder_grant", "run_id": run.id, "room": room, "session_id": run.meeting.ID, "url": h.rtc.URL, "token": token}, ""
}

func (h *Hub) handleRecorderControl(client *Client, request recorderControl) {
	response, code := h.prepareRecorderRun(client, request.Action, request.RunID)
	if code != "" {
		_ = client.sendJSON(map[string]any{"type": "recorder_error", "code": code, "request_id": request.RequestID, "msg": "记录器操作未完成，请检查主持权限与媒体准入状态"})
		return
	}
	if h.ai.Enabled && request.Action == "prepare" {
		h.startManagedRecorder(client, request.RequestID, response)
		h.broadcastMembers(response["room"].(string))
		return
	}
	response["request_id"] = request.RequestID
	_ = client.sendJSON(response)
	h.broadcastMembers(response["room"].(string))
}

func (hub *Hub) startManagedRecorder(client *Client, requestID string, grant map[string]any) {
	room, runID := grant["room"].(string), grant["run_id"].(string)
	ctx, cancel := context.WithTimeout(context.Background(), 8*time.Second)
	hub.mu.Lock()
	run := hub.recorders[room]
	if run == nil || run.id != runID {
		hub.mu.Unlock()
		cancel()
		return
	}
	run.startCancel = cancel
	hub.mu.Unlock()
	payload := map[string]any{"signal_url": hub.ai.WorkerSignalURL}
	for _, field := range []string{"run_id", "session_id", "room", "url", "token"} {
		payload[field] = grant[field]
	}
	go func() {
		defer cancel()
		data, status, err := hub.internalPost(ctx, hub.ai.MeetingURL+"/recorders", payload)
		var result struct {
			RunID string `json:"run_id"`
			State string `json:"state"`
		}
		accepted := err == nil && status == http.StatusAccepted && json.Unmarshal(data, &result) == nil && result.RunID == runID && (result.State == "starting" || result.State == "running")
		hub.mu.Lock()
		if hub.recorders[room] != run {
			hub.mu.Unlock()
			return
		}
		if !accepted {
			hub.stopRecorderLocked(room)
		}
		hub.mu.Unlock()
		if accepted {
			_ = client.sendJSON(map[string]any{"type": "recorder_result", "state": "starting", "managed": true, "run_id": runID, "room": room, "session_id": run.meeting.ID, "request_id": requestID})
		} else {
			_ = client.sendJSON(map[string]any{"type": "recorder_error", "code": "server_recorder_unavailable", "request_id": requestID})
		}
		hub.broadcastMembers(room)
	}()
}

func (h *Hub) recorderForClaimsLocked(claims *admissionClaims) *recorderRun {
	if !h.rtc.RecorderEnabled {
		return nil
	}
	var metadata struct {
		Run     string `json:"smartmeet_recorder"`
		Meeting string `json:"smartmeet_meeting"`
	}
	if json.Unmarshal([]byte(claims.Metadata), &metadata) != nil {
		return nil
	}
	run := h.recorders[claims.Video.Room]
	if run == nil || run.id != metadata.Run || run.meeting.ID != metadata.Meeting || h.roomMeetings[run.meeting.Room] != run.meeting || claims.Subject != "__sm_recorder_"+run.id {
		return nil
	}
	if claims.Video.CanPublish || claims.Video.CanPublishData || !claims.Video.CanSubscribe {
		return nil
	}
	return run
}

func (h *Hub) handleRecorderAttach(client *Client, raw string) {
	claims, valid := h.parseAdmissionToken(raw)
	h.mu.Lock()
	var run *recorderRun
	if valid && !client.auth.Authed && client.info == nil && client.recorder == nil && !client.closing {
		run = h.recorderForClaimsLocked(claims)
		if run != nil && run.worker != nil {
			run = nil
		}
	}
	if run == nil {
		h.mu.Unlock()
		_ = client.sendJSON(map[string]string{"type": "recorder_error", "code": "attach_denied"})
		_ = client.conn.Close()
		return
	}
	run.worker, client.recorder, run.state = client, run, "connecting"
	if run.timer != nil {
		run.timer.Stop()
	}
	run.timer = time.AfterFunc(20*time.Second, func() {
		h.mu.Lock()
		if h.recorders[run.meeting.Room] == run && run.state == "connecting" {
			h.stopRecorderLocked(run.meeting.Room)
		}
		h.mu.Unlock()
		h.broadcastMembers(run.meeting.Room)
	})
	members := h.recorderMembersLocked(run)
	h.mu.Unlock()
	_ = client.sendJSON(map[string]any{"type": "recorder_ready", "run_id": run.id, "members": members})
	h.broadcastMembers(run.meeting.Room)
}

func (h *Hub) recorderMessage(client *Client, raw []byte) {
	var envelope struct {
		Type string `json:"type"`
	}
	if json.Unmarshal(raw, &envelope) == nil && envelope.Type == "recorder_record" {
		h.handleTranscriptSubmission(client, raw)
		return
	}
	var message struct {
		Type  string `json:"type"`
		Run   string `json:"run_id"`
		State string `json:"state"`
	}
	if json.Unmarshal(raw, &message) != nil {
		return
	}
	h.mu.Lock()
	run := client.recorder
	if run == nil || h.recorders[run.meeting.Room] != run || message.Run != run.id {
		h.mu.Unlock()
		return
	}
	if message.Type != "recorder_status" || (message.State != "receiving" && message.State != "failed") {
		h.mu.Unlock()
		return
	}
	if message.State == "failed" {
		h.stopRecorderLocked(run.meeting.Room)
	} else {
		run.state = "receiving"
		if run.timer != nil {
			run.timer.Stop()
		}
	}
	h.mu.Unlock()
	h.broadcastMembers(run.meeting.Room)
}

func (h *Hub) admitRecorderLocked(request *http.Request, claims *admissionClaims) (*http.Request, func(), bool) {
	run := h.recorderForClaimsLocked(claims)
	if run == nil || run.worker == nil || len(run.requests) >= 4 {
		return nil, nil, false
	}
	ctx, cancel := context.WithCancel(request.Context())
	h.rtcRequestSequence++
	id := h.rtcRequestSequence
	run.requests[id] = cancel
	cleanup := func() { cancel(); h.mu.Lock(); delete(run.requests, id); h.mu.Unlock() }
	return request.WithContext(ctx), cleanup, true
}
