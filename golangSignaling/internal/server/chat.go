package server

import (
	"crypto/rand"
	"errors"
	"log"
	"strings"
	"sync"
	"unicode/utf8"

	"golangsignaling/internal/storage"
)

type meetingChatStore interface {
	AppendChat(storage.MeetingSession, string, string, string, string) (storage.ChatRecord, bool, error)
	ReadChat(string, int64, *int64, int) (storage.ChatPage, error)
}

type meetingSession struct {
	storage.MeetingSession
	mu       sync.Mutex
	Owner    string
	Archived bool
}

type chatHistoryRequest struct {
	Type       string `json:"type"`
	Room       string `json:"room"`
	SessionID  string `json:"session_id"`
	AfterSeq   int64  `json:"after_seq"`
	ThroughSeq *int64 `json:"through_seq,omitempty"`
	Limit      int    `json:"limit"`
	RequestID  string `json:"request_id"`
}

type chatHistoryResponse struct {
	Type      string `json:"type"`
	Room      string `json:"room"`
	SessionID string `json:"session_id"`
	RequestID string `json:"request_id"`
	storage.ChatPage
}

type chatFailure struct {
	Type      string `json:"type"`
	Code      string `json:"code"`
	Msg       string `json:"msg"`
	MsgID     string `json:"msg_id,omitempty"`
	RequestID string `json:"request_id,omitempty"`
}

func (h *Hub) chatIdentity(client *Client, room, sessionID string) (ClientInfo, *meetingSession, string) {
	h.mu.RLock()
	defer h.mu.RUnlock()
	if !client.auth.Authed {
		return ClientInfo{}, nil, "auth_required"
	}
	if _, exists := h.clients[client]; !exists || client.info == nil || client.meeting == nil || client.closing {
		return ClientInfo{}, nil, "not_joined"
	}
	if h.memberBlockedLocked(client.info.Room, client.auth.User) {
		return ClientInfo{}, nil, "room_removed"
	}
	if client.info.User != client.auth.User || client.info.Stream != client.info.Room+"_"+client.auth.User {
		return ClientInfo{}, nil, "identity_mismatch"
	}
	if room != client.info.Room || (sessionID != "" && sessionID != client.meeting.ID) {
		return ClientInfo{}, nil, "session_mismatch"
	}
	return *client.info, client.meeting, ""
}

func (h *Hub) inMeeting(client *Client, meeting *meetingSession) bool {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return !client.closing && client.meeting == meeting && client.info != nil && !h.memberBlockedLocked(meeting.Room, client.info.User)
}

func (h *Hub) handleChat(client *Client, message chatMessage) {
	info, meeting, code := h.chatIdentity(client, strings.TrimSpace(message.Room), "")
	content, msgID := strings.TrimSpace(message.Content), strings.TrimSpace(message.MsgID)
	if code == "" && (content == "" || !utf8.ValidString(content) || utf8.RuneCountInString(content) > 500 || !utf8.ValidString(msgID) || utf8.RuneCountInString(msgID) > 128) {
		code = "bad_args"
	}
	if code != "" {
		_ = client.sendJSON(chatFailure{Type: "chat_error", Code: code, Msg: "消息未发送，请检查当前会议和消息长度", MsgID: msgID})
		return
	}
	if msgID == "" {
		msgID = rand.Text()
	}
	if h.chatStore == nil {
		_ = client.sendJSON(chatFailure{Type: "chat_error", Code: "storage_unavailable", Msg: "消息未保存，暂未发送，请稍后重试", MsgID: msgID})
		return
	}
	meeting.mu.Lock()
	if !h.inMeeting(client, meeting) {
		meeting.mu.Unlock()
		return
	}
	record, created, err := h.chatStore.AppendChat(meeting.MeetingSession, info.User, info.Stream, content, msgID)
	meeting.mu.Unlock()
	if err != nil {
		code = "storage_unavailable"
		if errors.Is(err, storage.ErrChatConflict) {
			code = "message_conflict"
		}
		log.Printf("[CHAT] save failed session=%s: %v", meeting.ID, err)
		_ = client.sendJSON(chatFailure{Type: "chat_error", Code: code, Msg: "消息未保存，暂未发送，请稍后重试", MsgID: msgID})
		return
	}
	response := struct {
		Type string `json:"type"`
		Room string `json:"room"`
		Ver  int    `json:"ver"`
		storage.ChatRecord
	}{Type: "chat", Room: info.Room, Ver: 2, ChatRecord: record}
	if !created {
		if h.inMeeting(client, meeting) {
			_ = client.sendJSON(response)
		}
		return
	}
	for _, peer := range h.clientsInRoom(info.Room) {
		if h.inMeeting(peer, meeting) {
			_ = peer.sendJSON(response)
		}
	}
}

func (h *Hub) handleChatHistory(client *Client, request chatHistoryRequest) {
	_, meeting, code := h.chatIdentity(client, request.Room, request.SessionID)
	if code == "" && (request.SessionID == "" || request.AfterSeq < 0 || len(request.RequestID) == 0 || len(request.RequestID) > 128 || request.Limit < 0 || request.Limit > 100 || (request.ThroughSeq != nil && *request.ThroughSeq < request.AfterSeq)) {
		code = "bad_args"
	}
	if code == "" && h.chatStore == nil {
		code = "storage_unavailable"
	}
	if code != "" {
		_ = client.sendJSON(chatFailure{Type: "chat_history_error", Code: code, Msg: "无法读取本场会议记录，请检查登录与入会状态", RequestID: request.RequestID})
		return
	}
	limit := request.Limit
	if limit == 0 {
		limit = 100
	}
	meeting.mu.Lock()
	page, err := h.chatStore.ReadChat(meeting.ID, request.AfterSeq, request.ThroughSeq, limit)
	meeting.mu.Unlock()
	if !h.inMeeting(client, meeting) {
		return
	}
	if err != nil {
		code = "storage_unavailable"
		if errors.Is(err, storage.ErrChatCursor) {
			code = "bad_cursor"
		}
		_ = client.sendJSON(chatFailure{Type: "chat_history_error", Code: code, Msg: "记录同步失败，可点击同步记录重试", RequestID: request.RequestID})
		return
	}
	_ = client.sendJSON(chatHistoryResponse{Type: "chat_history", Room: meeting.Room, SessionID: meeting.ID, RequestID: request.RequestID, ChatPage: page})
}
