package server

import (
	"crypto/rand"
	"sort"
	"time"
)

type shareStopRequest struct {
	actor, target             *Client
	actorMember, targetMember *ClientInfo
	actorInfo, targetInfo     ClientInfo
	id                        string
	timer                     *time.Timer
}

type roomControlResult struct {
	actor   ClientInfo
	target  *Client
	pending *shareStopRequest
}

func (h *Hub) chooseHostLocked(room string, streams []string) string {
	if len(streams) == 0 {
		return ""
	}
	ordered := append([]string(nil), streams...)
	sort.Strings(ordered)
	for _, stream := range ordered {
		if _, present := h.roomCoHosts[room][stream]; present {
			return stream
		}
	}
	return ordered[0]
}

func (h *Hub) controlRoom(actor *Client, room, targetStream, action string) (roomControlResult, string) {
	switch action {
	case "set_host", "set_cohost", "unset_cohost", "stop_share":
	default:
		return roomControlResult{}, "bad_action"
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	if actor.closing || !actor.auth.Authed || actor.info == nil || actor.info.Room != room || actor.auth.User != actor.info.User {
		return roomControlResult{}, "not_joined"
	}
	host := h.roomHostStream[room] == actor.info.Stream
	_, cohost := h.roomCoHosts[room][actor.info.Stream]
	if !host && !cohost {
		return roomControlResult{}, "forbidden"
	}
	target := h.findClientByRoomStreamLocked(room, targetStream)
	if target == nil || target.closing || target.info == nil {
		return roomControlResult{}, "not_found"
	}
	targetHost := h.roomHostStream[room] == targetStream
	_, targetCohost := h.roomCoHosts[room][targetStream]
	if action != "stop_share" && !host {
		return roomControlResult{}, "forbidden"
	}
	if action == "stop_share" && !host && (targetHost || targetCohost) {
		return roomControlResult{}, "forbidden"
	}
	if h.memberBlockedLocked(room, target.info.User) || h.mediaControls[target] {
		return roomControlResult{}, "control_pending"
	}
	result := roomControlResult{actor: *actor.info, target: target}
	switch action {
	case "set_host":
		h.roomHostStream[room] = targetStream
		delete(h.roomCoHosts[room], targetStream)
	case "set_cohost":
		if targetHost {
			return roomControlResult{}, "forbidden"
		}
		if h.roomCoHosts[room] == nil {
			h.roomCoHosts[room] = make(map[string]struct{})
		}
		h.roomCoHosts[room][targetStream] = struct{}{}
	case "unset_cohost":
		if targetHost {
			return roomControlResult{}, "forbidden"
		}
		delete(h.roomCoHosts[room], targetStream)
	case "stop_share":
		if h.shareStops[target] != nil {
			return roomControlResult{}, "control_pending"
		}
		if !target.info.Share {
			return result, ""
		}
		pending := &shareStopRequest{actor: actor, target: target, actorMember: actor.info, targetMember: target.info,
			actorInfo: *actor.info, targetInfo: *target.info, id: rand.Text()}
		h.shareStops[target] = pending
		target.info.LastShareStopID = pending.id
		result.pending = pending
	}
	return result, ""
}

func (h *Hub) recordRoomControl(actor ClientInfo, targetStream, event string, payload map[string]any) {
	if h.store != nil {
		_ = h.store.AppendMeetingEvent(actor.Room, event, actor.User, actor.Stream, targetStream, payload)
	}
}

func (h *Hub) handleRoomControl(actor *Client, room, targetStream, action string) {
	result, code := h.controlRoom(actor, room, targetStream, action)
	if code != "" {
		_ = actor.sendJSON(cmdReply{Type: "cmd_error", Action: action, To: targetStream, Code: code, Msg: "操作未完成，请检查房间、成员状态和主持权限"})
		return
	}
	if pending := result.pending; pending != nil {
		h.recordRoomControl(result.actor, targetStream, "stop_share_requested", map[string]any{"request_id": pending.id})
		_ = actor.sendJSON(cmdReply{Type: "cmd_result", Action: action, To: targetStream, State: "requested", RequestID: pending.id, Msg: "已请求停止共享，等待采集源切换确认"})
		if err := result.target.sendJSON(ctrlMessage{Type: "ctrl", Action: action, To: targetStream, By: result.actor.Stream, RequestID: pending.id}); err != nil {
			h.expireShareStop(pending, "delivery_failed")
			return
		}
		h.mu.Lock()
		if h.shareStops[pending.target] == pending {
			pending.timer = time.AfterFunc(8*time.Second, func() { h.expireShareStop(pending, "share_stop_timeout") })
		}
		h.mu.Unlock()
		return
	}
	message := map[string]string{"set_host": "主持人已转移", "set_cohost": "联席主持人已设置", "unset_cohost": "联席主持人已取消", "stop_share": "该成员当前未共享"}[action]
	h.recordRoomControl(result.actor, targetStream, action, nil)
	_ = actor.sendJSON(cmdReply{Type: "cmd_result", Action: action, To: targetStream, State: "applied", Msg: message})
	h.broadcastMembers(room)
}

func (h *Hub) takeShareStopLocked(target *Client) *shareStopRequest {
	pending := h.shareStops[target]
	if pending != nil {
		delete(h.shareStops, target)
		if pending.timer != nil {
			pending.timer.Stop()
		}
	}
	return pending
}

func (h *Hub) updateShareLocked(target *Client, share *bool, requestID string) *shareStopRequest {
	if share == nil {
		return nil
	}
	pending := h.shareStops[target]
	if requestID != "" {
		if *share || (pending != nil && pending.id != requestID) || (pending == nil && target.info.LastShareStopID != requestID) {
			return nil
		}
	}
	target.info.Share = *share
	if *share {
		if pending == nil {
			target.info.LastShareStopID = ""
		}
		return nil
	}
	if pending != nil && pending.targetMember == target.info {
		return h.takeShareStopLocked(target)
	}
	return nil
}

func (h *Hub) expireShareStop(pending *shareStopRequest, code string) {
	h.mu.Lock()
	if h.shareStops[pending.target] != pending {
		h.mu.Unlock()
		return
	}
	h.takeShareStopLocked(pending.target)
	h.mu.Unlock()
	h.failShareStop(pending, code)
}

func (h *Hub) shareRequesterActive(pending *shareStopRequest) bool {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return pending.actor.info == pending.actorMember && !pending.actor.closing
}

func (h *Hub) failShareStop(pending *shareStopRequest, code string) {
	h.recordRoomControl(pending.actorInfo, pending.targetInfo.Stream, "stop_share_failed", map[string]any{"request_id": pending.id, "reason": code})
	if h.shareRequesterActive(pending) && pending.actor.conn != nil {
		_ = pending.actor.sendJSON(cmdReply{Type: "cmd_error", Action: "stop_share", To: pending.targetInfo.Stream, Code: code,
			RequestID: pending.id, Msg: "未收到停止共享确认，目标可能离线或采集源切换失败，请检查后重试"})
	}
}

func (h *Hub) completeShareStop(pending *shareStopRequest) {
	h.recordRoomControl(pending.actorInfo, pending.targetInfo.Stream, "stop_share", map[string]any{"request_id": pending.id, "confirmed_by": "client"})
	if h.shareRequesterActive(pending) && pending.actor.conn != nil {
		_ = pending.actor.sendJSON(cmdReply{Type: "cmd_result", Action: "stop_share", To: pending.targetInfo.Stream, State: "applied",
			RequestID: pending.id, Msg: "目标客户端已确认停止共享"})
	}
}
