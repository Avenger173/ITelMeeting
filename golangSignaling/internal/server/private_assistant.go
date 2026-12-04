package server

import (
	"encoding/json"
	"errors"
	"regexp"
	"unicode/utf8"

	"golangsignaling/internal/storage"
)

type privateAssistantStore interface {
	SavePrivateAssistant(storage.MeetingSession, string, storage.PrivateAssistantTurn) (storage.PrivateAssistantTurn, error)
	ReadPrivateAssistant(string, string, string, int64, int) (storage.PrivateAssistantPage, error)
}

type privateAssistantRequest struct {
	Type      string `json:"type"`
	Room      string `json:"room"`
	SessionID string `json:"session_id"`
	RequestID string `json:"request_id"`
	BeforeID  int64  `json:"before_id"`
	Limit     int    `json:"limit"`
	storage.PrivateAssistantTurn
}

var privateAssistantID = regexp.MustCompile(`^[a-f0-9]{32}$`)

func (hub *Hub) handlePrivateAssistant(client *Client, raw []byte) {
	var request privateAssistantRequest
	if json.Unmarshal(raw, &request) != nil {
		return
	}
	info, meeting, code := hub.chatIdentity(client, request.Room, request.SessionID)
	saving := request.Type == "assistant_private_save"
	fail := func(code string) {
		kind := "assistant_private_history_error"
		if saving {
			kind = "assistant_private_save_error"
		}
		_ = client.sendJSON(map[string]any{"type": kind, "code": code, "request_id": request.RequestID, "room": request.Room, "session_id": request.SessionID})
	}
	if code == "" && (request.SessionID == "" || request.RequestID == "" || len(request.RequestID) > 128) {
		code = "bad_args"
	}
	if code == "" && saving && (!privateAssistantID.MatchString(request.ThreadID) || !privateAssistantID.MatchString(request.TurnID) || !utf8.ValidString(request.Question) || !utf8.ValidString(request.Answer) || utf8.RuneCountInString(request.Question) < 1 || utf8.RuneCountInString(request.Question) > 2000 || utf8.RuneCountInString(request.Answer) < 1 || utf8.RuneCountInString(request.Answer) > 32000 || len(request.Provider) > 128 || len(request.Model) > 128) {
		code = "bad_args"
	}
	if code == "" && !saving && ((request.ThreadID != "" && !privateAssistantID.MatchString(request.ThreadID)) || request.BeforeID < 0 || (request.ThreadID == "" && request.BeforeID != 0) || request.Limit < 0 || request.Limit > 10) {
		code = "bad_args"
	}
	if code == "" && hub.privateStore == nil {
		code = "storage_unavailable"
	}
	if code != "" {
		fail(code)
		return
	}
	meeting.mu.Lock()
	if !hub.inMeeting(client, meeting) {
		meeting.mu.Unlock()
		fail("not_joined")
		return
	}
	var payload any
	var err error
	if saving {
		var saved storage.PrivateAssistantTurn
		saved, err = hub.privateStore.SavePrivateAssistant(meeting.MeetingSession, info.User, request.PrivateAssistantTurn)
		payload = map[string]any{"type": "assistant_private_saved", "request_id": request.RequestID, "room": meeting.Room, "session_id": meeting.ID, "turn_id": saved.TurnID, "thread_id": saved.ThreadID, "id": saved.ID}
	} else {
		limit := request.Limit
		if limit == 0 {
			limit = 10
		}
		var page storage.PrivateAssistantPage
		page, err = hub.privateStore.ReadPrivateAssistant(meeting.ID, info.User, request.ThreadID, request.BeforeID, limit)
		payload = struct {
			Type      string `json:"type"`
			RequestID string `json:"request_id"`
			Room      string `json:"room"`
			SessionID string `json:"session_id"`
			storage.PrivateAssistantPage
		}{"assistant_private_history", request.RequestID, meeting.Room, meeting.ID, page}
	}
	meeting.mu.Unlock()
	if !hub.inMeeting(client, meeting) {
		return
	}
	if err != nil {
		code = "storage_unavailable"
		if errors.Is(err, storage.ErrPrivateAssistantConflict) {
			code = "turn_conflict"
		}
		fail(code)
		return
	}
	_ = client.sendJSON(payload)
}
