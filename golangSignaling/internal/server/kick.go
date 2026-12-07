package server

import (
	"context"
	"log"
	"time"
)

type participantRemover interface {
	RemoveParticipant(context.Context, string, string) error
}

// A removal stays blocked through normal Go admission until this business room
// empties. The block is in-memory and does not revoke a bearer JWT on the SFU.
type kickState struct{ pending bool }
type kickResult struct {
	target           *Client
	actor, actorUser string
	mediaRemoved     bool
}
type cmdReply struct {
	RequestID string `json:"request_id,omitempty"`
	Type      string `json:"type"`
	Action    string `json:"action"`
	To        string `json:"to"`
	Code      string `json:"code,omitempty"`
	Msg       string `json:"msg"`
	State     string `json:"state,omitempty"`
}

func (h *Hub) memberBlockedLocked(room, user string) bool {
	return h.roomKicks[room][user] != nil
}

// prepare -> remote removal outside h.mu -> commit. During the remote call the
// target cannot replace its business session or mint a new join credential.
func (h *Hub) kickMember(c *Client, room, to string) (kickResult, string) {
	h.mu.Lock()
	if !c.auth.Authed || c.info == nil || c.info.Room != room || c.info.User != c.auth.User {
		h.mu.Unlock()
		return kickResult{}, "not_joined"
	}
	actor := *c.info
	isHost := h.roomHostStream[room] == actor.Stream
	_, isCohost := h.roomCoHosts[room][actor.Stream]
	if !isHost && !isCohost {
		h.mu.Unlock()
		return kickResult{}, "forbidden"
	}
	if to == actor.Stream {
		h.mu.Unlock()
		return kickResult{}, "self_kick"
	}
	target := h.findClientByRoomStreamLocked(room, to)
	if target == nil || target.info == nil {
		h.mu.Unlock()
		return kickResult{}, "not_found"
	}
	_, targetCohost := h.roomCoHosts[room][to]
	if !isHost && (h.roomHostStream[room] == to || targetCohost) {
		h.mu.Unlock()
		return kickResult{}, "forbidden"
	}
	info := target.info
	if h.memberBlockedLocked(room, info.User) {
		h.mu.Unlock()
		return kickResult{}, "kick_pending"
	}
	if h.rtc.Enabled && h.rtcAdmin == nil {
		h.mu.Unlock()
		return kickResult{}, "rtc_unavailable"
	}
	state := &kickState{pending: true}
	if h.roomKicks[room] == nil {
		h.roomKicks[room] = make(map[string]*kickState)
	}
	h.roomKicks[room][info.User] = state
	h.mu.Unlock()

	if h.rtc.Enabled {
		ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
		err := h.rtcAdmin.RemoveParticipant(ctx, room, to)
		cancel()
		if err != nil {
			h.mu.Lock()
			if h.roomKicks[room][info.User] == state {
				delete(h.roomKicks[room], info.User)
			}
			h.mu.Unlock()
			log.Printf("[RTC control] removal not confirmed room=%q target=%q: %v", room, to, err)
			return kickResult{}, "rtc_remove_failed"
		}
	}

	h.mu.Lock()
	archivedMeeting := target.meeting
	state.pending = false
	var closeTarget *Client
	if target.info == info {
		target.closing = true
		h.removeClientFromRoomLocked(target)
		closeTarget = target
	}
	h.mu.Unlock()
	if h.store != nil && archivedMeeting != nil {
		if h.store.RevokeArchive(archivedMeeting.MeetingSession, info.User) != nil {
			log.Printf("[Archive] kicked member revocation persistence failed")
		}
	}
	return kickResult{target: closeTarget, actor: actor.Stream, actorUser: actor.User, mediaRemoved: h.rtc.Enabled}, ""
}

func (h *Hub) handleKick(c *Client, room, to string) {
	result, code := h.kickMember(c, room, to)
	if code != "" {
		message := "移出成员失败，请刷新成员列表并检查权限"
		if code == "rtc_remove_failed" || code == "rtc_unavailable" {
			message = "媒体服务器未确认移出，操作未完成，请稍后重试"
		}
		_ = c.sendJSON(cmdReply{Type: "cmd_error", Action: "kick", To: to, Code: code, Msg: message})
		if code == "rtc_remove_failed" {
			h.broadcastMembers(room)
		}
		return
	}
	if result.target != nil {
		_ = result.target.sendJSON(ctrlMessage{Type: "ctrl", Action: "kick", To: to, By: result.actor})
		_ = result.target.conn.Close()
	}
	if h.store != nil {
		_ = h.store.AppendMeetingEvent(room, "kick", result.actorUser, result.actor, to,
			map[string]any{"rtc_removed": result.mediaRemoved})
	}
	_ = c.sendJSON(cmdReply{Type: "cmd_result", Action: "kick", To: to, Msg: "成员已移出会议"})
	h.broadcastMembers(room)
}
