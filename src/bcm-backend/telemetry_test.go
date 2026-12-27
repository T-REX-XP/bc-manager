package main

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"image"
	"image/png"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

func identifiedRequest(method, path string) *http.Request {
	r := httptest.NewRequest(method, path, nil)
	r.Header.Set("X-Device-PIN", "0123ABCD") // Synthetic test identifier.
	r.Header.Set("X-App-ID", "cloud.futurein.bcm.manager")
	r.Header.Set("X-App-Name", "BC Manager")
	r.Header.Set("X-App-Version", "1.1.0.8")
	r.Header.Set("X-Service-ID", "bcm")
	r.Header.Set("X-Device-Model", "BlackBerry Q10")
	r.Header.Set("X-Package-Versions", "bbid=2026.10.31.12,bbm=unknown,maps=absent")
	r.Header.Set("X-Package-Inventory-At", "1793390000")
	return r
}
func TestTelemetryPersistsAndRequiresAuthenticationToExport(t *testing.T) {
	f := setup(t)
	request := identifiedRequest("POST", "/api/v1/telemetry")
	request.Header.Set("Authorization", "Bearer must-not-be-recorded")
	out := httptest.NewRecorder()
	f.app.ServeHTTP(out, request)
	if out.Code != 204 || out.Header().Get("X-Service-ID") != "bcm" || out.Header().Get("X-Service-Version") == "" || out.Header().Get("X-Request-ID") == "" {
		t.Fatal(out.Code, out.Body.String())
	}
	path := filepath.Join(f.app.data, "telemetry", time.Now().UTC().Format("2006-01-02")+".jsonl")
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Contains(data, []byte("must-not-be-recorded")) {
		t.Fatal("authorization was logged")
	}
	var record requestRecord
	if err := json.Unmarshal(bytes.TrimSpace(data), &record); err != nil {
		t.Fatal(err)
	}
	if record.Client.DevicePIN != "0123ABCD" || record.Client.AppName != "BC Manager" || record.Client.PackageVersions["bbid"] != "2026.10.31.12" || record.Client.PackageVersions["bbm"] != "unknown" || record.Client.InventoryAt != 1793390000 || record.Service != "bcm" || record.Status != 204 {
		t.Fatalf("wrong analytics: %+v", record)
	}
	info, _ := os.Stat(path)
	if runtime.GOOS != "windows" && info.Mode().Perm()&0077 != 0 {
		t.Fatal("analytics permissions are public")
	}
	export := httptest.NewRequest("GET", "/api/v1/analytics/requests", nil)
	out = httptest.NewRecorder()
	f.app.ServeHTTP(out, export)
	if out.Code != 401 {
		t.Fatal("anonymous analytics exposed", out.Code)
	}
	export.Header.Set("Authorization", "Bearer "+testPublisherToken)
	out = httptest.NewRecorder()
	f.app.ServeHTTP(out, export)
	if out.Code != 200 || !bytes.Equal(out.Body.Bytes(), data) {
		t.Fatal("authenticated analytics export failed", out.Code)
	}
	restarted, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	out = httptest.NewRecorder()
	restarted.ServeHTTP(out, export)
	if out.Code != 200 || !bytes.Equal(out.Body.Bytes(), data) {
		t.Fatal("analytics lost on restart")
	}
}
func TestTelemetryValidationAndStorageBound(t *testing.T) {
	f := setup(t)
	for _, value := range []string{"invalid", "0123ABCD\r\nInjected: yes"} {
		r := identifiedRequest("POST", "/api/v1/telemetry")
		r.Header.Set("X-Device-PIN", value)
		out := httptest.NewRecorder()
		f.app.ServeHTTP(out, r)
		if out.Code != 400 {
			t.Fatal("invalid device metadata accepted", out.Code)
		}
	}
	r := identifiedRequest("POST", "/api/v1/telemetry")
	r.Header.Del("X-Device-PIN")
	out := httptest.NewRecorder()
	f.app.ServeHTTP(out, r)
	if out.Code != 204 {
		t.Fatal("missing OS identification permission blocked the app")
	}
	r = identifiedRequest("POST", "/api/v1/telemetry")
	r.Header.Set("X-Package-Versions", "bbid=1.0.0,bbid=2.0.0")
	out = httptest.NewRecorder()
	f.app.ServeHTTP(out, r)
	if out.Code != 400 {
		t.Fatal("ambiguous inventory accepted")
	}
	f.app.telemetryLimit = 1024
	for i := 0; i < 20; i++ {
		out = httptest.NewRecorder()
		f.app.ServeHTTP(out, identifiedRequest("POST", "/api/v1/telemetry"))
		if out.Code != 204 {
			t.Fatal("logging limit broke requests")
		}
	}
	file := filepath.Join(f.app.data, "telemetry", time.Now().UTC().Format("2006-01-02")+".jsonl")
	info, err := os.Stat(file)
	if err != nil || info.Size() > 1024 {
		t.Fatal("analytics storage limit exceeded")
	}
	r = httptest.NewRequest("GET", "/api/v1/analytics/requests?date=../../catalog", nil)
	r.Header.Set("Authorization", "Bearer "+testPublisherToken)
	out = httptest.NewRecorder()
	f.app.ServeHTTP(out, r)
	if out.Code != 400 {
		t.Fatal("invalid analytics path accepted")
	}
}
func TestPackageIconsRequiredAndBounded(t *testing.T) {
	for _, kind := range []string{"missing", "not-png", "dimensions", "size"} {
		t.Run(kind, func(t *testing.T) {
			f := setup(t)
			switch kind {
			case "missing":
				f.c.Packages[0].IconPNG = ""
			case "not-png":
				f.c.Packages[0].IconPNG = base64.StdEncoding.EncodeToString([]byte("not an icon"))
			case "dimensions":
				var output bytes.Buffer
				_ = png.Encode(&output, image.NewRGBA(image.Rect(0, 0, 257, 2)))
				f.c.Packages[0].IconPNG = base64.StdEncoding.EncodeToString(output.Bytes())
			case "size":
				f.c.Packages[0].IconPNG = strings.Repeat("A", 43696)
			}
			if out := f.publish(t, f.signed(t)); out.Code != 403 {
				t.Fatal("invalid icon accepted", out.Code, out.Body.String())
			}
		})
	}
}
