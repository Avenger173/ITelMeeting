package server

import (
	"crypto/hmac"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"strings"
	"testing"
	"time"

	"golangsignaling/internal/config"
)

func testRTCConfig() config.RTCConfig {
	return config.RTCConfig{Enabled: true, URL: "ws://127.0.0.1:7880", APIKey: "test-key",
		APISecret: strings.Repeat("x", 32), TTLSeconds: 300}
}

func TestRTCTokenSignatureAndScope(t *testing.T) {
	cfg := testRTCConfig()
	now := time.Unix(1800000000, 0)
	member := ClientInfo{Room: "room1", User: "alice", Stream: "room1_alice", RTCSession: strings.Repeat("a", 32)}
	result, err := issueRTCToken(cfg, member, now)
	if err != nil {
		t.Fatal(err)
	}
	parts := strings.Split(result.Token, ".")
	if len(parts) != 3 {
		t.Fatal("invalid JWT structure")
	}
	signature, err := base64.RawURLEncoding.DecodeString(parts[2])
	if err != nil {
		t.Fatal(err)
	}
	mac := hmac.New(sha256.New, []byte(cfg.APISecret))
	mac.Write([]byte(parts[0] + "." + parts[1]))
	if !hmac.Equal(signature, mac.Sum(nil)) {
		t.Fatal("signature verification failed")
	}
	var claims struct {
		Iss   string         `json:"iss"`
		Sub   string         `json:"sub"`
		Exp   int64          `json:"exp"`
		Nbf   int64          `json:"nbf"`
		Video map[string]any `json:"video"`
	}
	data, _ := base64.RawURLEncoding.DecodeString(parts[1])
	if err := json.Unmarshal(data, &claims); err != nil {
		t.Fatal(err)
	}
	if claims.Sub != member.Stream || claims.Iss != cfg.APIKey || claims.Exp != now.Unix()+300 || claims.Nbf != now.Unix()-5 {
		t.Fatal("identity or expiry mismatch")
	}
	if claims.Video["room"] != member.Room || claims.Video["roomJoin"] != true || claims.Video["canPublishData"] != false {
		t.Fatal("incorrect room grant")
	}
	for _, name := range []string{"roomAdmin", "roomCreate", "roomList", "roomRecord", "ingressAdmin"} {
		if _, ok := claims.Video[name]; ok {
			t.Fatal("unnecessary grant:", name)
		}
	}
	encoded, _ := json.Marshal(result)
	if strings.Contains(string(encoded), cfg.APISecret) {
		t.Fatal("server secret leaked")
	}
	second, _ := issueRTCToken(cfg, member, now)
	if second.Token == result.Token {
		t.Fatal("tokens must have fresh identifiers")
	}
}

func TestRTCIdentityRequiresAuthenticatedMembership(t *testing.T) {
	h := NewHub(nil, testRTCConfig())
	c := &Client{}
	h.clients[c] = struct{}{}
	if _, code := h.rtcIdentity(c, rtcTokenRequest{}); code != "auth_required" {
		t.Fatal(code)
	}
	c.auth = AuthState{Authed: true, User: "alice"}
	if _, code := h.rtcIdentity(c, rtcTokenRequest{}); code != "not_joined" {
		t.Fatal(code)
	}
	c.info = &ClientInfo{Room: "room1", User: "alice", Stream: "room1_alice"}
	if _, code := h.rtcIdentity(c, rtcTokenRequest{Room: "room2"}); code != "room_mismatch" {
		t.Fatal(code)
	}
	if _, code := h.rtcIdentity(c, rtcTokenRequest{Stream: "room1_bob"}); code != "identity_mismatch" {
		t.Fatal(code)
	}
	if _, code := h.rtcIdentity(c, rtcTokenRequest{}); code != "" {
		t.Fatal(code)
	}
	c.info.Stream = "room1_bob"
	if _, code := h.rtcIdentity(c, rtcTokenRequest{}); code != "identity_mismatch" {
		t.Fatal(code)
	}
}

func TestInvalidRTCConfigRejected(t *testing.T) {
	for _, modify := range []func(*config.RTCConfig){
		func(c *config.RTCConfig) { c.URL = "http://server" },
		func(c *config.RTCConfig) { c.APISecret = "short" },
		func(c *config.RTCConfig) { c.TTLSeconds = 86400 },
	} {
		cfg := testRTCConfig()
		modify(&cfg)
		if _, err := issueRTCToken(cfg, ClientInfo{Room: "r", User: "a", Stream: "r_a"}, time.Now()); err == nil {
			t.Fatal("invalid config accepted")
		}
	}
}
