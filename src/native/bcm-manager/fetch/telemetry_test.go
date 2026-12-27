package main

import (
	"bytes"
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestTelemetryHeadersAndNoPublisherCredential(t *testing.T) {
	for key, value := range map[string]string{"BCM_META_DEVICE_PIN": "0123ABCD", "BCM_META_APP_ID": "bcman.blackcurrant.cloud", "BCM_META_APP_NAME": "BC Manager", "BCM_META_APP_VERSION": "1.1.0.12", "BCM_META_PACKAGE_VERSIONS": "bbid=2026.10.31.12,bbm=unknown", "BCM_META_INVENTORY_AT": "1793390000", "BCM_PUBLISH_TOKEN": "must-never-be-forwarded"} {
		t.Setenv(key, value)
	}
	server := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("X-Device-PIN") != "0123ABCD" || r.Header.Get("X-App-ID") != "bcman.blackcurrant.cloud" || r.Header.Get("X-App-Name") != "BC Manager" || r.Header.Get("X-App-Version") != "1.1.0.12" || r.Header.Get("X-Service-ID") != "bcm" || r.Header.Get("X-Package-Versions") != "bbid=2026.10.31.12,bbm=unknown" {
			t.Error("telemetry headers incomplete")
		}
		if r.Header.Get("Authorization") != "" {
			t.Error("publisher credential forwarded by handset client")
		}
		_, _ = w.Write([]byte("catalog"))
	}))
	defer server.Close()
	if err := download(server.Client(), server.URL, server.URL, 100, &bytes.Buffer{}); err != nil {
		t.Fatal(err)
	}
}
func TestTelemetryCannotInjectHeaders(t *testing.T) {
	t.Setenv("BCM_META_APP_NAME", "BC Manager\r\nAuthorization: secret")
	r, _ := http.NewRequest("GET", origin, nil)
	if err := addTelemetry(r); err == nil {
		t.Fatal("header injection accepted")
	}
}
