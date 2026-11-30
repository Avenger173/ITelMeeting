package server

import (
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"testing"
	"time"

	"github.com/golang-jwt/jwt/v5"
	"github.com/gorilla/websocket"
)

func admissionFixture(t *testing.T, upstream http.HandlerFunc) (*Hub, *Client, *httptest.Server) {
	t.Helper()
	backend := httptest.NewServer(upstream)
	t.Cleanup(backend.Close)
	cfg := testRTCConfig()
	cfg.AdmissionEnabled, cfg.AdmissionListen, cfg.UpstreamURL = true, "127.0.0.1:7880", backend.URL
	h := NewHub(nil, cfg)
	c := &Client{auth: AuthState{Authed: true, User: "alice"}, info: &ClientInfo{
		Room: "r", User: "alice", Stream: "r_alice", RTCSession: strings.Repeat("a", 32),
	}}
	h.clients[c] = struct{}{}
	handler, err := h.RTCAdmissionHandler()
	if err != nil {
		t.Fatal(err)
	}
	front := httptest.NewServer(handler)
	t.Cleanup(front.Close)
	return h, c, front
}

func admissionToken(t *testing.T, h *Hub, c *Client, change func(jwt.MapClaims)) string {
	t.Helper()
	result, err := issueRTCToken(h.rtc, *c.info, time.Now())
	if err != nil {
		t.Fatal(err)
	}
	parsed, _, err := jwt.NewParser().ParseUnverified(result.Token, jwt.MapClaims{})
	if err != nil {
		t.Fatal(err)
	}
	claims := parsed.Claims.(jwt.MapClaims)
	if change != nil {
		change(claims)
	}
	raw, err := jwt.NewWithClaims(jwt.SigningMethodHS256, claims).SignedString([]byte(h.rtc.APISecret))
	if err != nil {
		t.Fatal(err)
	}
	return raw
}

func statusAt(t *testing.T, base, path, token string) int {
	t.Helper()
	req, _ := http.NewRequest("GET", base+path, nil)
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	response, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer response.Body.Close()
	return response.StatusCode
}

func TestAdmissionValidAndRefreshedTokens(t *testing.T) {
	h, c, front := admissionFixture(t, func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(204) })
	for _, change := range []func(jwt.MapClaims){nil, func(claims jwt.MapClaims) {
		// LiveKit refreshes exp/nbf and drops custom top-level extensions.
		delete(claims, "jti")
		claims["exp"] = time.Now().Add(10 * time.Minute).Unix()
	}} {
		token := admissionToken(t, h, c, change)
		for _, path := range []string{"/rtc", "/rtc/validate", "/rtc/v1", "/rtc/v1/validate"} {
			if statusAt(t, front.URL, path, token) != 204 {
				t.Fatal("legitimate request rejected")
			}
		}
	}
}

func TestAdmissionRejectsInvalidClaims(t *testing.T) {
	h, c, front := admissionFixture(t, func(w http.ResponseWriter, r *http.Request) { t.Error("invalid request reached SFU") })
	changes := map[string]func(jwt.MapClaims){
		"issuer":          func(m jwt.MapClaims) { m["iss"] = "other" },
		"expired":         func(m jwt.MapClaims) { m["exp"] = time.Now().Add(-time.Minute).Unix() },
		"no-exp":          func(m jwt.MapClaims) { delete(m, "exp") },
		"future-nbf":      func(m jwt.MapClaims) { m["nbf"] = time.Now().Add(time.Minute).Unix() },
		"future-iat":      func(m jwt.MapClaims) { m["iat"] = time.Now().Add(time.Minute).Unix() },
		"admin":           func(m jwt.MapClaims) { m["video"].(map[string]any)["roomAdmin"] = true },
		"mutable-session": func(m jwt.MapClaims) { m["video"].(map[string]any)["canUpdateOwnMetadata"] = true },
		"not-join":        func(m jwt.MapClaims) { m["video"].(map[string]any)["roomJoin"] = false },
	}
	for name, change := range changes {
		t.Run(name, func(t *testing.T) {
			if got := statusAt(t, front.URL, "/rtc", admissionToken(t, h, c, change)); got != 401 {
				t.Fatal(got)
			}
		})
	}
	for _, method := range []jwt.SigningMethod{jwt.SigningMethodHS512, jwt.SigningMethodNone} {
		key := any([]byte(h.rtc.APISecret))
		if method == jwt.SigningMethodNone {
			key = jwt.UnsafeAllowNoneSignatureType
		}
		raw, _ := jwt.NewWithClaims(method, jwt.MapClaims{"iss": h.rtc.APIKey, "exp": time.Now().Add(time.Hour).Unix()}).SignedString(key)
		if statusAt(t, front.URL, "/rtc", raw) != 401 {
			t.Fatal("wrong algorithm accepted")
		}
	}
	valid := admissionToken(t, h, c, nil)
	parts := strings.Split(valid, ".")
	parts[2] = strings.Repeat("A", 43)
	if statusAt(t, front.URL, "/rtc", strings.Join(parts, ".")) != 401 {
		t.Fatal("bad signature accepted")
	}
}

func TestAdmissionRequiresCurrentBusinessSession(t *testing.T) {
	for _, mutation := range []string{"leave", "rejoin", "closing", "logout", "kick-pending", "kick-committed", "restart"} {
		t.Run(mutation, func(t *testing.T) {
			h, c, front := admissionFixture(t, func(w http.ResponseWriter, r *http.Request) { t.Error("stale session reached SFU") })
			token := admissionToken(t, h, c, nil)
			h.mu.Lock()
			switch mutation {
			case "leave":
				h.removeClientFromRoomLocked(c)
			case "rejoin":
				c.info.RTCSession = strings.Repeat("b", 32)
			case "closing":
				c.closing = true
			case "logout":
				c.auth.Authed = false
			case "restart":
				delete(h.clients, c)
			default:
				h.roomKicks["r"] = map[string]*kickState{"alice": {pending: mutation == "kick-pending"}}
			}
			h.mu.Unlock()
			if statusAt(t, front.URL, "/rtc", token) != 403 {
				t.Fatal("stale token accepted")
			}
		})
	}
	for _, change := range []func(jwt.MapClaims){
		func(m jwt.MapClaims) { m["sub"] = "r_bob" },
		func(m jwt.MapClaims) { m["metadata"] = "{}" },
		func(m jwt.MapClaims) { m["metadata"] = `{"smartmeet_session":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"}` },
		func(m jwt.MapClaims) { m["video"].(map[string]any)["room"] = "another" },
	} {
		h, c, front := admissionFixture(t, func(w http.ResponseWriter, r *http.Request) { t.Error("wrong scope reached SFU") })
		if statusAt(t, front.URL, "/rtc", admissionToken(t, h, c, change)) != 403 {
			t.Fatal("wrong scope accepted")
		}
	}
}

func TestAdmissionRouteAndCredentialAmbiguity(t *testing.T) {
	h, c, front := admissionFixture(t, func(w http.ResponseWriter, r *http.Request) { t.Error("unexpected proxy request") })
	token := admissionToken(t, h, c, nil)
	for _, path := range []string{"/twirp/livekit.RoomService/RemoveParticipant", "/agent", "/", "/%72tc", "/rtc/../rtc", "/rtc/"} {
		if statusAt(t, front.URL, path, token) != 404 {
			t.Fatal("route allowed:", path)
		}
	}
	for _, query := range []string{"", "?access_token=a&access_token=b", "?access_token=other", "?bad=%zz"} {
		req := httptest.NewRequest("GET", "/rtc"+query, nil)
		if query != "" {
			req.Header.Set("Authorization", "Bearer "+token)
		}
		if _, ok := admissionCredential(req); ok {
			t.Fatal("ambiguous credentials accepted:", query)
		}
	}
	req := httptest.NewRequest("GET", "/rtc", nil)
	req.Header.Add("Authorization", "Bearer "+token)
	req.Header.Add("Authorization", "Bearer "+token)
	if _, ok := admissionCredential(req); ok {
		t.Fatal("repeated headers accepted")
	}
}

func TestAdmissionForwardsSDKRequestAndClosesWebSocketOnLeave(t *testing.T) {
	upstreamClosed := make(chan struct{})
	h, c, front := admissionFixture(t, func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("X-Forwarded-For") != "" {
			t.Error("untrusted forwarding header relayed")
		}
		if r.URL.Path == "/rtc/v1/validate" {
			body, _ := io.ReadAll(r.Body)
			if r.URL.Query().Get("join_request") != "a+b/=" || string(body) != "sdk-body" {
				t.Error("SDK data changed")
			}
			w.WriteHeader(204)
			return
		}
		ws, err := (&websocket.Upgrader{}).Upgrade(w, r, nil)
		if err != nil {
			t.Error(err)
			return
		}
		defer ws.Close()
		defer close(upstreamClosed)
		_ = ws.WriteMessage(websocket.TextMessage, []byte("ready"))
		_, _, _ = ws.ReadMessage()
	})
	token := admissionToken(t, h, c, nil)
	query := "?access_token=" + url.QueryEscape(token) + "&join_request=a%2Bb%2F%3D"
	req, _ := http.NewRequest("POST", front.URL+"/rtc/v1/validate"+query, strings.NewReader("sdk-body"))
	req.Header.Set("X-Forwarded-For", "attacker")
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	resp.Body.Close()
	if resp.StatusCode != 204 {
		t.Fatal(resp.StatusCode)
	}
	ws, _, err := websocket.DefaultDialer.Dial(strings.Replace(front.URL, "http:", "ws:", 1)+"/rtc"+query, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer ws.Close()
	if _, _, err := ws.ReadMessage(); err != nil {
		t.Fatal(err)
	}
	h.mu.Lock()
	h.removeClientFromRoomLocked(c)
	h.mu.Unlock()
	select {
	case <-upstreamClosed:
	case <-time.After(2 * time.Second):
		t.Fatal("membership removal left upstream open")
	}
	_ = ws.SetReadDeadline(time.Now().Add(time.Second))
	if _, _, err := ws.ReadMessage(); err == nil {
		t.Fatal("membership removal left client open")
	}
	if statusAt(t, front.URL, "/rtc", token) != 403 {
		t.Fatal("removed client reconnected")
	}
}

// Verify the session binding is standard metadata, rather than a top-level claim
// that would disappear when LiveKit refreshes the token.
func TestIssuedMetadataContainsSession(t *testing.T) {
	cfg := testRTCConfig()
	member := ClientInfo{Room: "r", User: "a", Stream: "r_a", RTCSession: strings.Repeat("a", 32)}
	result, err := issueRTCToken(cfg, member, time.Now())
	if err != nil {
		t.Fatal(err)
	}
	h := NewHub(nil, cfg)
	claims, ok := h.parseAdmissionToken(result.Token)
	var meta map[string]string
	if !ok || json.Unmarshal([]byte(claims.Metadata), &meta) != nil || meta["smartmeet_session"] != member.RTCSession {
		t.Fatal("session metadata missing")
	}
}
