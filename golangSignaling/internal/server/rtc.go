package server

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"time"

	"golangsignaling/internal/config"
)

type rtcTokenRequest struct {
	Type      string `json:"type"`
	Room      string `json:"room"`
	Stream    string `json:"stream"`
	RequestID string `json:"request_id"`
}

type rtcErrorMessage struct {
	Type      string `json:"type"`
	Code      string `json:"code"`
	Msg       string `json:"msg"`
	RequestID string `json:"request_id,omitempty"`
}

type rtcTokenResponse struct {
	Type      string `json:"type"`
	URL       string `json:"url"`
	Room      string `json:"room"`
	Identity  string `json:"identity"`
	Token     string `json:"token"`
	ExpiresAt int64  `json:"expires_at"`
	RequestID string `json:"request_id"`
}

func (h *Hub) rtcIdentity(c *Client, req rtcTokenRequest) (ClientInfo, string) {
	h.mu.RLock()
	defer h.mu.RUnlock()
	if !c.auth.Authed {
		return ClientInfo{}, "auth_required"
	}
	if _, exists := h.clients[c]; !exists || c.info == nil {
		return ClientInfo{}, "not_joined"
	}
	info := *c.info
	if h.memberBlockedLocked(info.Room, c.auth.User) {
		return ClientInfo{}, "room_removed"
	}
	if info.User != c.auth.User || info.Stream != info.Room+"_"+c.auth.User {
		return ClientInfo{}, "identity_mismatch"
	}
	if req.Room != "" && req.Room != info.Room {
		return ClientInfo{}, "room_mismatch"
	}
	if req.Stream != "" && req.Stream != info.Stream {
		return ClientInfo{}, "identity_mismatch"
	}
	if len(req.RequestID) > 128 {
		return ClientInfo{}, "bad_args"
	}
	return info, ""
}

func (h *Hub) handleRTCToken(c *Client, req rtcTokenRequest) {
	info, code := h.rtcIdentity(c, req)
	if code != "" {
		_ = c.sendJSON(rtcErrorMessage{Type: "rtc_error", Code: code, Msg: "请使用已登录的当前房间身份请求媒体连接", RequestID: req.RequestID})
		return
	}
	if !h.rtc.Enabled {
		_ = c.sendJSON(rtcErrorMessage{Type: "rtc_error", Code: "rtc_disabled", Msg: "服务端尚未启用实时媒体服务", RequestID: req.RequestID})
		return
	}
	response, err := issueRTCToken(h.rtc, info, time.Now())
	if err != nil {
		_ = c.sendJSON(rtcErrorMessage{Type: "rtc_error", Code: "rtc_unavailable", Msg: "媒体连接凭据生成失败", RequestID: req.RequestID})
		return
	}
	response.RequestID = req.RequestID
	_ = c.sendJSON(response)
}

// Only issue HS256 tokens. Identity and room come from authenticated membership,
// never from arbitrary claims supplied by the caller. The API secret stays here.
func issueRTCToken(cfg config.RTCConfig, member ClientInfo, now time.Time) (rtcTokenResponse, error) {
	if !cfg.Enabled {
		return rtcTokenResponse{}, errors.New("RTC is disabled")
	}
	if err := cfg.Validate(); err != nil {
		return rtcTokenResponse{}, err
	}
	if member.User == "" || member.Room == "" || member.Stream != member.Room+"_"+member.User || len(member.RTCSession) != 32 {
		return rtcTokenResponse{}, fmt.Errorf("invalid authenticated RTC identity")
	}
	nonce := make([]byte, 16)
	if _, err := rand.Read(nonce); err != nil {
		return rtcTokenResponse{}, err
	}
	expires := now.Add(time.Duration(cfg.TTLSeconds) * time.Second).Unix()
	metadata, _ := json.Marshal(map[string]string{"smartmeet_session": member.RTCSession})
	payload := map[string]any{
		"iss": cfg.APIKey, "sub": member.Stream, "name": member.User,
		"iat": now.Unix(), "nbf": now.Add(-5 * time.Second).Unix(), "exp": expires,
		"jti":      hex.EncodeToString(nonce),
		"metadata": string(metadata),
		"video": map[string]any{"roomJoin": true, "room": member.Room,
			"canPublish": true, "canSubscribe": true, "canPublishData": false,
			"canUpdateOwnMetadata": false},
	}
	data, err := json.Marshal(payload)
	if err != nil {
		return rtcTokenResponse{}, err
	}
	encode := base64.RawURLEncoding.EncodeToString
	header := encode([]byte(`{"alg":"HS256","typ":"JWT"}`))
	message := header + "." + encode(data)
	mac := hmac.New(sha256.New, []byte(cfg.APISecret))
	_, _ = mac.Write([]byte(message))
	return rtcTokenResponse{Type: "rtc_token", URL: cfg.URL, Room: member.Room,
		Identity: member.Stream, Token: message + "." + encode(mac.Sum(nil)), ExpiresAt: expires}, nil
}
