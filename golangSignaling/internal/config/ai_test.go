package config

import (
	"strings"
	"testing"

	ini "gopkg.in/ini.v1"
)

func TestAIServiceEndpointsStayInternal(test *testing.T) {
	for _, endpoint := range []string{"http://8.8.8.8:18080", "http://127.0.0.1:18080/path", "http://user@127.0.0.1:18080", "http://127.0.0.1:18080?next=bad"} {
		file, _ := ini.Load([]byte("[ai_services]\nenabled=true\ninternal_key=" + strings.Repeat("x", 48) + "\nassistant_url=" + endpoint))
		if _, err := loadAIConfig(file); err == nil {
			test.Fatal("accepted non-internal origin")
		}
	}
	file, _ := ini.Load([]byte("[ai_services]\nenabled=true\ninternal_key=" + strings.Repeat("x", 48)))
	if _, err := loadAIConfig(file); err != nil {
		test.Fatal(err)
	}
}
