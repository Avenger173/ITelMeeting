package server

import (
	"context"
	"encoding/json"
	"io"
	"log"
	"net/http"
	"net/http/httputil"
	"net/url"
	"strings"

	"github.com/golang-jwt/jwt/v5"
)

type admissionClaims struct {
	jwt.RegisteredClaims
	Metadata string `json:"metadata"`
	Video    struct {
		CanPublish           bool   `json:"canPublish"`
		CanPublishData       bool   `json:"canPublishData"`
		CanSubscribe         bool   `json:"canSubscribe"`
		Room                 string `json:"room"`
		RoomJoin             bool   `json:"roomJoin"`
		RoomAdmin            bool   `json:"roomAdmin"`
		CanUpdateOwnMetadata bool   `json:"canUpdateOwnMetadata"`
	} `json:"video"`
}

// Cancel registered HTTP/WebSocket proxy requests when a business membership is
// replaced or removed. ReverseProxy closes upgraded upstreams on cancellation.
// Caller holds h.mu. No network I/O is performed by context.CancelFunc.
func (h *Hub) cancelRTCRequestsLocked(c *Client) {
	for id, cancel := range c.rtcRequests {
		cancel()
		delete(c.rtcRequests, id)
	}
}

func (h *Hub) parseAdmissionToken(raw string) (*admissionClaims, bool) {
	if len(raw) == 0 || len(raw) > 16384 {
		return nil, false
	}
	claims := &admissionClaims{}
	token, err := jwt.ParseWithClaims(raw, claims, func(t *jwt.Token) (any, error) {
		return []byte(h.rtc.APISecret), nil
	}, jwt.WithValidMethods([]string{"HS256"}), jwt.WithIssuer(h.rtc.APIKey), jwt.WithExpirationRequired(), jwt.WithIssuedAt())
	if err != nil || !token.Valid || !claims.Video.RoomJoin || claims.Video.RoomAdmin || claims.Video.CanUpdateOwnMetadata {
		return nil, false
	}
	return claims, true
}

func admissionCredential(r *http.Request) (string, bool) {
	values, err := url.ParseQuery(r.URL.RawQuery)
	if err != nil || len(values["access_token"]) > 1 || len(r.Header.Values("Authorization")) > 1 {
		return "", false
	}
	queryToken := values.Get("access_token")
	header := r.Header.Get("Authorization")
	if header == "" {
		return queryToken, queryToken != ""
	}
	if !strings.HasPrefix(header, "Bearer ") {
		return "", false
	}
	token := strings.TrimPrefix(header, "Bearer ")
	if token == "" || (queryToken != "" && token != queryToken) {
		return "", false
	}
	return token, true
}

// Authorization and registration are atomic relative to membership removal.
// Metadata survives LiveKit's server-side token refresh, unlike arbitrary JWT
// extension fields. A new join gets a new session even for the same account.
func (h *Hub) admitRTC(r *http.Request, claims *admissionClaims) (*http.Request, func(), bool) {
	var metadata struct {
		Session  string `json:"smartmeet_session"`
		Recorder string `json:"smartmeet_recorder"`
	}
	if json.Unmarshal([]byte(claims.Metadata), &metadata) != nil {
		return nil, nil, false
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	if metadata.Recorder != "" {
		return h.admitRecorderLocked(r, claims)
	}
	if len(metadata.Session) != 32 {
		return nil, nil, false
	}
	for c := range h.clients {
		if c.closing || !c.auth.Authed || c.info == nil {
			continue
		}
		info := c.info
		if info.Room != claims.Video.Room || info.Stream != claims.Subject || info.User != c.auth.User || info.Stream != info.Room+"_"+info.User {
			continue
		}
		if info.RTCSession != metadata.Session || h.memberBlockedLocked(info.Room, info.User) {
			continue
		}
		if len(c.rtcRequests) >= 8 {
			return nil, nil, false
		}
		ctx, cancel := context.WithCancel(r.Context())
		h.rtcRequestSequence++
		id := h.rtcRequestSequence
		if c.rtcRequests == nil {
			c.rtcRequests = make(map[uint64]context.CancelFunc)
		}
		c.rtcRequests[id] = cancel
		cleanup := func() { cancel(); h.mu.Lock(); delete(c.rtcRequests, id); h.mu.Unlock() }
		return r.WithContext(ctx), cleanup, true
	}
	return nil, nil, false
}

// RTCAdmissionHandler exposes only SDK signal endpoints. SFU management remains
// on the private loopback listener, so neither /twirp nor encoded path variants
// can bypass the business admission check.
func (h *Hub) RTCAdmissionHandler() (http.Handler, error) {
	if err := h.rtc.Validate(); err != nil {
		return nil, err
	}
	upstream, err := url.Parse(h.rtc.UpstreamURL)
	if err != nil || !h.rtc.Enabled || !h.rtc.AdmissionEnabled {
		return nil, io.ErrClosedPipe
	}
	transport := http.DefaultTransport.(*http.Transport).Clone()
	transport.Proxy = nil
	proxy := &httputil.ReverseProxy{
		Rewrite: func(p *httputil.ProxyRequest) {
			p.SetURL(upstream)
			// SetURL's query cleanup may change SDK protobuf/query encoding.
			p.Out.URL.RawQuery = p.In.URL.RawQuery
			p.Out.Header.Del("Forwarded")
			p.Out.Header.Del("X-Forwarded-For")
			p.Out.Header.Del("X-Forwarded-Host")
			p.Out.Header.Del("X-Forwarded-Proto")
		},
		Transport: transport,
		ErrorLog:  log.New(io.Discard, "", 0), // URLs can carry bearer credentials.
		ErrorHandler: func(w http.ResponseWriter, r *http.Request, _ error) {
			http.Error(w, "RTC upstream unavailable", http.StatusBadGateway)
		},
	}
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store")
		if r.URL.RawPath != "" {
			http.NotFound(w, r)
			return
		}
		switch r.URL.Path {
		case "/healthz":
			w.WriteHeader(http.StatusOK)
			_, _ = io.WriteString(w, "ok")
			return
		case "/rtc", "/rtc/validate", "/rtc/v1", "/rtc/v1/validate":
		default:
			http.NotFound(w, r)
			return
		}
		if r.Method != http.MethodGet && r.Method != http.MethodPost {
			w.WriteHeader(http.StatusMethodNotAllowed)
			return
		}
		raw, ok := admissionCredential(r)
		if !ok {
			http.Error(w, "RTC admission denied", http.StatusUnauthorized)
			return
		}
		claims, ok := h.parseAdmissionToken(raw)
		if !ok {
			http.Error(w, "RTC admission denied", http.StatusUnauthorized)
			return
		}
		request, done, ok := h.admitRTC(r, claims)
		if !ok {
			http.Error(w, "RTC admission denied", http.StatusForbidden)
			return
		}
		defer done()
		proxy.ServeHTTP(w, request)
	}), nil
}
