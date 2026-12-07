package server

import (
	"crypto/rand"
	"crypto/sha256"
	"encoding/json"
	"io"
	"net/http"
	"strconv"
	"strings"
	"time"
)

type agentGrant struct {
	client     *Client
	room       string
	session    string
	generation string
	expires    time.Time
	archived   bool
	user       string
}

func (hub *Hub) revokeAgentGrants(client *Client) {
	hub.mu.Lock()
	defer hub.mu.Unlock()
	for identity, grant := range hub.agentGrants {
		if grant.client == client {
			delete(hub.agentGrants, identity)
		}
	}
}

func (hub *Hub) issueAgentGrant(client *Client) (map[string]any, string) {
	return hub.issueAgentGrantFor(client, nil, "")
}

func (hub *Hub) issueAgentGrantFor(client *Client, expected *meetingSession, generation string) (map[string]any, string) {
	if expected != nil && expected.Archived {
		if !hub.archiveEditor(client, expected) {
			return nil, "meeting_access_expired"
		}
		hub.mu.Lock()
		defer hub.mu.Unlock()
		token := rand.Text() + rand.Text()
		hub.agentGrants[sha256.Sum256([]byte(token))] = agentGrant{client: client, room: expected.Room, session: expected.ID, expires: time.Now().Add(5 * time.Minute), archived: true, user: client.auth.User}
		return map[string]any{"token": token}, ""
	}
	hub.mu.Lock()
	defer hub.mu.Unlock()
	if _, exists := hub.clients[client]; !exists || client.closing || !client.auth.Authed || client.info == nil || client.meeting == nil {
		return nil, "not_joined"
	}
	info := client.info
	if expected != nil && (client.meeting != expected || info.RTCSession != generation) {
		return nil, "meeting_access_expired"
	}
	if info.User != client.auth.User || hub.memberBlockedLocked(info.Room, info.User) {
		return nil, "forbidden"
	}
	now := time.Now()
	for identity, grant := range hub.agentGrants {
		if !now.Before(grant.expires) || grant.client == client || grant.client.closing || (!grant.archived && grant.client.info == nil) {
			delete(hub.agentGrants, identity)
		}
	}
	if len(hub.agentGrants) >= 512 {
		return nil, "agent_capacity_reached"
	}
	token := rand.Text() + rand.Text()
	grant := agentGrant{client: client, room: info.Room, session: client.meeting.ID, generation: info.RTCSession, expires: now.Add(5 * time.Minute)}
	hub.agentGrants[sha256.Sum256([]byte(token))] = grant
	return map[string]any{"type": "agent_grant", "token": token, "room": info.Room, "session_id": grant.session, "user": info.User, "expires_at": grant.expires.Unix()}, ""
}

func (hub *Hub) handleAgentGrant(client *Client, requestID string) {
	if requestID == "" || len(requestID) > 128 {
		_ = client.sendJSON(map[string]any{"type": "agent_error", "code": "bad_args", "request_id": requestID})
		return
	}
	response, code := hub.issueAgentGrant(client)
	if code != "" {
		response = map[string]any{"type": "agent_error", "code": code}
	}
	response["request_id"] = requestID
	_ = client.sendJSON(response)
}

func (hub *Hub) currentAgentGrant(request *http.Request) (agentGrant, *meetingSession, bool) {
	header := request.Header.Get("Authorization")
	if !strings.HasPrefix(header, "Bearer ") || len(header) != 7+52 {
		return agentGrant{}, nil, false
	}
	hub.mu.RLock()
	grant, exists := hub.agentGrants[sha256.Sum256([]byte(strings.TrimPrefix(header, "Bearer ")))]
	hub.mu.RUnlock()
	if !exists || !time.Now().Before(grant.expires) {
		return grant, nil, false
	}
	if grant.archived {
		info, meeting, code := hub.archiveIdentity(grant.client, grant.session)
		return grant, meeting, code == "" && info.User == grant.user
	}
	info, meeting, code := hub.chatIdentity(grant.client, grant.room, grant.session)
	return grant, meeting, code == "" && info.RTCSession == grant.generation
}

func agentJSON(writer http.ResponseWriter, status int, payload any) {
	writer.Header().Set("Content-Type", "application/json; charset=utf-8")
	writer.Header().Set("Cache-Control", "no-store")
	writer.WriteHeader(status)
	_ = json.NewEncoder(writer).Encode(payload)
}

func (hub *Hub) ServeAgent(writer http.ResponseWriter, request *http.Request) {
	_ = http.NewResponseController(writer).SetWriteDeadline(time.Now().Add(10 * time.Second))
	grant, meeting, allowed := hub.currentAgentGrant(request)
	if !allowed {
		agentJSON(writer, http.StatusUnauthorized, map[string]string{"error": "meeting_access_expired"})
		return
	}
	if request.URL.Path == "/agent/session" && request.Method == http.MethodGet {
		agentJSON(writer, http.StatusOK, map[string]string{"room": grant.room, "session_id": grant.session})
		return
	}
	if request.URL.Path != "/agent/records" || request.Method != http.MethodPost {
		agentJSON(writer, http.StatusMethodNotAllowed, map[string]string{"error": "method_not_allowed"})
		return
	}
	_ = http.NewResponseController(writer).SetReadDeadline(time.Now().Add(5 * time.Second))
	var query struct {
		Source     string `json:"source"`
		Position   string `json:"position"`
		AfterSeq   int64  `json:"after_seq"`
		ThroughSeq *int64 `json:"through_seq"`
		Limit      int    `json:"limit"`
	}
	decoder := json.NewDecoder(http.MaxBytesReader(writer, request.Body, 4096))
	decoder.DisallowUnknownFields()
	if decoder.Decode(&query) != nil || decoder.Decode(&struct{}{}) != io.EOF || (query.Source != "chat" && query.Source != "transcript") || (query.Position != "recent" && query.Position != "after") || query.AfterSeq < 0 || query.Limit < 1 || query.Limit > 20 || (query.ThroughSeq != nil && (*query.ThroughSeq < 0 || (query.Position == "after" && query.AfterSeq > *query.ThroughSeq))) {
		agentJSON(writer, http.StatusBadRequest, map[string]string{"error": "invalid_record_query"})
		return
	}
	rows := []map[string]any{}
	var highWater, next int64
	var hasMore bool
	invalidSnapshot := false
	meeting.mu.Lock()
	freezeSnapshot := func(current int64) int64 {
		if query.ThroughSeq == nil {
			return current
		}
		if *query.ThroughSeq > current {
			invalidSnapshot = true
		}
		return min(current, *query.ThroughSeq)
	}
	appendRow := func(prefix string, seq int64, user, kind, content string, stamp int64) {
		characters := []rune(content)
		truncated := len(characters) > 800
		if truncated {
			content = string(characters[:800])
		}
		rows = append(rows, map[string]any{"id": prefix + strconv.FormatInt(seq, 10), "user": user, "kind": kind, "text": content, "time_ms": stamp, "truncated": truncated})
	}
	var err error
	if query.Source == "chat" && hub.chatStore != nil {
		first, readErr := hub.chatStore.ReadChat(meeting.ID, 0, nil, 1)
		err = readErr
		if err == nil {
			highWater = freezeSnapshot(first.ThroughSeq)
			if query.Position == "recent" {
				query.AfterSeq = max(int64(0), highWater-int64(query.Limit))
			}
			result, readErr := hub.chatStore.ReadChat(meeting.ID, query.AfterSeq, &highWater, query.Limit)
			err = readErr
			next, hasMore = result.NextSeq, result.HasMore
			for _, record := range result.Messages {
				appendRow("C", record.Seq, record.User, "chat", record.Content, record.TS)
			}
		}
	} else if query.Source == "transcript" && hub.transcriptStore != nil {
		first, readErr := hub.transcriptStore.ReadTranscript(meeting.ID, 0, nil, 1)
		err = readErr
		if err == nil {
			highWater = freezeSnapshot(first.ThroughSeq)
			if query.Position == "recent" {
				query.AfterSeq = max(int64(0), highWater-int64(query.Limit))
			}
			result, readErr := hub.transcriptStore.ReadTranscript(meeting.ID, query.AfterSeq, &highWater, query.Limit)
			err = readErr
			next, hasMore = result.NextSeq, result.HasMore
			for _, record := range result.Messages {
				appendRow("T", record.Seq, record.User, record.Kind, record.Content, record.StartMS)
			}
		}
	} else {
		meeting.mu.Unlock()
		agentJSON(writer, http.StatusServiceUnavailable, map[string]string{"error": "records_unavailable"})
		return
	}
	meeting.mu.Unlock()
	if invalidSnapshot {
		agentJSON(writer, http.StatusBadRequest, map[string]string{"error": "invalid_record_snapshot"})
		return
	}
	if err != nil {
		agentJSON(writer, http.StatusServiceUnavailable, map[string]string{"error": "records_unavailable"})
		return
	}
	if _, _, stillAllowed := hub.currentAgentGrant(request); !stillAllowed {
		agentJSON(writer, http.StatusUnauthorized, map[string]string{"error": "meeting_access_expired"})
		return
	}
	agentJSON(writer, http.StatusOK, map[string]any{"session_id": meeting.ID, "source": query.Source, "records": rows, "from_seq": query.AfterSeq, "through_seq": highWater, "next_seq": next, "has_more": hasMore, "has_earlier": query.AfterSeq > 0})
}
