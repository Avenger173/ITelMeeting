package livekitadmin

import (
	"context"
	"encoding/json"
	"io"
	"net/http"
	"strings"
	"testing"
)

func TestMuteSelectsRequestedMediaAndConfirmsResult(t *testing.T) {
	for _, video := range []bool{false, true} {
		calls := 0
		client, _ := adminFixture(t, func(writer http.ResponseWriter, request *http.Request) {
			if request.Header.Get("Authorization") == "" {
				t.Error("missing private credential")
			}
			if strings.HasSuffix(request.URL.Path, "/GetParticipant") {
				io.WriteString(writer, `{"identity":"r_bob","tracks":[{"sid":"mic"},{"sid":"cam","type":"VIDEO"},{"sid":"old-mic","type":0,"muted":true},{"sid":"data","type":"DATA"}]}`)
				return
			}
			if !strings.HasSuffix(request.URL.Path, "/MutePublishedTrack") {
				t.Error("wrong API")
			}
			var body map[string]any
			if json.NewDecoder(request.Body).Decode(&body) != nil || body["muted"] != true || body["room"] != "r" || body["identity"] != "r_bob" {
				t.Error("wrong mute request")
			}
			expected := "mic"
			if video {
				expected = "cam"
			}
			if body["track_sid"] != expected {
				t.Error("wrong media selected")
			}
			calls++
			json.NewEncoder(writer).Encode(map[string]any{"track": map[string]any{"sid": expected, "muted": true}})
		})
		count, err := client.MuteTracks(context.Background(), "r", "r_bob", video)
		expected := 2
		if video {
			expected = 1
		}
		if err != nil || count != expected || calls != 1 {
			t.Fatalf("count=%d calls=%d err=%v", count, calls, err)
		}
	}
}

func TestMuteDoesNotTreatMissingOrIncorrectTrackConfirmationAsSuccess(t *testing.T) {
	for _, body := range []string{`{}`, `{"track":{"sid":"mic","muted":false}}`, `{"track":{"sid":"other","muted":true}}`, `invalid`} {
		client, _ := adminFixture(t, func(writer http.ResponseWriter, request *http.Request) {
			if strings.HasSuffix(request.URL.Path, "/GetParticipant") {
				io.WriteString(writer, `{"identity":"r_bob","tracks":[{"sid":"mic","type":"AUDIO"}]}`)
				return
			}
			io.WriteString(writer, body)
		})
		if _, err := client.MuteTracks(context.Background(), "r", "r_bob", false); err == nil {
			t.Fatal("invalid confirmation accepted")
		}
	}
}

func TestMuteAbsenceAndPartialFailure(t *testing.T) {
	client, _ := adminFixture(t, func(writer http.ResponseWriter, request *http.Request) {
		writer.WriteHeader(404)
		io.WriteString(writer, `{"code":"not_found"}`)
	})
	if count, err := client.MuteTracks(context.Background(), "r", "r_bob", false); count != 0 || err != nil {
		t.Fatal(count, err)
	}
	client, _ = adminFixture(t, func(writer http.ResponseWriter, request *http.Request) {
		if strings.HasSuffix(request.URL.Path, "/GetParticipant") {
			io.WriteString(writer, `{"identity":"r_bob","tracks":[{"sid":"one"},{"sid":"two"}]}`)
			return
		}
		var body map[string]any
		json.NewDecoder(request.Body).Decode(&body)
		if body["track_sid"] == "one" {
			io.WriteString(writer, `{"track":{"sid":"one","muted":true}}`)
			return
		}
		writer.WriteHeader(500)
		io.WriteString(writer, "private-response-must-not-leak")
	})
	count, err := client.MuteTracks(context.Background(), "r", "r_bob", false)
	if count != 1 || err == nil || strings.Contains(err.Error(), "private-response") {
		t.Fatal(count, err)
	}
}
