package main

import (
	"crypto/rand"
	_ "embed"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

var pinPattern = regexp.MustCompile(`^[0-9A-F]{8}$`)
var analyticsLog = log.New(os.Stdout, "", 0)

//go:embed openapi.json
var openAPI []byte

type clientMetadata struct {
	DevicePIN       string            `json:"device_pin,omitempty"`
	DeviceModel     string            `json:"device_model,omitempty"`
	AppID           string            `json:"app_id"`
	AppName         string            `json:"app_name"`
	AppVersion      string            `json:"app_version"`
	Component       string            `json:"component,omitempty"`
	PackageVersions map[string]string `json:"package_versions,omitempty"`
	InventoryAt     int64             `json:"inventory_at,omitempty"`
}
type requestRecord struct {
	Time           string         `json:"time"`
	RequestID      string         `json:"request_id"`
	Service        string         `json:"service"`
	ServiceVersion string         `json:"service_version"`
	Method         string         `json:"method"`
	Path           string         `json:"path"`
	Status         int            `json:"status"`
	Bytes          int64          `json:"bytes"`
	DurationMS     int64          `json:"duration_ms"`
	Client         clientMetadata `json:"client"`
}

func telemetryHeader(r *http.Request, name string, limit int) (string, error) {
	values := r.Header.Values(name)
	if len(values) == 0 {
		return "", nil
	}
	if len(values) != 1 || len(values[0]) > limit || strings.IndexFunc(values[0], func(c rune) bool { return c < 32 || c > 126 }) >= 0 {
		return "", errors.New("invalid telemetry header")
	}
	return values[0], nil
}
func metadata(r *http.Request) (clientMetadata, error) {
	var value clientMetadata
	fields := map[string]*string{"X-Device-PIN": &value.DevicePIN, "X-Device-Model": &value.DeviceModel, "X-App-ID": &value.AppID, "X-App-Name": &value.AppName, "X-App-Version": &value.AppVersion, "X-Service-ID": &value.Component}
	for header, target := range fields {
		text, err := telemetryHeader(r, header, 128)
		if err != nil {
			return value, err
		}
		*target = text
	}
	value.DevicePIN = strings.ToUpper(value.DevicePIN)
	if !namePattern.MatchString(value.AppID) || value.AppName == "" || !namePattern.MatchString(value.AppVersion) || (value.DevicePIN != "" && !pinPattern.MatchString(value.DevicePIN)) || (value.Component != "" && !namePattern.MatchString(value.Component)) {
		return value, errors.New("invalid client identification")
	}
	packages, err := telemetryHeader(r, "X-Package-Versions", 6144)
	if err != nil {
		return value, err
	}
	if packages != "" {
		entries := strings.Split(packages, ",")
		if len(entries) > 32 {
			return value, errors.New("too many package versions")
		}
		value.PackageVersions = map[string]string{}
		for _, entry := range entries {
			name, version, ok := strings.Cut(entry, "=")
			if !ok || !namePattern.MatchString(name) || (version != "unknown" && version != "absent" && !versionPattern.MatchString(version)) || value.PackageVersions[name] != "" {
				return value, errors.New("invalid package inventory")
			}
			value.PackageVersions[name] = version
		}
		observed, err := telemetryHeader(r, "X-Package-Inventory-At", 20)
		if err != nil {
			return value, err
		}
		value.InventoryAt, err = strconv.ParseInt(observed, 10, 64)
		if err != nil || value.InventoryAt < 1 || value.InventoryAt > 4102444800 {
			return value, errors.New("invalid inventory observation time")
		}
	}
	return value, nil
}

type measuredResponse struct {
	http.ResponseWriter
	status int
	bytes  int64
}

func (w *measuredResponse) WriteHeader(status int) {
	if w.status != 0 {
		return
	}
	w.status = status
	w.ResponseWriter.WriteHeader(status)
}
func (w *measuredResponse) Write(data []byte) (int, error) {
	if w.status == 0 {
		w.WriteHeader(200)
	}
	n, err := w.ResponseWriter.Write(data)
	w.bytes += int64(n)
	return n, err
}
func (s *server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	started := time.Now()
	var random [16]byte
	_, _ = rand.Read(random[:])
	requestID := hex.EncodeToString(random[:])
	w.Header().Set("X-Request-ID", requestID)
	w.Header().Set("X-Service-ID", "bcm")
	w.Header().Set("X-Service-Version", s.serviceVersion)
	measured := &measuredResponse{ResponseWriter: w}
	defer func() {
		if r.URL.Path == "/api/v1/releases" || strings.HasPrefix(r.URL.Path, "/api/v1/analytics/") || r.URL.Path == "/healthz" {
			return
		}
		client, err := metadata(r)
		if err != nil {
			return
		}
		status := measured.status
		if status == 0 {
			status = 200
		}
		record := requestRecord{Time: started.UTC().Format(time.RFC3339Nano), RequestID: requestID, Service: "bcm", ServiceVersion: s.serviceVersion, Method: r.Method, Path: r.URL.Path, Status: status, Bytes: measured.bytes, DurationMS: time.Since(started).Milliseconds(), Client: client}
		s.recordTelemetry(record)
	}()
	s.serveRequest(measured, r)
}
func (s *server) recordTelemetry(record requestRecord) {
	line, err := json.Marshal(record)
	if err != nil || len(line) > 16384 {
		return
	}
	line = append(line, '\n')
	day := time.Now().UTC().Format("2006-01-02")
	s.telemetryMu.Lock()
	defer s.telemetryMu.Unlock()
	file, err := os.OpenFile(filepath.Join(s.data, "telemetry", day+".jsonl"), os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0600)
	if err != nil {
		log.Print("cannot open analytics log")
		return
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		return
	}
	if info.Size()+int64(len(line)) > s.telemetryLimit {
		if s.telemetryFullDay != day {
			s.telemetryFullDay = day
			log.Print("analytics daily storage limit reached")
		}
		return
	}
	if _, err = file.Write(line); err != nil {
		log.Print("cannot append analytics log")
		return
	}
	analyticsLog.Print(strings.TrimSuffix(string(line), "\n"))
}
func (s *server) serveAnalytics(w http.ResponseWriter, r *http.Request) {
	if !s.requirePublisher(w, r) {
		return
	}
	day := r.URL.Query().Get("date")
	if day == "" {
		day = time.Now().UTC().Format("2006-01-02")
	}
	if _, err := time.Parse("2006-01-02", day); err != nil {
		reject(w, 400, "date must use YYYY-MM-DD")
		return
	}
	file, err := os.Open(filepath.Join(s.data, "telemetry", day+".jsonl"))
	if os.IsNotExist(err) {
		reject(w, 404, "no analytics for this date")
		return
	}
	if err != nil {
		reject(w, 500, "cannot read analytics")
		return
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		reject(w, 500, "cannot inspect analytics")
		return
	}
	w.Header().Set("Content-Type", "application/x-ndjson")
	w.Header().Set("Cache-Control", "no-store")
	http.ServeContent(w, r, day+".jsonl", info.ModTime(), io.NewSectionReader(file, 0, info.Size()))
}
