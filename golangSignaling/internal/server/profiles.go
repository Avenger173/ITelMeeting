package server

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"golangsignaling/internal/storage"
	"image/png"
	"strings"
	"time"
)

type profileRepository interface {
	Profiles(string, []string) ([]storage.Profile, error)
	UpdateAvatar(string, string) error
}

func cleanAvatar(value string) (string, error) {
	if len(value) == 8 && strings.HasPrefix(value, "preset:") && value[7] >= '0' && value[7] <= '5' {
		return value, nil
	}
	if !strings.HasPrefix(value, "png:") || len(value) > 65540 {
		return "", fmt.Errorf("invalid avatar")
	}
	data, err := base64.StdEncoding.Strict().DecodeString(value[4:])
	if err != nil || len(data) > 48*1024 {
		return "", fmt.Errorf("invalid avatar")
	}
	dimensions, err := png.DecodeConfig(bytes.NewReader(data))
	if err != nil || dimensions.Width != 96 || dimensions.Height != 96 {
		return "", fmt.Errorf("invalid dimensions")
	}
	picture, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return "", err
	}
	var sanitized bytes.Buffer
	if err = png.Encode(&sanitized, picture); err != nil || sanitized.Len() > 48*1024 {
		return "", fmt.Errorf("invalid image")
	}
	return "png:" + base64.StdEncoding.EncodeToString(sanitized.Bytes()), nil
}

func (hub *Hub) handleProfile(client *Client, raw []byte) {
	var request struct {
		Type      string   `json:"type"`
		RequestID string   `json:"request_id"`
		Users     []string `json:"users,omitempty"`
		Avatar    string   `json:"avatar,omitempty"`
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.DisallowUnknownFields()
	fail := func(code string) {
		_ = client.sendJSON(map[string]any{"type": "profile_error", "request_id": request.RequestID, "code": code})
	}
	if decoder.Decode(&request) != nil || len(request.RequestID) > 128 {
		fail("bad_args")
		return
	}
	hub.mu.RLock()
	valid := client.auth.Authed && !client.closing
	user := client.auth.User
	hub.mu.RUnlock()
	if !valid {
		fail("auth_required")
		return
	}
	if hub.profileStore == nil {
		fail("storage_unavailable")
		return
	}
	if request.Type == "profile_get" {
		if len(request.Users) == 0 || len(request.Users) > 8 || request.Avatar != "" {
			fail("bad_args")
			return
		}
		for _, name := range request.Users {
			if len(name) == 0 || len(name) > 128 {
				fail("bad_args")
				return
			}
		}
		profiles, err := hub.profileStore.Profiles(user, request.Users)
		if err != nil {
			fail("storage_unavailable")
			return
		}
		_ = client.sendJSON(map[string]any{"type": "profiles", "request_id": request.RequestID, "profiles": profiles})
		return
	}
	if len(request.Users) != 0 || request.RequestID == "" {
		fail("bad_args")
		return
	}
	avatar, err := cleanAvatar(request.Avatar)
	if err != nil {
		fail("invalid_avatar")
		return
	}
	if time.Since(client.lastProfileUpdate) < time.Second {
		fail("rate_limited")
		return
	}
	client.lastProfileUpdate = time.Now()
	if err = hub.profileStore.UpdateAvatar(user, avatar); err != nil {
		fail("storage_unavailable")
		return
	}
	profile := storage.Profile{User: user, Avatar: avatar}
	_ = client.sendJSON(map[string]any{"type": "profile_saved", "request_id": request.RequestID, "profile": profile})
	hub.mu.RLock()
	peers := []*Client{}
	for peer := range hub.clients {
		if peer != client && peer.auth.Authed && !peer.closing {
			peers = append(peers, peer)
		}
	}
	hub.mu.RUnlock()
	for _, peer := range peers {
		hub.mu.RLock()
		viewer := peer.auth.User
		hub.mu.RUnlock()
		visible, readErr := hub.profileStore.Profiles(viewer, []string{user})
		if readErr == nil && len(visible) == 1 {
			_ = peer.sendJSON(map[string]any{"type": "profiles", "profiles": visible})
		}
	}
}
