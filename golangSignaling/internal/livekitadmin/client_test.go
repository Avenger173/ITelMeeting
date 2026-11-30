package livekitadmin

import (
	"context"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"golangsignaling/internal/config"
)

func adminFixture(t *testing.T, handler http.HandlerFunc) (*Client, *httptest.Server) {
	t.Helper()
	s := httptest.NewServer(handler)
	t.Cleanup(s.Close)
	c, err := New(config.RTCConfig{Enabled: true, URL: strings.Replace(s.URL, "http:", "ws:", 1),
		APIKey: "test-key", APISecret: strings.Repeat("secret", 8), TTLSeconds: 300})
	if err != nil {
		t.Fatal(err)
	}
	return c, s
}

func TestRemovalUsesSignedRoomScopedAdminRequest(t *testing.T) {
	c, _ := adminFixture(t, func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodPost || r.URL.Path != "/twirp/livekit.RoomService/RemoveParticipant" {
			t.Error("wrong endpoint")
		}
		parts := strings.Split(strings.TrimPrefix(r.Header.Get("Authorization"), "Bearer "), ".")
		if len(parts) != 3 {
			t.Error("missing bearer token")
			w.WriteHeader(401)
			return
		}
		mac := hmac.New(sha256.New, []byte(strings.Repeat("secret", 8)))
		mac.Write([]byte(parts[0] + "." + parts[1]))
		sig, _ := base64.RawURLEncoding.DecodeString(parts[2])
		if !hmac.Equal(sig, mac.Sum(nil)) {
			t.Error("invalid signature")
		}
		data, _ := base64.RawURLEncoding.DecodeString(parts[1])
		var claims struct {
			Iss   string
			Exp   int64
			Video map[string]any
		}
		if json.Unmarshal(data, &claims) != nil || claims.Iss != "test-key" || claims.Exp <= time.Now().Unix() || claims.Exp > time.Now().Unix()+61 {
			t.Error("invalid token claims")
		}
		if len(claims.Video) != 2 || claims.Video["roomAdmin"] != true || claims.Video["room"] != "room1" {
			t.Error("admin grant is not room-scoped")
		}
		var body map[string]string
		if json.NewDecoder(r.Body).Decode(&body) != nil || body["room"] != "room1" || body["identity"] != "room1_bob" {
			t.Error("incorrect target")
		}
		io.WriteString(w, "{}")
	})
	if err := c.RemoveParticipant(context.Background(), "room1", "room1_bob"); err != nil {
		t.Fatal(err)
	}
}

func TestRemovalFailureAndAbsence(t *testing.T) {
	for _, row := range []struct {
		status int
		body   string
		ok     bool
	}{
		{404, `{"code":"not_found"}`, true},
		{404, `missing proxy endpoint`, false},
		{401, `{"code":"unauthenticated","msg":"private-credential"}`, false},
		{500, `private-credential`, false},
	} {
		c, _ := adminFixture(t, func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(row.status); io.WriteString(w, row.body) })
		err := c.RemoveParticipant(context.Background(), "r", "u")
		if (err == nil) != row.ok {
			t.Fatalf("status %d: %v", row.status, err)
		}
		if err != nil && strings.Contains(err.Error(), "private-credential") {
			t.Fatal("private error text leaked")
		}
	}
}

func TestAdminDoesNotFollowRedirectOrIgnoreCancellation(t *testing.T) {
	called := false
	destination := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { called = true }))
	defer destination.Close()
	c, _ := adminFixture(t, func(w http.ResponseWriter, r *http.Request) { http.Redirect(w, r, destination.URL, 307) })
	if c.RemoveParticipant(context.Background(), "r", "u") == nil || called {
		t.Fatal("admin credential followed redirect")
	}
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	if c.RemoveParticipant(ctx, "r", "u") == nil {
		t.Fatal("cancelled request succeeded")
	}
}

func TestAdminUsesPrivateUpstreamWithAdmissionEnabled(t *testing.T) {
	called := false
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { called = true; io.WriteString(w, "{}") }))
	defer upstream.Close()
	c, err := New(config.RTCConfig{Enabled: true, URL: "ws://public.invalid:7880", APIKey: "test", APISecret: strings.Repeat("x", 32), TTLSeconds: 300,
		AdmissionEnabled: true, AdmissionListen: "0.0.0.0:7880", UpstreamURL: upstream.URL})
	if err != nil {
		t.Fatal(err)
	}
	if err := c.RemoveParticipant(context.Background(), "r", "r_a"); err != nil || !called {
		t.Fatal("private API not used:", err)
	}
}
