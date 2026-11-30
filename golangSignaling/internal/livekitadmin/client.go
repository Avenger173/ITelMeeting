// Package livekitadmin implements the small RoomService subset used by meeting
// control. It follows the documented Twirp JSON API without importing a media SDK.
package livekitadmin

import (
	"bytes"
	"context"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strings"
	"time"

	"golangsignaling/internal/config"
)

type Client struct {
	endpoint    string
	key, secret string
	http        *http.Client
}

func New(cfg config.RTCConfig) (*Client, error) {
	if err := cfg.Validate(); err != nil {
		return nil, err
	}
	address := cfg.URL
	if cfg.AdmissionEnabled {
		address = cfg.UpstreamURL
	}
	u, err := url.Parse(address)
	if err != nil || u.Hostname() == "" {
		return nil, fmt.Errorf("invalid RTC admin address")
	}
	if u.Scheme == "wss" {
		u.Scheme = "https"
	} else if u.Scheme == "ws" {
		u.Scheme = "http"
	} else if u.Scheme != "http" && u.Scheme != "https" {
		return nil, fmt.Errorf("invalid RTC admin protocol")
	}
	u.Path = strings.TrimRight(u.Path, "/") + "/twirp/livekit.RoomService/"
	transport := http.DefaultTransport.(*http.Transport).Clone()
	transport.Proxy = nil // Never route this private admin credential via a system proxy.
	return &Client{endpoint: u.String(), key: cfg.APIKey, secret: cfg.APISecret,
		http: &http.Client{Timeout: 4 * time.Second, Transport: transport,
			CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}}, nil
}

func (c *Client) adminToken(room string) (string, error) {
	now := time.Now()
	claims, err := json.Marshal(map[string]any{"iss": c.key, "iat": now.Unix(),
		"nbf": now.Add(-5 * time.Second).Unix(), "exp": now.Add(time.Minute).Unix(),
		"video": map[string]any{"roomAdmin": true, "room": room}})
	if err != nil {
		return "", err
	}
	enc := base64.RawURLEncoding.EncodeToString
	message := enc([]byte(`{"alg":"HS256","typ":"JWT"}`)) + "." + enc(claims)
	mac := hmac.New(sha256.New, []byte(c.secret))
	_, _ = mac.Write([]byte(message))
	return message + "." + enc(mac.Sum(nil)), nil
}

// RemoveParticipant is idempotent when the room/participant has already gone.
// It does NOT revoke existing JWTs on a self-hosted LiveKit deployment.
func (c *Client) RemoveParticipant(ctx context.Context, room, identity string) error {
	_, err := c.call(ctx, "RemoveParticipant", room, identity, map[string]string{"room": room, "identity": identity}, nil)
	return err
}

func (c *Client) call(ctx context.Context, method, room, identity string, payload, result any) (bool, error) {
	if room == "" || identity == "" {
		return false, fmt.Errorf("room and identity required")
	}
	token, err := c.adminToken(room)
	if err != nil {
		return false, fmt.Errorf("RTC admin token creation failed")
	}
	body, err := json.Marshal(payload)
	if err != nil {
		return false, fmt.Errorf("RTC admin payload invalid")
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, c.endpoint+method, bytes.NewReader(body))
	if err != nil {
		return false, fmt.Errorf("RTC admin request creation failed")
	}
	req.Header.Set("Authorization", "Bearer "+token)
	req.Header.Set("Content-Type", "application/json")
	res, err := c.http.Do(req)
	if err != nil {
		return false, fmt.Errorf("RTC admin request failed or timed out")
	}
	defer res.Body.Close()
	if res.StatusCode >= 200 && res.StatusCode < 300 {
		if result != nil {
			if json.NewDecoder(io.LimitReader(res.Body, 65536)).Decode(result) != nil {
				return false, fmt.Errorf("RTC admin response invalid")
			}
			return true, nil
		}
		_, _ = io.Copy(io.Discard, io.LimitReader(res.Body, 65536))
		return true, nil
	}
	var remote struct {
		Code string `json:"code"`
	}
	_ = json.NewDecoder(io.LimitReader(res.Body, 65536)).Decode(&remote)
	if res.StatusCode == http.StatusNotFound && remote.Code == "not_found" {
		return false, nil
	}
	// Never expose response text, URLs or bearer tokens in logs/client messages.
	return false, fmt.Errorf("RTC admin returned HTTP %d", res.StatusCode)
}
