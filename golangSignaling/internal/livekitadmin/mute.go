package livekitadmin

import (
	"context"
	"encoding/json"
	"fmt"
)

type trackInfo struct {
	SID   string          `json:"sid"`
	Type  json.RawMessage `json:"type"`
	Muted bool            `json:"muted"`
}

func trackMatches(raw json.RawMessage, video bool) bool {
	if video {
		return string(raw) == `"VIDEO"` || string(raw) == "1"
	}
	return len(raw) == 0 || string(raw) == `"AUDIO"` || string(raw) == "0"
}

func (c *Client) MuteTracks(ctx context.Context, room, identity string, video bool) (int, error) {
	var participant struct {
		Identity string      `json:"identity"`
		Tracks   []trackInfo `json:"tracks"`
	}
	found, err := c.call(ctx, "GetParticipant", room, identity, map[string]string{"room": room, "identity": identity}, &participant)
	if err != nil || !found {
		return 0, err
	}
	if participant.Identity != identity {
		return 0, fmt.Errorf("RTC participant identity mismatch")
	}
	count := 0
	for _, track := range participant.Tracks {
		if !trackMatches(track.Type, video) {
			continue
		}
		if track.SID == "" {
			return count, fmt.Errorf("RTC track identity missing")
		}
		if !track.Muted {
			var response struct {
				Track *trackInfo `json:"track"`
			}
			found, err = c.call(ctx, "MutePublishedTrack", room, identity, map[string]any{
				"room": room, "identity": identity, "track_sid": track.SID, "muted": true,
			}, &response)
			if err != nil {
				return count, err
			}
			if !found || response.Track == nil || response.Track.SID != track.SID || !response.Track.Muted {
				return count, fmt.Errorf("RTC track mute not confirmed")
			}
		}
		count++
	}
	return count, nil
}
