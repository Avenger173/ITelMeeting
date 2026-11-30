package config

import (
	"fmt"
	"net"
	"net/url"
	"os"
	"strconv"
	"strings"

	ini "gopkg.in/ini.v1"
)

type RTCConfig struct {
	Enabled          bool
	URL              string
	APIKey           string
	APISecret        string
	TTLSeconds       int
	AdmissionEnabled bool
	RecorderEnabled  bool
	AdmissionListen  string
	UpstreamURL      string
}

func loadRTCConfig(file *ini.File) (RTCConfig, error) {
	section := file.Section("rtc")
	cfg := RTCConfig{
		Enabled:          section.Key("enabled").MustBool(false),
		URL:              strings.TrimSpace(section.Key("url").String()),
		APIKey:           strings.TrimSpace(section.Key("api_key").String()),
		APISecret:        strings.TrimSpace(section.Key("api_secret").String()),
		TTLSeconds:       section.Key("ttl_seconds").MustInt(300),
		AdmissionEnabled: section.Key("admission_enabled").MustBool(false),
		RecorderEnabled:  section.Key("recorder_enabled").MustBool(false),
		AdmissionListen:  strings.TrimSpace(section.Key("admission_listen").MustString("0.0.0.0:7880")),
		UpstreamURL:      strings.TrimSpace(section.Key("upstream_url").MustString("http://127.0.0.1:7885")),
	}
	if value := os.Getenv("SMARTMEET_RTC_API_KEY"); value != "" {
		cfg.APIKey = value
	}
	if value := os.Getenv("SMARTMEET_RTC_API_SECRET"); value != "" {
		cfg.APISecret = value
	}
	return cfg, cfg.Validate()
}

func (c RTCConfig) Validate() error {
	if c.RecorderEnabled && (!c.Enabled || !c.AdmissionEnabled) {
		return fmt.Errorf("RTC recorder requires enabled media admission")
	}
	if !c.Enabled {
		return nil
	}
	address, err := url.Parse(c.URL)
	if err != nil || address.Hostname() == "" || (address.Scheme != "ws" && address.Scheme != "wss") || address.User != nil || address.RawQuery != "" || address.Fragment != "" {
		return fmt.Errorf("rtc.url must be a ws/wss server URL without credentials or query")
	}
	if c.APIKey == "" || len(c.APISecret) < 32 {
		return fmt.Errorf("enabled RTC requires a private API key and secret of at least 32 bytes")
	}
	if c.TTLSeconds < 60 || c.TTLSeconds > 900 {
		return fmt.Errorf("rtc.ttl_seconds must be between 60 and 900")
	}
	if c.AdmissionEnabled {
		_, listenPort, err := net.SplitHostPort(c.AdmissionListen)
		port, portErr := strconv.Atoi(listenPort)
		if err != nil || portErr != nil || port < 1 || port > 65535 {
			return fmt.Errorf("rtc.admission_listen must be a valid TCP address")
		}
		upstream, err := url.Parse(c.UpstreamURL)
		if err != nil || (upstream.Scheme != "http" && upstream.Scheme != "https") || upstream.User != nil || upstream.RawQuery != "" || upstream.Fragment != "" || (upstream.Path != "" && upstream.Path != "/") {
			return fmt.Errorf("rtc.upstream_url must be an HTTP(S) loopback URL without path or credentials")
		}
		ip := net.ParseIP(upstream.Hostname())
		upstreamPort, portErr := strconv.Atoi(upstream.Port())
		if ip == nil || !ip.IsLoopback() || portErr != nil || upstreamPort < 1 || upstreamPort > 65535 || upstreamPort == port {
			return fmt.Errorf("RTC upstream must use a distinct loopback port")
		}
		if address.Path != "" && address.Path != "/" {
			return fmt.Errorf("admission RTC URL must not include a path prefix")
		}
	}
	return nil
}
