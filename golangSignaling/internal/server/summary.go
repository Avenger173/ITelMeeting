package server

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"regexp"
	"strconv"
	"strings"
	"unicode/utf8"

	"golangsignaling/internal/storage"
)

type meetingSummaryStore interface {
	FindSummary(string, string) (storage.StageSummary, bool, error)
	SaveSummary(storage.MeetingSession, storage.StageSummary) (storage.StageSummary, error)
	ReadSummaries(string, int) ([]storage.StageSummary, error)
}

var summaryInlineCitation = regexp.MustCompile(`\[[CT][0-9]+\]`)

func (hub *Hub) mayGenerateSummary(client *Client, meeting *meetingSession, generation string) bool {
	if meeting != nil && meeting.Archived {
		return hub.archiveEditor(client, meeting)
	}
	hub.mu.RLock()
	defer hub.mu.RUnlock()
	if meeting == nil || client.closing || !client.auth.Authed || client.meeting != meeting || client.info == nil || client.info.User != client.auth.User || client.info.RTCSession != generation || hub.memberBlockedLocked(meeting.Room, client.info.User) {
		return false
	}
	_, cohost := hub.roomCoHosts[meeting.Room][client.info.Stream]
	return hub.roomHostStream[meeting.Room] == client.info.Stream || cohost
}

func summaryRequestKey(user, generation, request string) string {
	digest := sha256.Sum256([]byte(user + "\x00" + generation + "\x00" + request))
	return hex.EncodeToString(digest[:])
}

func validateSummary(record storage.StageSummary) bool {
	if len(record.Provider) > 128 || len(record.Model) > 128 || len(record.Coverage) != 2 {
		return false
	}
	coverage := map[byte]storage.SummaryCoverage{}
	for _, item := range record.Coverage {
		prefix := byte('C')
		if item.Source == "transcript" {
			prefix = 'T'
		} else if item.Source != "chat" {
			return false
		}
		if _, exists := coverage[prefix]; exists {
			return false
		}
		if item.ThroughSeq < 0 || item.ThroughSeq > 9007199254740991 || item.ReadRecords < 0 || item.ReadRecords > item.ThroughSeq || item.MissingRecords != item.ThroughSeq-item.ReadRecords || item.Complete != (item.ReadRecords == item.ThroughSeq) || item.TruncatedRecords < 0 || item.TruncatedRecords > item.ReadRecords || item.GapRecords < 0 || item.GapRecords > item.ReadRecords || (item.TextComplete && (!item.Complete || item.TruncatedRecords != 0)) {
			return false
		}
		coverage[prefix] = item
	}
	references := map[string]bool{}
	for _, group := range record.Summary.Groups() {
		if group == nil || len(group) > 3 {
			return false
		}
		for _, point := range group {
			if strings.TrimSpace(point.Text) == "" || !utf8.ValidString(point.Text) || utf8.RuneCountInString(point.Text) > 180 || summaryInlineCitation.MatchString(point.Text) || len(point.Refs) < 1 || len(point.Refs) > 4 {
				return false
			}
			for _, identity := range point.Refs {
				if len(identity) < 2 || (identity[0] != 'C' && identity[0] != 'T') || identity[1] == '0' {
					return false
				}
				for _, digit := range identity[1:] {
					if digit < '0' || digit > '9' {
						return false
					}
				}
				sequence, err := strconv.ParseInt(identity[1:], 10, 64)
				if err != nil || sequence < 1 || sequence > coverage[identity[0]].ThroughSeq {
					return false
				}
				references[identity] = true
			}
		}
	}
	return len(references) > 0 && len(references) <= 20
}

func (hub *Hub) summaryReply(client *Client, query aiRequest, record storage.StageSummary, cached bool) {
	_ = client.sendJSON(map[string]any{"type": "ai_summary", "request_id": query.RequestID, "room": query.Room, "session_id": query.SessionID, "thread_id": query.ThreadID, "summary": record, "cached": cached})
}

func (hub *Hub) saveSummaryReply(client *Client, query aiRequest, info ClientInfo, meeting *meetingSession, reply map[string]json.RawMessage) (storage.StageSummary, string) {
	var ok bool
	var status string
	var validation struct {
		CitationStatus string `json:"citation_status"`
	}
	_ = json.Unmarshal(reply["ok"], &ok)
	_ = json.Unmarshal(reply["answer_status"], &status)
	_ = json.Unmarshal(reply["validation"], &validation)
	if status == "insufficient_evidence" {
		return storage.StageSummary{}, "summary_insufficient_evidence"
	}
	if !ok || status != "answered" || validation.CitationStatus != "valid" {
		return storage.StageSummary{}, "summary_validation_failed"
	}
	record := storage.StageSummary{RequestKey: summaryRequestKey(info.User, info.RTCSession, query.RequestID), ActorUser: info.User}
	decoder := json.NewDecoder(bytes.NewReader(reply["summary"]))
	decoder.DisallowUnknownFields()
	if decoder.Decode(&record.Summary) != nil || json.Unmarshal(reply["coverage"], &record.Coverage) != nil || json.Unmarshal(reply["provider"], &record.Provider) != nil || json.Unmarshal(reply["model"], &record.Model) != nil || !validateSummary(record) {
		return record, "summary_validation_failed"
	}
	meeting.mu.Lock()
	defer meeting.mu.Unlock()
	if !hub.mayGenerateSummary(client, meeting, info.RTCSession) {
		return record, "summary_forbidden"
	}
	saved, err := hub.summaryStore.SaveSummary(meeting.MeetingSession, record)
	if errors.Is(err, storage.ErrSummaryEvidence) {
		return record, "summary_validation_failed"
	}
	if err != nil {
		return record, "summary_storage_unavailable"
	}
	return saved, ""
}

func (hub *Hub) notifySummary(meeting *meetingSession, identity int64) {
	hub.mu.RLock()
	clients := []*Client{}
	for client := range hub.clients {
		if !client.closing && client.meeting != nil && client.meeting.ID == meeting.ID && client.info != nil && !hub.memberBlockedLocked(meeting.Room, client.info.User) {
			clients = append(clients, client)
		}
	}
	hub.mu.RUnlock()
	for _, client := range clients {
		_ = client.sendJSON(map[string]any{"type": "meeting_summary_updated", "room": meeting.Room, "session_id": meeting.ID, "id": identity})
	}
}

func (hub *Hub) handleSummaryHistory(client *Client, raw []byte) {
	var request struct {
		Type      string `json:"type"`
		RequestID string `json:"request_id"`
		Room      string `json:"room"`
		SessionID string `json:"session_id"`
		Archive   bool   `json:"archive,omitempty"`
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.DisallowUnknownFields()
	err := decoder.Decode(&request)
	_, meeting, code := hub.chatIdentity(client, request.Room, request.SessionID)
	if request.Archive {
		_, meeting, code = hub.archiveIdentity(client, request.SessionID)
		if code == "" && meeting.Room != request.Room {
			code = "session_mismatch"
		}
	}
	if err != nil || request.RequestID == "" || len(request.RequestID) > 128 || request.SessionID == "" {
		code = "bad_args"
	}
	if code == "" && hub.summaryStore == nil {
		code = "summary_storage_unavailable"
	}
	fail := func(code string) {
		_ = client.sendJSON(map[string]any{"type": "meeting_summary_error", "code": code, "request_id": request.RequestID, "room": request.Room, "session_id": request.SessionID})
	}
	if code != "" {
		fail(code)
		return
	}
	meeting.mu.Lock()
	if !hub.aiCurrent(client, meeting) {
		meeting.mu.Unlock()
		return
	}
	records, err := hub.summaryStore.ReadSummaries(meeting.ID, 5)
	meeting.mu.Unlock()
	if !hub.aiCurrent(client, meeting) {
		return
	}
	if err != nil {
		fail("summary_storage_unavailable")
		return
	}
	_ = client.sendJSON(map[string]any{"type": "meeting_summary_history", "request_id": request.RequestID, "room": meeting.Room, "session_id": meeting.ID, "summaries": records})
}
