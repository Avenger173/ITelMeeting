package server

import (
	"bytes"
	"encoding/json"
	"errors"
	"golangsignaling/internal/storage"
)

type meetingMinutesStore interface {
	ReadMinutes(string) (storage.MinutesView, bool, error)
	SaveMinutes(storage.MeetingSession, storage.MinutesUpdate) (storage.MinutesView, bool, error)
}

func (hub *Hub) handleMinutes(client *Client, raw []byte) {
	var request struct {
		Type      string                 `json:"type"`
		RequestID string                 `json:"request_id"`
		Room      string                 `json:"room"`
		SessionID string                 `json:"session_id"`
		Archive   bool                   `json:"archive,omitempty"`
		Update    *storage.MinutesUpdate `json:"update,omitempty"`
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.DisallowUnknownFields()
	err := decoder.Decode(&request)
	info, meeting, code := hub.chatIdentity(client, request.Room, request.SessionID)
	if request.Archive {
		info, meeting, code = hub.archiveIdentity(client, request.SessionID)
		if code == "" && meeting.Room != request.Room {
			code = "session_mismatch"
		}
	}
	fail := func(code string) {
		_ = client.sendJSON(map[string]any{"type": "meeting_minutes_error", "request_id": request.RequestID, "room": request.Room, "session_id": request.SessionID, "code": code})
	}
	if err != nil || request.RequestID == "" || len(request.RequestID) > 128 || request.SessionID == "" {
		code = "bad_args"
	}
	if code == "" && hub.minutesStore == nil {
		code = "minutes_storage_unavailable"
	}
	if code != "" {
		fail(code)
		return
	}
	writing := request.Type == "meeting_minutes_save"
	if (writing && (request.Update == nil || !request.Update.Document.Valid() || request.Update.BaseRevision < 0 || request.Update.BaseRevision >= 9007199254740991 || request.Update.SummaryID < 1 || request.Update.SummaryID > 9007199254740991)) || (!writing && request.Update != nil) {
		fail("bad_args")
		return
	}
	meeting.mu.Lock()
	if !hub.aiCurrent(client, meeting) {
		meeting.mu.Unlock()
		return
	}
	var view storage.MinutesView
	var found, cached bool
	if writing {
		if !hub.mayGenerateSummary(client, meeting, info.RTCSession) {
			meeting.mu.Unlock()
			fail("minutes_forbidden")
			return
		}
		request.Update.ActorUser = info.User
		request.Update.RequestKey = summaryRequestKey(info.User, info.RTCSession, request.RequestID)
		view, cached, err = hub.minutesStore.SaveMinutes(meeting.MeetingSession, *request.Update)
		found = err == nil
	} else {
		view, found, err = hub.minutesStore.ReadMinutes(meeting.ID)
	}
	meeting.mu.Unlock()
	if !hub.aiCurrent(client, meeting) {
		return
	}
	if err != nil {
		code = "minutes_storage_unavailable"
		switch {
		case errors.Is(err, storage.ErrMinutesConflict):
			code = "minutes_conflict"
		case errors.Is(err, storage.ErrMinutesRequestConflict):
			code = "minutes_request_conflict"
		case errors.Is(err, storage.ErrMinutesSource):
			code = "minutes_source_unavailable"
		}
		fail(code)
		return
	}
	var document any
	if found {
		document = view
	}
	kind := "meeting_minutes"
	if writing {
		kind = "meeting_minutes_saved"
	}
	_ = client.sendJSON(map[string]any{"type": kind, "request_id": request.RequestID, "room": meeting.Room, "session_id": meeting.ID, "record": document, "cached": cached})
	if writing && !cached {
		hub.notifyMinutes(meeting, view.Minutes.Revision)
	}
}

func (hub *Hub) notifyMinutes(meeting *meetingSession, revision int64) {
	hub.mu.RLock()
	clients := []*Client{}
	for client := range hub.clients {
		if !client.closing && client.meeting != nil && client.meeting.ID == meeting.ID && client.info != nil && !hub.memberBlockedLocked(meeting.Room, client.info.User) {
			clients = append(clients, client)
		}
	}
	hub.mu.RUnlock()
	for _, client := range clients {
		_ = client.sendJSON(map[string]any{"type": "meeting_minutes_updated", "room": meeting.Room, "session_id": meeting.ID, "revision": revision})
	}
}
