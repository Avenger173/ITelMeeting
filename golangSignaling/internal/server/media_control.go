package server

import (
	"context"
	"time"
)

type participantMuter interface {
	MuteTracks(context.Context, string, string, bool) (int, error)
}

func mediaAction(action string) string {
	switch action {
	case "mute_audio", "mute_video", "unmute_audio", "unmute_video":
		return action
	case "restore_audio", "audio_on":
		return "unmute_audio"
	case "restore_video", "video_on":
		return "unmute_video"
	}
	return ""
}

type mediaControlResult struct {
	target    *Client
	actor     ClientInfo
	tracks    int
	requested bool
}

func (h *Hub) controlMedia(actor *Client, room, targetStream, action string) (mediaControlResult, string) {
	if mediaAction(action) != action || action == "" {
		return mediaControlResult{}, "bad_action"
	}
	h.mu.Lock()
	if !actor.auth.Authed || actor.info == nil || actor.info.Room != room || actor.info.User != actor.auth.User || actor.closing {
		h.mu.Unlock()
		return mediaControlResult{}, "not_joined"
	}
	host := h.roomHostStream[room] == actor.info.Stream
	_, cohost := h.roomCoHosts[room][actor.info.Stream]
	if !host && !cohost {
		h.mu.Unlock()
		return mediaControlResult{}, "forbidden"
	}
	target := h.findClientByRoomStreamLocked(room, targetStream)
	if target == nil || target.info == nil || target.closing {
		h.mu.Unlock()
		return mediaControlResult{}, "not_found"
	}
	_, targetCohost := h.roomCoHosts[room][targetStream]
	if !host && (h.roomHostStream[room] == targetStream || targetCohost) {
		h.mu.Unlock()
		return mediaControlResult{}, "forbidden"
	}
	if h.memberBlockedLocked(room, target.info.User) || h.mediaControls[target] {
		h.mu.Unlock()
		return mediaControlResult{}, "control_pending"
	}
	member := target.info
	result := mediaControlResult{target: target, actor: *actor.info, requested: action == "unmute_audio" || action == "unmute_video"}
	if result.requested {
		h.mu.Unlock()
		return result, ""
	}
	muter, available := h.rtcAdmin.(participantMuter)
	if h.rtc.Enabled && !available {
		h.mu.Unlock()
		return mediaControlResult{}, "rtc_unavailable"
	}
	h.mediaControls[target] = true
	h.mu.Unlock()
	var err error
	if h.rtc.Enabled {
		ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
		result.tracks, err = muter.MuteTracks(ctx, room, targetStream, action == "mute_video")
		cancel()
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	delete(h.mediaControls, target)
	if err != nil {
		return result, "rtc_mute_failed"
	}
	if target.info != member || target.closing {
		return result, "session_changed"
	}
	if action == "mute_audio" {
		member.Audio = false
	} else {
		member.Video = false
	}
	return result, ""
}

func (h *Hub) handleMediaControl(actor *Client, room, targetStream, action string) {
	result, code := h.controlMedia(actor, room, targetStream, action)
	if code != "" {
		message := "操作未完成，请检查成员状态和主持权限"
		if code == "rtc_mute_failed" || code == "rtc_unavailable" {
			message = "媒体服务器未确认操作完成，请稍后重试"
		}
		if result.tracks > 0 {
			message = "部分轨道已生效，操作尚未全部完成，请重试"
		}
		_ = actor.sendJSON(cmdReply{Type: "cmd_error", Action: action, To: targetStream, Code: code, Msg: message})
		return
	}
	if err := result.target.sendJSON(ctrlMessage{Type: "ctrl", Action: action, To: targetStream, By: result.actor.Stream}); err != nil && result.requested {
		_ = actor.sendJSON(cmdReply{Type: "cmd_error", Action: action, To: targetStream, Code: "delivery_failed", Msg: "恢复请求未送达，目标成员可能已离线"})
		return
	}
	message := "成员媒体状态已关闭"
	state := "applied"
	if result.tracks == 0 {
		state = "state_only"
	}
	if result.requested {
		message = "已发送恢复请求，等待目标成员执行并同步状态"
		state = "requested"
	}
	if h.store != nil {
		event := action
		if result.requested {
			event += "_requested"
		}
		_ = h.store.AppendMeetingEvent(room, event, result.actor.User, result.actor.Stream, targetStream,
			map[string]any{"rtc_muted_tracks": result.tracks, "requested": result.requested})
	}
	_ = actor.sendJSON(cmdReply{Type: "cmd_result", Action: action, To: targetStream, Msg: message, State: state})
	if !result.requested {
		h.broadcastMembers(room)
	}
}
