package server

import (
	"bytes"
	"encoding/json"
	"golangsignaling/internal/storage"
	"regexp"
)

var archiveID = regexp.MustCompile(`^[A-Z2-7]{26}$`)

func (hub *Hub) archiveIdentity(client *Client, session string) (ClientInfo, *meetingSession, string) {
	hub.mu.RLock()
	user := client.auth.User
	valid := client.auth.Authed && !client.closing
	_, exists := hub.clients[client]
	hub.mu.RUnlock()
	if !valid || !exists {
		return ClientInfo{}, nil, "auth_required"
	}
	if hub.store == nil {
		return ClientInfo{}, nil, "storage_unavailable"
	}
	if !archiveID.MatchString(session) {
		return ClientInfo{}, nil, "bad_args"
	}
	rows, err := hub.store.Archives(user, 0, 1, session)
	if err != nil {
		return ClientInfo{}, nil, "storage_unavailable"
	}
	if len(rows) != 1 {
		return ClientInfo{}, nil, "archive_forbidden"
	}
	row := rows[0]
	return ClientInfo{User: user, Room: row.Room, Stream: row.Room + "_" + user, RTCSession: "archive"}, &meetingSession{MeetingSession: storage.MeetingSession{ID: row.ID, Room: row.Room, StartedMS: row.Started}, Owner: row.Owner, Archived: true}, ""
}
func (hub *Hub) archiveEditor(client *Client, meeting *meetingSession) bool {
	info, found, code := hub.archiveIdentity(client, meeting.ID)
	if code != "" {
		return false
	}
	hub.mu.RLock()
	live := client.meeting
	generation := ""
	if client.info != nil {
		generation = client.info.RTCSession
	}
	hub.mu.RUnlock()
	if live != nil && live.ID == meeting.ID {
		return hub.mayGenerateSummary(client, live, generation)
	}
	if found.Owner != info.User {
		return false
	}
	rows, err := hub.store.Archives(info.User, 0, 1, meeting.ID)
	return err == nil && len(rows) == 1 && rows[0].State != "active"
}
func (hub *Hub) aiIdentity(client *Client, query aiRequest) (ClientInfo, *meetingSession, string) {
	if query.Archive {
		if query.Operation != "summary" {
			return ClientInfo{}, nil, "bad_args"
		}
		info, meeting, code := hub.archiveIdentity(client, query.SessionID)
		if code == "" && info.Room != query.Room {
			code = "session_mismatch"
		}
		return info, meeting, code
	}
	return hub.chatIdentity(client, query.Room, query.SessionID)
}
func (hub *Hub) aiCurrent(client *Client, meeting *meetingSession) bool {
	if meeting.Archived {
		_, _, code := hub.archiveIdentity(client, meeting.ID)
		return code == ""
	}
	return hub.inMeeting(client, meeting)
}
func (hub *Hub) handleArchive(client *Client, raw []byte) {
	var request struct {
		Type          string `json:"type"`
		RequestID     string `json:"request_id"`
		Session       string `json:"session_id"`
		Section       string `json:"section"`
		Before        int64  `json:"before"`
		BeforeSession string `json:"before_session"`
		After         int64  `json:"after"`
		Thread        string `json:"thread_id"`
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.DisallowUnknownFields()
	fail := func(code string) {
		_ = client.sendJSON(map[string]any{"type": "archive_error", "request_id": request.RequestID, "session_id": request.Session, "code": code})
	}
	if decoder.Decode(&request) != nil || request.RequestID == "" || len(request.RequestID) > 128 || request.Before < 0 || request.After < 0 {
		fail("bad_args")
		return
	}
	hub.mu.RLock()
	user := client.auth.User
	valid := client.auth.Authed && !client.closing
	hub.mu.RUnlock()
	if !valid {
		fail("auth_required")
		return
	}
	if hub.store == nil {
		fail("storage_unavailable")
		return
	}
	if request.Type == "archive_list" {
		rows, err := hub.store.Archives(user, request.Before, 26, "", request.BeforeSession)
		if err != nil {
			fail("storage_unavailable")
			return
		}
		more := len(rows) > 25
		if more {
			rows = rows[:25]
		}
		_ = client.sendJSON(map[string]any{"type": "archive_list", "request_id": request.RequestID, "meetings": rows, "has_more": more})
		return
	}
	_, meeting, code := hub.archiveIdentity(client, request.Session)
	if code != "" {
		fail(code)
		return
	}
	var payload any
	var err error
	switch request.Section {
	case "chat":
		payload, err = hub.store.ReadChat(meeting.ID, request.After, nil, 50)
	case "transcript":
		payload, err = hub.store.ReadTranscript(meeting.ID, request.After, nil, 50)
	case "private":
		if request.Thread != "" && !privateAssistantID.MatchString(request.Thread) {
			fail("bad_args")
			return
		}
		if request.Thread == "" {
			payload, err = hub.store.ArchivePrivate(meeting.ID, user, request.Before)
		} else {
			payload, err = hub.store.ReadPrivateAssistant(meeting.ID, user, request.Thread, request.Before, 10)
		}
	case "documents":
		summaries, readErr := hub.store.ReadSummaries(meeting.ID, 5)
		if readErr != nil {
			err = readErr
			break
		}
		minutes, found, readErr := hub.store.ReadMinutes(meeting.ID)
		err = readErr
		var saved any
		if found {
			saved = minutes
		}
		payload = map[string]any{"summaries": summaries, "record": saved, "can_edit": hub.archiveEditor(client, meeting)}
	default:
		if request.Section != "" && request.Section != "overview" {
			fail("bad_args")
			return
		}
		members, readErr := hub.store.ArchiveMembers(meeting.ID)
		err = readErr
		payload = map[string]any{"members": members, "owner": meeting.Owner, "local_recordings_only": true}
	}
	if err != nil {
		fail("storage_unavailable")
		return
	}
	if identity, _, code := hub.archiveIdentity(client, meeting.ID); code != "" || identity.User != user {
		fail(code)
		return
	}
	_ = client.sendJSON(map[string]any{"type": "archive_detail", "request_id": request.RequestID, "session_id": meeting.ID, "section": request.Section, "data": payload})
}
