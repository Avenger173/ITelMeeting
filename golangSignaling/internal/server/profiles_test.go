package server

import (
	"bytes"
	"encoding/base64"
	"golangsignaling/internal/storage"
	"image"
	"image/png"
	"sync"
	"testing"
)

type memoryProfiles struct {
	mu     sync.Mutex
	values map[string]string
}

func (store *memoryProfiles) Profiles(viewer string, users []string) ([]storage.Profile, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	result := []storage.Profile{}
	for _, user := range users {
		if user == viewer {
			result = append(result, storage.Profile{User: user, Avatar: store.values[user]})
		}
	}
	return result, nil
}
func (store *memoryProfiles) UpdateAvatar(user, avatar string) error {
	store.mu.Lock()
	defer store.mu.Unlock()
	store.values[user] = avatar
	return nil
}

func TestAvatarSanitizing(test *testing.T) {
	var data bytes.Buffer
	if err := png.Encode(&data, image.NewNRGBA(image.Rect(0, 0, 96, 96))); err != nil {
		test.Fatal(err)
	}
	value := "png:" + base64.StdEncoding.EncodeToString(data.Bytes())
	if _, err := cleanAvatar(value); err != nil {
		test.Fatal(err)
	}
	for _, candidate := range []string{"preset:6", "preset:-1", "https://example.test/avatar.png", "file:///private.png", "png:invalid", "png:" + base64.StdEncoding.EncodeToString([]byte("<svg onload='evil'>"))} {
		if _, err := cleanAvatar(candidate); err == nil {
			test.Fatal("unsafe avatar accepted")
		}
	}
	for index := 0; index < 6; index++ {
		candidate := "preset:" + string(rune('0'+index))
		if got, err := cleanAvatar(candidate); err != nil || got != candidate {
			test.Fatal("preset rejected")
		}
	}
	data.Reset()
	_ = png.Encode(&data, image.NewNRGBA(image.Rect(0, 0, 32, 32)))
	if _, err := cleanAvatar("png:" + base64.StdEncoding.EncodeToString(data.Bytes())); err == nil {
		test.Fatal("wrong dimensions accepted")
	}
}
func TestAvatarIdentityAndVisibility(test *testing.T) {
	hub, connect := chatFixture(test)
	hub.profileStore = &memoryProfiles{values: map[string]string{}}
	alice, bob := connect("alice"), connect("bob")
	chatSend(test, alice, map[string]any{"type": "profile_set", "request_id": "spoof", "user": "bob", "avatar": "preset:1"})
	if chatRead(test, alice, "profile_error")["code"] != "bad_args" {
		test.Fatal("identity override accepted")
	}
	chatSend(test, alice, map[string]any{"type": "profile_set", "request_id": "save", "avatar": "preset:2"})
	saved := chatRead(test, alice, "profile_saved")
	if saved["profile"].(map[string]any)["user"] != "alice" {
		test.Fatal("wrong owner")
	}
	chatSend(test, bob, map[string]any{"type": "profile_get", "users": []string{"alice", "bob"}})
	rows := chatRead(test, bob, "profiles")["profiles"].([]any)
	if len(rows) != 1 || rows[0].(map[string]any)["user"] != "bob" {
		test.Fatal("unrelated profile disclosed")
	}
	chatSend(test, alice, map[string]any{"type": "profile_get", "users": []string{"alice"}})
	rows = chatRead(test, alice, "profiles")["profiles"].([]any)
	if rows[0].(map[string]any)["avatar"] != "preset:2" {
		test.Fatal("save did not persist")
	}
}
