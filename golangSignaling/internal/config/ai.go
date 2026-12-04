package config

import (
	"fmt"
	"net"
	"net/url"
	"strings"

	ini "gopkg.in/ini.v1"
)

type AIConfig struct {
	Enabled         bool
	AssistantURL    string
	MeetingURL      string
	WorkerSignalURL string
	InternalKey     string
}

func loadAIConfig(file *ini.File) (AIConfig, error) {
	section := file.Section("ai_services")
	settings := AIConfig{Enabled: section.Key("enabled").MustBool(false), AssistantURL: section.Key("assistant_url").MustString("http://127.0.0.1:18080"),
		MeetingURL: section.Key("meeting_url").MustString("http://127.0.0.1:18081"), WorkerSignalURL: section.Key("worker_signal_url").MustString("ws://127.0.0.1:9001"), InternalKey: section.Key("internal_key").String()}
	if !settings.Enabled {
		return settings, nil
	}
	if len(settings.InternalKey) < 32 || len(settings.InternalKey) > 256 || strings.ContainsAny(settings.InternalKey, "\r\n") {
		return settings, fmt.Errorf("ai_services requires a private internal_key of 32-256 bytes")
	}
	for _, endpoint := range []string{settings.AssistantURL, settings.MeetingURL, settings.WorkerSignalURL} {
		address, err := url.Parse(endpoint)
		if err != nil || address.User != nil || address.RawQuery != "" || address.Fragment != "" || address.Path != "" || (address.Scheme != "http" && address.Scheme != "ws") || !net.ParseIP(address.Hostname()).IsLoopback() {
			return settings, fmt.Errorf("ai_services endpoints must be loopback HTTP/WS origins")
		}
	}
	if !strings.HasPrefix(settings.AssistantURL, "http://") || !strings.HasPrefix(settings.MeetingURL, "http://") || !strings.HasPrefix(settings.WorkerSignalURL, "ws://") {
		return settings, fmt.Errorf("ai_services endpoint schemes do not match their roles")
	}
	return settings, nil
}
