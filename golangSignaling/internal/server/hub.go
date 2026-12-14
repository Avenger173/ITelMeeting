package server

import (
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"log"
	"net/http"
	"strings"
	"sync"
	"time"

	"golangsignaling/internal/config"
	"golangsignaling/internal/livekitadmin"
	"golangsignaling/internal/storage"

	"github.com/gorilla/websocket"
)

type Hub struct {
	loginStore      loginRepository
	profileStore    profileRepository
	ai              config.AIConfig
	aiJobs          map[*Client]*aiJob
	aiWindows       map[string]aiWindow
	privateStore    privateAssistantStore
	summaryStore    meetingSummaryStore
	minutesStore    meetingMinutesStore
	agentGrants     map[[32]byte]agentGrant
	recorders       map[string]*recorderRun
	chatStore       meetingChatStore
	transcriptStore meetingTranscriptStore
	roomMeetings    map[string]*meetingSession
	store           *storage.Store
	rtc             config.RTCConfig
	rtcAdmin        participantRemover
	mediaControls   map[*Client]bool
	shareStops      map[*Client]*shareStopRequest

	upgrader websocket.Upgrader

	mu                 sync.RWMutex
	clients            map[*Client]struct{}
	roomHostStream     map[string]string
	roomCoHosts        map[string]map[string]struct{}
	roomWhiteboardLock map[string]bool
	roomKicks          map[string]map[string]*kickState
	rtcRequestSequence uint64
}

func NewHub(store *storage.Store, rtcOptions ...config.RTCConfig) *Hub {
	hub := &Hub{
		aiJobs:        make(map[*Client]*aiJob),
		aiWindows:     make(map[string]aiWindow),
		agentGrants:   make(map[[32]byte]agentGrant),
		recorders:     make(map[string]*recorderRun),
		roomMeetings:  make(map[string]*meetingSession),
		store:         store,
		mediaControls: make(map[*Client]bool),
		shareStops:    make(map[*Client]*shareStopRequest),
		upgrader: websocket.Upgrader{
			CheckOrigin: func(r *http.Request) bool { return true },
		},
		clients:            make(map[*Client]struct{}),
		roomHostStream:     make(map[string]string),
		roomCoHosts:        make(map[string]map[string]struct{}),
		roomWhiteboardLock: make(map[string]bool),
		roomKicks:          make(map[string]map[string]*kickState),
	}
	if store != nil {
		hub.loginStore = store
		hub.profileStore = store
		hub.privateStore = store
		hub.summaryStore = store
		if err := store.InterruptArchives(); err != nil {
			log.Printf("[Archive] startup state update failed")
		}
		hub.minutesStore = store
		hub.chatStore = store
		hub.transcriptStore = store
	}
	if len(rtcOptions) > 0 {
		hub.rtc = rtcOptions[0]
		if hub.rtc.Enabled {
			admin, err := livekitadmin.New(hub.rtc)
			if err == nil {
				hub.rtcAdmin = admin
			}
		}
	}
	return hub
}

func (h *Hub) ServeWS(w http.ResponseWriter, r *http.Request) {
	if r.URL.Path != "/" && r.URL.Path != "/ws" {
		http.NotFound(w, r)
		return
	}

	conn, err := h.upgrader.Upgrade(w, r, nil)
	if err != nil {
		log.Printf("upgrade failed: %v", err)
		return
	}

	c := &Client{
		conn: conn,
		hub:  h,
	}

	h.mu.Lock()
	h.clients[c] = struct{}{}
	h.mu.Unlock()

	log.Printf("client connected")

	c.readLoop()
	h.onSocketClosed(c)
}

func (c *Client) readLoop() {
	c.readLoopWithHeartbeat(15*time.Second, 45*time.Second)
}

func (c *Client) readLoopWithHeartbeat(interval, timeout time.Duration) {
	c.conn.SetReadLimit(1024 * 1024)
	_ = c.conn.SetReadDeadline(time.Now().Add(timeout))
	c.conn.SetPongHandler(func(string) error { return c.conn.SetReadDeadline(time.Now().Add(timeout)) })
	done := make(chan struct{})
	defer close(done)
	go func() {
		ticker := time.NewTicker(interval)
		defer ticker.Stop()
		for {
			select {
			case <-done:
				return
			case <-ticker.C:
				if c.conn.WriteControl(websocket.PingMessage, nil, time.Now().Add(5*time.Second)) != nil {
					_ = c.conn.Close()
					return
				}
			}
		}
	}()

	for {
		_, data, err := c.conn.ReadMessage()
		if err != nil {
			return
		}
		_ = c.conn.SetReadDeadline(time.Now().Add(timeout))
		if err := c.hub.handleRawMessage(c, data); err != nil {
			log.Printf("handle message failed: %v", err)
		}
	}
}

func (c *Client) sendJSON(v any) error {
	data, err := json.Marshal(v)
	if err != nil {
		return err
	}

	c.writeMu.Lock()
	defer c.writeMu.Unlock()

	_ = c.conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
	return c.conn.WriteMessage(websocket.TextMessage, data)
}

func (h *Hub) onSocketClosed(c *Client) {
	h.cancelAI(c)
	room := h.detachClientRoom(c, "disconnect")

	h.mu.Lock()
	delete(h.clients, c)
	for identity, grant := range h.agentGrants {
		if grant.client == c {
			delete(h.agentGrants, identity)
		}
	}
	recorderRoom := ""
	if run := c.recorder; run != nil && h.recorders[run.meeting.Room] == run {
		recorderRoom = run.meeting.Room
		h.stopRecorderLocked(recorderRoom)
	}
	h.mu.Unlock()

	_ = c.conn.Close()

	if room != "" {
		h.broadcastMembers(room)
	}
	if recorderRoom != "" {
		h.broadcastMembers(recorderRoom)
	}

	log.Printf("client disconnected")
}

func (h *Hub) handleRawMessage(c *Client, raw []byte) error {
	var base baseMessage
	if err := json.Unmarshal(raw, &base); err != nil {
		return err
	}
	h.mu.RLock()
	isRecorder := c.recorder != nil
	h.mu.RUnlock()
	if isRecorder {
		if base.Type == "ping" {
			_ = c.sendJSON(pongMessage{Type: "pong"})
		} else {
			h.recorderMessage(c, raw)
		}
		return nil
	}

	switch base.Type {
	case "profile_get", "profile_set":
		h.handleProfile(c, raw)
	case "ai_request":
		h.handleAIRequest(c, raw)
	case "assistant_private_save", "assistant_private_history":
		h.handlePrivateAssistant(c, raw)
	case "agent_revoke":
		h.cancelAI(c)
		h.revokeAgentGrants(c)
	case "agent_grant":
		var request struct {
			RequestID string `json:"request_id"`
		}
		if err := json.Unmarshal(raw, &request); err != nil {
			return err
		}
		h.handleAgentGrant(c, request.RequestID)
	case "recorder_attach":
		var message struct {
			Token string `json:"token"`
		}
		if err := json.Unmarshal(raw, &message); err != nil {
			return err
		}
		h.handleRecorderAttach(c, message.Token)
	case "recorder_control":
		var message recorderControl
		if err := json.Unmarshal(raw, &message); err != nil {
			return err
		}
		h.handleRecorderControl(c, message)
	case "auth_register":
		var msg authRegisterMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleAuthRegister(c, msg)
	case "auth_login":
		var msg authLoginMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleAuthLogin(c, msg)
	case "auth_resume":
		var msg struct {
			Token string `json:"token"`
		}
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleAuthResume(c, msg.Token)
	case "auth_logout":
		h.handleAuthLogout(c)
	case "join":
		var msg joinMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleJoin(c, msg)
	case "leave":
		h.handleLeave(c)
	case "update":
		var msg updateMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleUpdate(c, msg)
	case "chat":
		var msg chatMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleChat(c, msg)
	case "wb":
		var msg whiteboardMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleWhiteboard(c, raw, msg)
	case "chat_history":
		var msg chatHistoryRequest
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleChatHistory(c, msg)
	case "meeting_summary_history":
		h.handleSummaryHistory(c, raw)
	case "archive_list", "archive_detail":
		h.handleArchive(c, raw)
	case "meeting_minutes_read", "meeting_minutes_save":
		h.handleMinutes(c, raw)
	case "transcript_history":
		var request chatHistoryRequest
		if err := json.Unmarshal(raw, &request); err != nil {
			return err
		}
		h.handleTranscriptHistory(c, request)
	case "recorder_record":
		h.handleTranscriptSubmission(c, raw)
	case "cmd":
		var msg cmdMessage
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleCmd(c, msg)
	case "ping":
		_ = c.sendJSON(pongMessage{Type: "pong"})
	case "rtc_token":
		var msg rtcTokenRequest
		if err := json.Unmarshal(raw, &msg); err != nil {
			return err
		}
		h.handleRTCToken(c, msg)
	default:
		log.Printf("unsupported type: %s", base.Type)
	}

	return nil
}

func (h *Hub) handleAuthRegister(c *Client, msg authRegisterMessage) {
	user := strings.TrimSpace(msg.User)
	pwd := msg.Password

	if user == "" || len(pwd) < 6 {
		_ = c.sendJSON(authFailMessage{
			Type: "auth_fail",
			Code: "bad_args",
			Msg:  "账号为空或密码过短",
		})
		return
	}

	err := h.store.RegisterUser(user, hashPassword(user, pwd), "member")
	if err != nil {
		lower := strings.ToLower(err.Error())
		if strings.Contains(lower, "duplicate") || strings.Contains(lower, "unique") {
			_ = c.sendJSON(authFailMessage{
				Type: "auth_fail",
				Code: "exists",
				Msg:  "账号已存在",
			})
			return
		}
		_ = c.sendJSON(authFailMessage{
			Type: "auth_fail",
			Code: "db_error",
			Msg:  err.Error(),
		})
		return
	}

	_ = c.sendJSON(authRegisteredMessage{
		Type: "auth_registered",
		User: user,
	})
}

func (h *Hub) handleAuthLogin(c *Client, msg authLoginMessage) {
	user := strings.TrimSpace(msg.User)
	pwd := msg.Password

	if user == "" || pwd == "" {
		_ = c.sendJSON(authFailMessage{
			Type: "auth_fail",
			Code: "bad_args",
			Msg:  "账号或密码为空",
		})
		return
	}

	if h.loginStore == nil {
		h.loginFailure(c, "db_error", "账号服务暂不可用")
		return
	}
	row, found, err := h.loginStore.FindUser(user)
	if err != nil {
		_ = c.sendJSON(authFailMessage{
			Type: "auth_fail",
			Code: "db_error",
			Msg:  err.Error(),
		})
		return
	}
	if !found {
		_ = c.sendJSON(authFailMessage{
			Type: "auth_fail",
			Code: "no_user",
			Msg:  "账号不存在",
		})
		return
	}
	if row.PasswordHash != hashPassword(user, pwd) {
		_ = c.sendJSON(authFailMessage{
			Type: "auth_fail",
			Code: "bad_password",
			Msg:  "密码错误",
		})
		return
	}

	h.completeLogin(c, row, msg.Remember, "")
}

func (h *Hub) handleJoin(c *Client, msg joinMessage) {
	if !c.auth.Authed {
		_ = c.sendJSON(authRequiredMessage{
			Type: "auth_required",
			Msg:  "请先登录",
		})
		return
	}

	room := strings.TrimSpace(msg.Room)
	stream := strings.TrimSpace(msg.Stream)
	if room == "" || stream == "" {
		return
	}
	if stream != room+"_"+c.auth.User {
		_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "identity_mismatch", Msg: "流标识与登录身份不匹配"})
		return
	}
	session := make([]byte, 16)
	if _, err := rand.Read(session); err != nil {
		_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "unavailable", Msg: "无法创建入房会话，请稍后重试"})
		return
	}

	info := &ClientInfo{
		Room:       room,
		User:       c.auth.User,
		Stream:     stream,
		Audio:      boolOr(msg.Audio, true),
		Video:      boolOr(msg.Video, true),
		Publishing: boolOr(msg.Pub, false),
		Share:      boolOr(msg.Share, false),
		RTCSession: hex.EncodeToString(session),
	}

	h.mu.Lock()
	if c.closing || h.memberBlockedLocked(room, c.auth.User) {
		h.mu.Unlock()
		_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "room_removed", Msg: "你已被移出本场会议，请联系主持人"})
		return
	}
	if c.info != nil && c.info.Room == room && c.info.Stream == stream {
		h.mu.Unlock()
		h.broadcastMembers(room)
		return
	}
	if msg.Mode != "" && msg.Mode != "create" && msg.Mode != "join" {
		h.mu.Unlock()
		_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "bad_args", Msg: "入会方式无效"})
		return
	}
	if msg.Mode == "create" && h.roomMeetings[room] != nil {
		h.mu.Unlock()
		_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "room_exists", Msg: "会议码已被使用，请更换会议码或选择加入会议"})
		return
	}
	if msg.Mode == "join" && h.roomMeetings[room] == nil {
		h.mu.Unlock()
		_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "room_not_found", Msg: "会议尚未创建或已经结束，请确认会议码"})
		return
	}
	for peer := range h.clients {
		if peer == c || peer.info == nil {
			continue
		}
		if peer.info.Room == room && peer.info.Stream == stream {
			h.mu.Unlock()
			_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "account_in_use", Msg: "该账号已在会议中，请使用其他账号"})
			return
		}
	}
	previousRoom := h.removeClientFromRoomLocked(c)
	c.info = info
	if h.roomMeetings[room] == nil {
		h.roomMeetings[room] = &meetingSession{MeetingSession: storage.MeetingSession{ID: rand.Text(), Room: room, StartedMS: nowMs()}, Owner: info.User}
	}
	c.meeting = h.roomMeetings[room]
	joinedMeeting := c.meeting
	if _, ok := h.roomHostStream[room]; !ok {
		h.roomHostStream[room] = stream
	}
	h.mu.Unlock()

	if previousRoom != "" && previousRoom != room {
		h.broadcastMembers(previousRoom)
	}
	if h.store != nil {
		joinedMeeting.mu.Lock()
		err := h.store.Attendance(joinedMeeting.MeetingSession, info.User, joinedMeeting.Owner, false)
		joinedMeeting.mu.Unlock()
		if err != nil {
			h.detachClientRoom(c, "archive_unavailable")
			_ = c.sendJSON(rtcErrorMessage{Type: "join_error", Code: "storage_unavailable", Msg: "入会记录保存失败，请稍后重试"})
			return
		}
	}

	if h.store != nil {
		_ = h.store.AppendMeetingEvent(
			room,
			"join",
			info.User,
			info.Stream,
			"",
			map[string]any{
				"audio": info.Audio,
				"video": info.Video,
				"pub":   info.Publishing,
				"share": info.Share,
			},
		)
	}

	h.broadcastMembers(room)
}

func (h *Hub) handleLeave(c *Client) {
	h.cancelAI(c)
	room := h.detachClientRoom(c, "client_leave")
	if room != "" {
		h.broadcastMembers(room)
	}
}

func (h *Hub) handleUpdate(c *Client, msg updateMessage) {
	h.mu.Lock()
	if c.info == nil {
		h.mu.Unlock()
		return
	}

	info := c.info
	room := info.Room
	actorUser := info.User
	actorStream := info.Stream

	oldAudio := info.Audio
	oldVideo := info.Video
	oldPub := info.Publishing
	oldShare := info.Share

	if msg.Audio != nil {
		info.Audio = *msg.Audio
	}
	if msg.Video != nil {
		info.Video = *msg.Video
	}
	if msg.Pub != nil {
		info.Publishing = *msg.Pub
	}
	shareCompletion := h.updateShareLocked(c, msg.Share, msg.ShareRequestID)

	newAudio := info.Audio
	newVideo := info.Video
	newPub := info.Publishing
	newShare := info.Share
	h.mu.Unlock()

	if oldPub != newPub {
		eventType := "publish_stop"
		if newPub {
			eventType = "publish_start"
		}
		_ = h.store.AppendMeetingEvent(room, eventType, actorUser, actorStream, "", nil)
	}
	if oldShare != newShare {
		eventType := "share_off"
		if newShare {
			eventType = "share_on"
		}
		_ = h.store.AppendMeetingEvent(room, eventType, actorUser, actorStream, "", nil)
	}
	if oldAudio != newAudio {
		eventType := "self_audio_off"
		if newAudio {
			eventType = "self_audio_on"
		}
		_ = h.store.AppendMeetingEvent(room, eventType, actorUser, actorStream, "", nil)
	}
	if oldVideo != newVideo {
		eventType := "self_video_off"
		if newVideo {
			eventType = "self_video_on"
		}
		_ = h.store.AppendMeetingEvent(room, eventType, actorUser, actorStream, "", nil)
	}

	h.broadcastMembers(room)
	if shareCompletion != nil {
		h.completeShareStop(shareCompletion)
	}
}

func (h *Hub) handleWhiteboard(c *Client, raw []byte, msg whiteboardMessage) {
	h.mu.Lock()
	if c.info == nil {
		h.mu.Unlock()
		return
	}

	senderInfo := *c.info
	room := strings.TrimSpace(msg.Room)
	if room == "" || room != senderInfo.Room {
		h.mu.Unlock()
		return
	}

	op := strings.TrimSpace(msg.Op)
	hostStream := h.roomHostStream[room]
	senderIsHost := senderInfo.Stream == hostStream
	_, senderIsCohost := h.roomCoHosts[room][senderInfo.Stream]
	locked := h.roomWhiteboardLock[room]

	if op == "lock" || op == "unlock" {
		if !(senderIsHost || senderIsCohost) {
			h.mu.Unlock()
			return
		}
		h.roomWhiteboardLock[room] = (op == "lock")
	}

	if (op == "draw" || op == "undo") && locked && !(senderIsHost || senderIsCohost) {
		h.mu.Unlock()
		return
	}
	if op == "clear" && !(senderIsHost || senderIsCohost) {
		h.mu.Unlock()
		return
	}

	h.mu.Unlock()

	var out map[string]any
	if err := json.Unmarshal(raw, &out); err != nil {
		return
	}

	out["room"] = room
	out["stream"] = senderInfo.Stream
	if _, ok := out["ts"]; !ok {
		out["ts"] = nowMs()
	}
	if _, ok := out["msg_id"]; !ok {
		out["msg_id"] = "wb_" + senderInfo.Stream + "_" + time.Now().Format("20060102150405.000")
	}

	if op == "lock" || op == "unlock" {
		h.broadcastMembers(room)
	}

	for _, peer := range h.clientsInRoom(room) {
		_ = peer.sendJSON(out)
	}
}

func (h *Hub) handleCmd(c *Client, msg cmdMessage) {
	room := strings.TrimSpace(msg.Room)
	to := strings.TrimSpace(msg.To)
	action := strings.TrimSpace(msg.Action)
	if room == "" || to == "" || action == "" {
		return
	}
	if action == "kick" {
		h.handleKick(c, room, to)
		return
	}
	if normalized := mediaAction(action); normalized != "" {
		h.handleMediaControl(c, room, to, normalized)
		return
	}

	h.handleRoomControl(c, room, to, action)
}

func (h *Hub) clientsInRoom(room string) []*Client {
	h.mu.RLock()
	defer h.mu.RUnlock()

	out := make([]*Client, 0)
	for c := range h.clients {
		if c.info != nil && c.info.Room == room {
			out = append(out, c)
		}
	}
	return out
}

func (h *Hub) findClientByRoomStreamLocked(room, stream string) *Client {
	for c := range h.clients {
		if c.info != nil && c.info.Room == room && c.info.Stream == stream {
			return c
		}
	}
	return nil
}

func (h *Hub) removeClientFromRoomLocked(c *Client) string {
	if c.info == nil {
		return ""
	}

	leaving := *c.info
	if pending := h.takeShareStopLocked(c); pending != nil {
		go h.failShareStop(pending, "target_left")
	}
	h.cancelRTCRequestsLocked(c)
	c.info = nil
	c.meeting = nil
	roomOccupied := false
	for peer := range h.clients {
		if peer.info != nil && peer.info.Room == leaving.Room {
			roomOccupied = true
			break
		}
	}
	if !roomOccupied {
		h.stopRecorderLocked(leaving.Room)
		if meeting := h.roomMeetings[leaving.Room]; meeting != nil && h.store != nil {
			go func() {
				meeting.mu.Lock()
				defer meeting.mu.Unlock()
				if h.store.Attendance(meeting.MeetingSession, "", meeting.Owner, true) != nil {
					log.Printf("[Archive] meeting close persistence failed")
				}
			}()
		}
		delete(h.roomMeetings, leaving.Room)
	}

	if cohosts, ok := h.roomCoHosts[leaving.Room]; ok {
		delete(cohosts, leaving.Stream)
		if len(cohosts) == 0 {
			delete(h.roomCoHosts, leaving.Room)
		}
	}

	if h.roomHostStream[leaving.Room] == leaving.Stream {
		delete(h.roomHostStream, leaving.Room)
	}

	return leaving.Room
}

func (h *Hub) detachClientRoomLocked(c *Client, reason string) string {
	if job := h.aiJobs[c]; job != nil {
		job.cancel()
	}
	if c.info == nil {
		return ""
	}

	leaving := *c.info
	room := h.removeClientFromRoomLocked(c)

	if h.store != nil {
		_ = h.store.AppendMeetingEvent(
			leaving.Room,
			"leave",
			leaving.User,
			leaving.Stream,
			"",
			map[string]any{"reason": reason},
		)
	}

	return room
}

func (h *Hub) detachClientRoom(c *Client, reason string) string {
	h.mu.Lock()
	room := h.detachClientRoomLocked(c, reason)
	h.mu.Unlock()
	return room
}

func (h *Hub) broadcastMembers(room string) {
	h.mu.Lock()

	roomClients := make([]*Client, 0)
	roomInfos := make([]ClientInfo, 0)

	for c := range h.clients {
		if c.info == nil || c.info.Room != room {
			continue
		}
		roomClients = append(roomClients, c)
		roomInfos = append(roomInfos, *c.info)
	}

	if len(roomInfos) == 0 {
		// Preserve in-flight removals until their remote result is known.
		pending := false
		for _, state := range h.roomKicks[room] {
			if state.pending {
				pending = true
				break
			}
		}
		if !pending {
			delete(h.roomKicks, room)
		}
		delete(h.roomHostStream, room)
		delete(h.roomCoHosts, room)
		delete(h.roomWhiteboardLock, room)
		h.mu.Unlock()
		return
	}

	live := make(map[string]struct{}, len(roomInfos))
	streams := make([]string, 0, len(roomInfos))
	for _, info := range roomInfos {
		live[info.Stream] = struct{}{}
		streams = append(streams, info.Stream)
	}

	hostStream := h.roomHostStream[room]
	if _, ok := live[hostStream]; !ok {
		hostStream = h.chooseHostLocked(room, streams)
		h.roomHostStream[room] = hostStream
	}

	cohosts := h.roomCoHosts[room]
	if cohosts == nil {
		cohosts = make(map[string]struct{})
	}
	for stream := range cohosts {
		if _, ok := live[stream]; !ok || stream == hostStream {
			delete(cohosts, stream)
		}
	}
	if len(cohosts) == 0 {
		delete(h.roomCoHosts, room)
	} else {
		h.roomCoHosts[room] = cohosts
	}

	members := make([]memberSnapshot, 0, len(roomInfos))
	for _, info := range roomInfos {
		role := "member"
		if info.Stream == hostStream {
			role = "host"
		} else if _, ok := cohosts[info.Stream]; ok {
			role = "cohost"
		}
		members = append(members, memberSnapshot{
			User:   info.User,
			Stream: info.Stream,
			Audio:  info.Audio,
			Video:  info.Video,
			Pub:    info.Publishing,
			Share:  info.Share,
			Role:   role,
		})
	}

	lockState := h.roomWhiteboardLock[room]
	recorderState := "off"
	var run *recorderRun
	var recorderWorker *Client
	var recorderMembers []recorderMember
	if run = h.recorders[room]; run != nil {
		recorderState = run.state
		recorderWorker = run.worker
		recorderMembers = h.recorderMembersLocked(run)
	}
	meetingID := ""
	if meeting := h.roomMeetings[room]; meeting != nil {
		meetingID = meeting.ID
	}
	h.mu.Unlock()

	msg := membersMessage{
		RecorderState: recorderState,
		SessionID:     meetingID,
		Type:          "members",
		Room:          room,
		Members:       members,
		WBLock:        lockState,
	}

	for _, c := range roomClients {
		_ = c.sendJSON(msg)
	}
	if run != nil && recorderWorker != nil {
		_ = recorderWorker.sendJSON(map[string]any{"type": "recorder_members", "run_id": run.id, "members": recorderMembers})
	}
}

func hashPassword(user, pwd string) string {
	raw := user + "|" + pwd + "|SmartMeet_v1"
	sum := sha256.Sum256([]byte(raw))
	return hex.EncodeToString(sum[:])
}
