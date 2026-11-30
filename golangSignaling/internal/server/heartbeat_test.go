package server

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

func TestHeartbeatReleasesSilentConnectionAndKeepsResponsivePeer(t *testing.T) {
	for _, responsive := range []bool{false, true} {
		closed := make(chan struct{})
		upgrader := websocket.Upgrader{}
		endpoint := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
			connection, err := upgrader.Upgrade(writer, request, nil)
			if err != nil {
				t.Error(err)
				return
			}
			defer connection.Close()
			defer close(closed)
			client := &Client{conn: connection}
			client.readLoopWithHeartbeat(20*time.Millisecond, 150*time.Millisecond)
		}))
		connection, _, err := websocket.DefaultDialer.Dial(strings.Replace(endpoint.URL, "http:", "ws:", 1), nil)
		if err != nil {
			endpoint.Close()
			t.Fatal(err)
		}
		if responsive {
			go func() { _, _, _ = connection.ReadMessage() }()
			select {
			case <-closed:
				t.Error("responsive client was disconnected")
			case <-time.After(350 * time.Millisecond):
			}
		} else {
			select {
			case <-closed:
			case <-time.After(2 * time.Second):
				t.Error("silent client retained its session")
			}
		}
		connection.Close()
		endpoint.Close()
	}
}
