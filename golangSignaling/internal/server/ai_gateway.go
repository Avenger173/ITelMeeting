package server

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"strings"
	"time"
	"unicode/utf8"

	"golangsignaling/internal/config"
)

type aiJob struct {
	cancel context.CancelFunc
}

type aiWindow struct {
	started time.Time
	count   int
}

type aiTurn struct {
	Role    string `json:"role"`
	Content string `json:"content"`
}

type aiRequest struct {
	Type      string   `json:"type"`
	RequestID string   `json:"request_id"`
	Room      string   `json:"room"`
	SessionID string   `json:"session_id"`
	ThreadID  string   `json:"thread_id"`
	Mode      string   `json:"mode"`
	Operation string   `json:"operation,omitempty"`
	Archive   bool     `json:"archive,omitempty"`
	Message   string   `json:"message"`
	History   []aiTurn `json:"history"`
}

func (hub *Hub) ConfigureAI(settings config.AIConfig) { hub.ai = settings }

func (hub *Hub) cancelAI(client *Client) {
	hub.mu.Lock()
	defer hub.mu.Unlock()
	if job := hub.aiJobs[client]; job != nil {
		job.cancel()
	}
}

func (hub *Hub) internalPost(ctx context.Context, endpoint string, payload any) ([]byte, int, error) {
	body, err := json.Marshal(payload)
	if err != nil {
		return nil, 0, err
	}
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(body))
	if err != nil {
		return nil, 0, err
	}
	request.Header.Set("Content-Type", "application/json")
	request.Header.Set("X-SmartMeet-Internal-Key", hub.ai.InternalKey)
	transport := http.DefaultTransport.(*http.Transport).Clone()
	transport.Proxy = nil
	defer transport.CloseIdleConnections()
	client := &http.Client{Transport: transport, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	response, err := client.Do(request)
	if err != nil {
		return nil, 0, err
	}
	defer response.Body.Close()
	data, err := io.ReadAll(io.LimitReader(response.Body, 512*1024+1))
	if len(data) > 512*1024 {
		err = errors.New("internal response too large")
	}
	return data, response.StatusCode, err
}

func (hub *Hub) handleAIRequest(client *Client, raw []byte) {
	var query aiRequest
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.DisallowUnknownFields()
	decodeErr := decoder.Decode(&query)
	if query.Operation == "" {
		query.Operation = "question"
	}
	info, meeting, code := hub.aiIdentity(client, query)
	fail := func(code string) {
		_ = client.sendJSON(map[string]any{"type": "ai_error", "code": code, "request_id": query.RequestID, "room": query.Room, "session_id": query.SessionID, "thread_id": query.ThreadID})
	}
	if decodeErr != nil || query.SessionID == "" || query.RequestID == "" || len(query.RequestID) > 128 || !privateAssistantID.MatchString(query.ThreadID) || !utf8.ValidString(query.Message) || strings.TrimSpace(query.Message) == "" || utf8.RuneCountInString(query.Message) > 2000 || len(query.History) > 8 {
		code = "bad_args"
	}
	for _, turn := range query.History {
		if (turn.Role != "user" && turn.Role != "assistant") || strings.TrimSpace(turn.Content) == "" || !utf8.ValidString(turn.Content) || utf8.RuneCountInString(turn.Content) > 4000 {
			code = "bad_args"
		}
	}
	if code == "" && !hub.ai.Enabled {
		code = "ai_gateway_disabled"
	}
	if code == "" && query.Mode != "meeting" {
		code = "bad_args"
		if query.Mode == "general" || query.Mode == "project" {
			code = "assistant_mode_retired"
		}
	}
	if code != "" {
		fail(code)
		return
	}
	if query.Operation != "question" && query.Operation != "summary" {
		fail("bad_args")
		return
	}
	if query.Operation == "summary" {
		if len(query.History) != 0 {
			fail("bad_args")
			return
		}
		if !hub.mayGenerateSummary(client, meeting, info.RTCSession) {
			fail("summary_forbidden")
			return
		}
		if hub.summaryStore == nil {
			fail("summary_storage_unavailable")
			return
		}
	}
	if query.History == nil {
		query.History = []aiTurn{}
	}
	ctx, cancel := context.WithTimeout(context.Background(), 180*time.Second)
	job := &aiJob{cancel: cancel}
	hub.mu.Lock()
	now := time.Now()
	for user, window := range hub.aiWindows {
		if now.Sub(window.started) >= time.Minute {
			delete(hub.aiWindows, user)
		}
	}
	window := hub.aiWindows[info.User]
	if hub.aiJobs[client] != nil || len(hub.aiJobs) >= 2 {
		code = "agent_busy"
	} else if window.count >= 6 || (window.count == 0 && len(hub.aiWindows) >= 512) {
		code = "ai_user_rate_limited"
	} else {
		if window.count == 0 {
			window.started = now
		}
		window.count++
		hub.aiWindows[info.User] = window
		hub.aiJobs[client] = job
	}
	hub.mu.Unlock()
	if code != "" {
		cancel()
		fail(code)
		return
	}
	go func() {
		var token string
		defer func() {
			cancel()
			hub.mu.Lock()
			if hub.aiJobs[client] == job {
				delete(hub.aiJobs, client)
			}
			if token != "" {
				delete(hub.agentGrants, sha256.Sum256([]byte(token)))
			}
			hub.mu.Unlock()
		}()
		if query.Operation == "summary" {
			cached, exists, err := hub.summaryStore.FindSummary(meeting.ID, summaryRequestKey(info.User, info.RTCSession, query.RequestID))
			if err != nil {
				fail("summary_storage_unavailable")
				return
			}
			if exists {
				if hub.mayGenerateSummary(client, meeting, info.RTCSession) && ctx.Err() == nil {
					hub.summaryReply(client, query, cached, true)
				} else if ctx.Err() == nil {
					fail("summary_forbidden")
				}
				return
			}
			if !hub.mayGenerateSummary(client, meeting, info.RTCSession) {
				fail("summary_forbidden")
				return
			}
		}
		grant, grantCode := hub.issueAgentGrantFor(client, meeting, info.RTCSession)
		if grantCode != "" {
			fail("meeting_access_expired")
			return
		}
		token = grant["token"].(string)
		payload := map[string]any{"message": query.Message, "history": query.History, "access_token": token, "thread_id": query.ThreadID}
		if query.Operation == "summary" {
			payload["task"] = "summary"
			payload["message"] = "生成本场当前快照的共享阶段摘要"
			payload["history"] = []aiTurn{}
		}
		data, status, err := hub.internalPost(ctx, hub.ai.AssistantURL+"/meeting-agent", payload)
		current, currentMeeting, currentCode := hub.aiIdentity(client, query)
		if currentCode != "" || currentMeeting.ID != meeting.ID || current.RTCSession != info.RTCSession || ctx.Err() == context.Canceled {
			return
		}
		if err != nil {
			if errors.Is(ctx.Err(), context.DeadlineExceeded) {
				fail("agent_timeout")
			} else {
				fail("ai_service_unavailable")
			}
			return
		}
		var reply map[string]json.RawMessage
		if status != http.StatusOK {
			_ = json.Unmarshal(data, &reply)
			var detail string
			_ = json.Unmarshal(reply["detail"], &detail)
			allowed := map[string]bool{"agent_llm_unavailable": true, "agent_llm_auth_failed": true, "agent_llm_balance_insufficient": true, "agent_llm_access_denied": true, "agent_llm_model_unavailable": true, "agent_llm_request_invalid": true, "agent_llm_rate_limited": true, "agent_tool_not_used": true, "agent_timeout": true, "agent_busy": true, "meeting_access_expired": true, "agent_upstream_unavailable": true}
			for _, code := range []string{"meeting_records_unavailable", "agent_invalid_record_response", "agent_record_snapshot_changed", "agent_tool_budget_exceeded"} {
				allowed[code] = true
			}
			if !allowed[detail] {
				detail = "ai_service_unavailable"
			}
			fail(detail)
			return
		}
		if json.Unmarshal(data, &reply) != nil {
			fail("ai_service_invalid_response")
			return
		}
		if ctx.Err() != nil {
			fail("agent_timeout")
			return
		}
		var answer string
		if query.Operation == "summary" {
			saved, code := hub.saveSummaryReply(client, query, info, meeting, reply)
			if code != "" {
				fail(code)
				return
			}
			if !hub.aiCurrent(client, meeting) || ctx.Err() != nil {
				return
			}
			hub.summaryReply(client, query, saved, false)
			hub.notifySummary(meeting, saved.ID)
			return
		}
		if json.Unmarshal(reply["answer"], &answer) != nil || strings.TrimSpace(answer) == "" || utf8.RuneCountInString(answer) > 32000 {
			fail("ai_service_invalid_response")
			return
		}
		response := map[string]any{"type": "ai_answer", "request_id": query.RequestID, "room": info.Room, "session_id": meeting.ID, "thread_id": query.ThreadID}
		for _, key := range []string{"ok", "answer", "provider", "model", "latency_ms", "steps", "sources", "answer_status", "memory_eligible", "coverage", "validation"} {
			if value, exists := reply[key]; exists {
				response[key] = value
			}
		}
		_ = client.sendJSON(response)
	}()
}
