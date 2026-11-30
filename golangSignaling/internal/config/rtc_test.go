package config

import (
	"strings"
	"testing"
)

func TestAdmissionConfigRequiresDistinctLoopbackUpstream(t *testing.T) {
	base := RTCConfig{Enabled: true, URL: "ws://192.168.16.132:7880", APIKey: "test", APISecret: strings.Repeat("x", 32), TTLSeconds: 300,
		AdmissionEnabled: true, AdmissionListen: "0.0.0.0:7880", UpstreamURL: "http://127.0.0.1:7885"}
	if err := base.Validate(); err != nil {
		t.Fatal(err)
	}
	for _, upstream := range []string{"http://192.168.16.132:7885", "http://localhost:7885", "http://127.0.0.1:7880", "http://127.0.0.1:99999", "http://127.0.0.1:0", "http://127.0.0.1", "http://u:p@127.0.0.1:7885", "http://127.0.0.1:7885/rtc"} {
		cfg := base
		cfg.UpstreamURL = upstream
		if cfg.Validate() == nil {
			t.Fatal("invalid upstream accepted:", upstream)
		}
	}
}
