// BCM serves signed public patch packages. The private release key stays offline.
package main

import (
	"bytes"
	"crypto"
	"crypto/rsa"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/x509"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"flag"
	"fmt"
	"image/png"
	"io"
	"log"
	"mime"
	"mime/multipart"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
	"unicode/utf8"
)

const maxCatalog = 1 << 20
const maxRelease = 512 << 20

var namePattern = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$`)
var digestPattern = regexp.MustCompile(`^[0-9a-f]{64}$`)
var versionPattern = regexp.MustCompile(`^v?[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}(\.[0-9]{1,9})?$`)
var buildVersionPattern = regexp.MustCompile(`^v?[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}$`)
var tokenPattern = regexp.MustCompile(`^[A-Za-z0-9_-]{32,128}$`)
var requiredSourcePattern = regexp.MustCompile(`^/(?:base/(?:bin|usr/(?:bin|lib|sbin|hmi))|usr/lib|apps/sys\.[A-Za-z0-9_.+-]+/native)(?:/[A-Za-z0-9_.+-]+)+$`)
var withdrawnVoLTEArchive = regexp.MustCompile(`(?i)^volte-[0-9a-f]{16}\.zip$`)

type envelope struct {
	Schema    int    `json:"schema"`
	Payload   string `json:"payload"`
	Signature string `json:"signature"`
}
type dependencyVersions map[string]string

func (d *dependencyVersions) UnmarshalJSON(data []byte) error {
	var values map[string]string
	if err := json.Unmarshal(data, &values); err != nil {
		return err
	}
	if values == nil {
		return errors.New("dependency versions must be an object")
	}
	*d = values
	return nil
}

type requiredSources map[string]string

func (s *requiredSources) UnmarshalJSON(data []byte) error {
	var values map[string]string
	if err := json.Unmarshal(data, &values); err != nil {
		return err
	}
	if len(values) == 0 || len(values) > 32 {
		return errors.New("required_sources must contain 1 to 32 entries")
	}
	for path, digest := range values {
		lower := strings.ToLower(path)
		if len(path) > 512 || !requiredSourcePattern.MatchString(path) ||
			strings.Contains(path+"/", "/./") || strings.Contains(path+"/", "/../") ||
			strings.HasSuffix(lower, ".key") || strings.HasSuffix(lower, ".p12") || strings.HasSuffix(lower, ".pfx") ||
			!digestPattern.MatchString(digest) {
			return errors.New("invalid required OEM source path or digest")
		}
	}
	*s = values
	return nil
}

type Package struct {
	Name             string             `json:"name"`
	ID               string             `json:"id"`
	Title            string             `json:"title"`
	Author           string             `json:"author,omitempty"`
	Version          string             `json:"version"`
	URL              string             `json:"url"`
	SHA256           string             `json:"sha256"`
	Size             int64              `json:"size"`
	Verify           string             `json:"verify"`
	Requires         []string           `json:"requires,omitempty"`
	RequiresVersions dependencyVersions `json:"requires_versions,omitempty"`
	RequiredAddons   []string           `json:"required_addons,omitempty"`
	RequiredSources  requiredSources    `json:"required_sources,omitempty"`
	IconPNG          string             `json:"icon_png,omitempty"`
}
type catalog struct {
	Schema   int       `json:"schema"`
	Version  string    `json:"version"`
	Sequence int       `json:"sequence"`
	Issued   int64     `json:"issued"`
	Expires  int64     `json:"expires"`
	Notes    string    `json:"notes"`
	Packages []Package `json:"packages"`
}
type release struct {
	Catalog     catalog
	Raw         []byte
	PayloadHash string
}
type server struct {
	data, origin     string
	key              *rsa.PublicKey
	current          atomic.Pointer[release]
	publish          sync.Mutex
	publisherHash    [32]byte
	serviceVersion   string
	telemetryMu      sync.Mutex
	telemetryLimit   int64
	telemetryFullDay string
}

// All four components compare numerically. Legacy three-part versions have build 0.
func compareVersions(left, right string) int {
	a := strings.Split(strings.TrimPrefix(left, "v"), ".")
	b := strings.Split(strings.TrimPrefix(right, "v"), ".")
	for i := 0; i < 4; i++ {
		var x, y uint64
		if i < len(a) {
			x, _ = strconv.ParseUint(a[i], 10, 32)
		}
		if i < len(b) {
			y, _ = strconv.ParseUint(b[i], 10, 32)
		}
		if x < y {
			return -1
		}
		if x > y {
			return 1
		}
	}
	return 0
}
func validAuthor(value string) bool {
	if value == "" || len(value) > 192 || !utf8.ValidString(value) || strings.TrimSpace(value) != value {
		return false
	}
	return !strings.ContainsFunc(value, func(c rune) bool {
		return c < 32 || (c >= 127 && c <= 159) || c == '\u2028' || c == '\u2029'
	})
}
func validIcon(encoded string) bool {
	if len(encoded) > 43692 {
		return false
	}
	data, err := base64.StdEncoding.Strict().DecodeString(encoded)
	if err != nil || len(data) == 0 || len(data) > 32768 {
		return false
	}
	config, err := png.DecodeConfig(bytes.NewReader(data))
	if err != nil || config.Width < 1 || config.Height < 1 || config.Width > 256 || config.Height > 256 {
		return false
	}
	_, err = png.Decode(bytes.NewReader(data))
	return err == nil
}

func uniqueJSON(data []byte) error {
	decoder := json.NewDecoder(bytes.NewReader(data))
	var value func(int) error
	value = func(depth int) error {
		if depth > 12 {
			return errors.New("JSON nesting limit")
		}
		token, err := decoder.Token()
		if err != nil {
			return err
		}
		delimiter, compound := token.(json.Delim)
		if !compound {
			return nil
		}
		if delimiter != '{' && delimiter != '[' {
			return errors.New("invalid JSON delimiter")
		}
		seen := map[string]bool{}
		for decoder.More() {
			if delimiter == '{' {
				token, err := decoder.Token()
				if err != nil {
					return err
				}
				key, ok := token.(string)
				if !ok || seen[key] {
					return errors.New("duplicate JSON field")
				}
				// Go's struct decoder also recognizes case-insensitive aliases.
				// The handset interprets this signed constraint by its exact key.
				if key != "required_sources" && strings.EqualFold(key, "required_sources") {
					return errors.New("invalid required_sources field spelling")
				}
				seen[key] = true
			}
			if err := value(depth + 1); err != nil {
				return err
			}
		}
		_, err = decoder.Token()
		return err
	}
	if err := value(0); err != nil {
		return err
	}
	if _, err := decoder.Token(); err != io.EOF {
		return errors.New("trailing JSON data")
	}
	return nil
}
func decode(data []byte, target any) error {
	if err := uniqueJSON(data); err != nil {
		return err
	}
	decoder := json.NewDecoder(bytes.NewReader(data))
	decoder.DisallowUnknownFields()
	return decoder.Decode(target)
}
func (s *server) verify(raw []byte, checkTime bool) (*release, error) {
	if len(raw) > maxCatalog {
		return nil, errors.New("catalog too large")
	}
	var outer envelope
	if err := decode(raw, &outer); err != nil || outer.Schema != 1 {
		return nil, errors.New("invalid catalog envelope")
	}
	payload, err := base64.StdEncoding.Strict().DecodeString(outer.Payload)
	if err != nil || len(payload) > maxCatalog/2 {
		return nil, errors.New("invalid catalog payload")
	}
	signature, err := base64.StdEncoding.Strict().DecodeString(outer.Signature)
	sum := sha256.Sum256(payload)
	if err != nil || rsa.VerifyPKCS1v15(s.key, crypto.SHA256, sum[:], signature) != nil {
		return nil, errors.New("release signature rejected")
	}
	var c catalog
	if err := decode(payload, &c); err != nil {
		return nil, err
	}
	now := time.Now().Unix()
	if (c.Schema != 1 && c.Schema != 2) || c.Sequence < 1 || c.Sequence > 2147483647 || !namePattern.MatchString(c.Version) ||
		c.Expires <= c.Issued || c.Expires-c.Issued > 366*86400 || (checkTime && (c.Issued > now+300 || c.Expires <= now)) ||
		len(c.Notes) > 32768 || len(c.Packages) == 0 || len(c.Packages) > 32 {
		return nil, errors.New("invalid catalog metadata or expiry")
	}
	names, identities := map[string]bool{}, map[string]bool{}
	versions := map[string]string{}
	constrained := false
	var total int64
	for _, p := range c.Packages {
		u, err := url.Parse(p.URL)
		validOrigin := err == nil && (u.Scheme+"://"+u.Host == s.origin ||
			(!checkTime && s.origin == "https://bcm.blackcurrant.cloud" && u.Scheme+"://"+u.Host == "https://bcm.futurein.cloud"))
		expectedPath := "/packages/" + p.Name + "-" + p.SHA256[:min(16, len(p.SHA256))] + ".zip"
		if !namePattern.MatchString(p.Name) || !namePattern.MatchString(p.ID) || !versionPattern.MatchString(p.Version) ||
			p.Title == "" || len(p.Title) > 96 || names[p.Name] || identities[p.ID] || !digestPattern.MatchString(p.SHA256) ||
			p.Size <= 0 || p.Size > 128<<20 || p.Verify == "" || len(p.Verify) > 65536 || !validOrigin ||
			u.Path != expectedPath || u.User != nil || u.RawQuery != "" || u.Fragment != "" {
			return nil, errors.New("invalid package metadata or download origin")
		}
		if (checkTime || p.IconPNG != "") && !validIcon(p.IconPNG) {
			return nil, errors.New("each package requires a valid bounded PNG icon")
		}
		if (checkTime || p.Author != "") && !validAuthor(p.Author) {
			return nil, errors.New("each package requires a valid single-line author, at most 192 UTF-8 bytes")
		}
		if len(p.Requires) > 32 || len(p.RequiredAddons) > 32 {
			return nil, errors.New("too many package dependencies")
		}
		constrained = constrained || p.RequiredSources != nil
		dependencies := map[string]bool{}
		for _, dependency := range p.Requires {
			if !names[dependency] || dependencies[dependency] {
				return nil, errors.New("dependency must precede its dependent")
			}
			dependencies[dependency] = true
		}
		if p.RequiresVersions != nil && len(p.RequiresVersions) != len(p.Requires) {
			return nil, errors.New("dependency versions must match required packages")
		}
		for dependency, minimum := range p.RequiresVersions {
			if !dependencies[dependency] || !versionPattern.MatchString(minimum) || compareVersions(versions[dependency], minimum) < 0 {
				return nil, errors.New("required package does not meet its minimum version")
			}
		}
		addons := map[string]bool{}
		for _, addon := range p.RequiredAddons {
			if !namePattern.MatchString(addon) || addons[addon] {
				return nil, errors.New("invalid required addon")
			}
			addons[addon] = true
		}
		total += p.Size
		names[p.Name] = true
		versions[p.Name] = p.Version
		identities[p.ID] = true
	}
	if constrained != (c.Schema == 2) {
		return nil, errors.New("required_sources is required in schema 2 and forbidden in schema 1")
	}
	if total > maxRelease {
		return nil, errors.New("release exceeds size limit")
	}
	return &release{Catalog: c, Raw: raw, PayloadHash: hex.EncodeToString(sum[:])}, nil
}
func loadKey(path string) (*rsa.PublicKey, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	block, rest := pem.Decode(data)
	if block == nil || block.Type != "PUBLIC KEY" || len(bytes.TrimSpace(rest)) != 0 {
		return nil, errors.New("expected public release key")
	}
	parsed, err := x509.ParsePKIXPublicKey(block.Bytes)
	if err != nil {
		return nil, err
	}
	key, ok := parsed.(*rsa.PublicKey)
	if !ok || key.N.BitLen() < 2048 {
		return nil, errors.New("RSA-2048 or stronger public key required")
	}
	return key, nil
}
func newServer(data, origin, keyPath, publisherToken string) (*server, error) {
	if !tokenPattern.MatchString(publisherToken) {
		return nil, errors.New("BCM_PUBLISH_TOKEN must contain 32–128 URL-safe characters")
	}
	key, err := loadKey(keyPath)
	if err != nil {
		return nil, err
	}
	u, err := url.Parse(origin)
	if err != nil || u.Scheme != "https" || u.Host == "" || u.Path != "" || u.User != nil || u.RawQuery != "" || u.Fragment != "" {
		return nil, errors.New("origin must be a bare HTTPS origin")
	}
	s := &server{data: data, origin: origin, key: key, publisherHash: sha256.Sum256([]byte(publisherToken))}
	s.serviceVersion = os.Getenv("BCM_SERVICE_VERSION")
	if s.serviceVersion == "" {
		s.serviceVersion = "1.1.0"
	}
	if !namePattern.MatchString(s.serviceVersion) {
		return nil, errors.New("invalid BCM_SERVICE_VERSION")
	}
	s.telemetryLimit = 64 << 20
	if configured := os.Getenv("BCM_TELEMETRY_MAX_DAILY_BYTES"); configured != "" {
		limit, err := strconv.ParseInt(configured, 10, 64)
		if err != nil || limit < 1024 || limit > 1<<30 {
			return nil, errors.New("invalid BCM_TELEMETRY_MAX_DAILY_BYTES")
		}
		s.telemetryLimit = limit
	}
	if err := os.MkdirAll(filepath.Join(data, "telemetry"), 0700); err != nil {
		return nil, err
	}
	for _, dir := range []string{"blobs", "releases"} {
		if err := os.MkdirAll(filepath.Join(data, dir), 0750); err != nil {
			return nil, err
		}
	}
	raw, err := os.ReadFile(filepath.Join(data, "catalog.json"))
	if err == nil {
		current, err := s.verify(raw, false)
		if err != nil {
			return nil, fmt.Errorf("persisted catalog: %w", err)
		}
		if err := s.filesIntact(current); err != nil {
			return nil, err
		}
		s.current.Store(current)
	} else if !os.IsNotExist(err) {
		return nil, err
	}
	return s, nil
}
func (s *server) filesIntact(current *release) error {
	for _, p := range current.Catalog.Packages {
		f, err := os.Open(filepath.Join(s.data, "blobs", fileName(p)))
		if err != nil {
			return err
		}
		h := sha256.New()
		size, err := io.Copy(h, f)
		f.Close()
		if err != nil || size != p.Size || hex.EncodeToString(h.Sum(nil)) != p.SHA256 {
			return errors.New("persisted package checksum mismatch")
		}
	}
	return nil
}
func fileName(p Package) string { return p.Name + "-" + p.SHA256[:16] + ".zip" }
func jsonResponse(w http.ResponseWriter, status int, body any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(body)
}
func reject(w http.ResponseWriter, status int, message string) {
	jsonResponse(w, status, map[string]string{"error": message})
}
func (s *server) requirePublisher(w http.ResponseWriter, r *http.Request) bool {
	authorization := r.Header.Values("Authorization")
	if len(authorization) == 1 && strings.HasPrefix(authorization[0], "Bearer ") {
		token := strings.TrimPrefix(authorization[0], "Bearer ")
		digest := sha256.Sum256([]byte(token))
		if tokenPattern.MatchString(token) && subtle.ConstantTimeCompare(digest[:], s.publisherHash[:]) == 1 {
			return true
		}
	}
	w.Header().Set("WWW-Authenticate", `Bearer realm="bcm-publisher"`)
	reject(w, 401, "publisher authentication required")
	return false
}
func (s *server) serveRequest(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Header().Set("Cache-Control", "no-store")
	if r.URL.Path == "/api/v1/releases" && r.Method == http.MethodPost {
		if !s.requirePublisher(w, r) {
			return
		}
		s.upload(w, r)
		return
	}
	if r.URL.Path == "/api/v1/telemetry" && r.Method == http.MethodPost {
		if r.ContentLength != 0 {
			reject(w, 400, "telemetry uses headers and an empty body")
			return
		}
		if _, err := metadata(r); err != nil {
			reject(w, 400, "invalid client telemetry")
			return
		}
		w.WriteHeader(http.StatusNoContent)
		return
	}
	if r.URL.Path == "/api/v1/analytics/requests" && (r.Method == http.MethodGet || r.Method == http.MethodHead) {
		s.serveAnalytics(w, r)
		return
	}
	if r.Method != http.MethodGet && r.Method != http.MethodHead {
		w.Header().Set("Allow", "GET, HEAD")
		reject(w, 405, "method not allowed")
		return
	}
	if r.URL.Path == "/healthz" {
		jsonResponse(w, 200, map[string]string{"service": "BC Manager", "status": "ok"})
		return
	}
	if r.URL.Path == "/api/v1/openapi.json" {
		w.Header().Set("Content-Type", "application/json")
		w.Write(openAPI)
		return
	}
	active := s.current.Load()
	if active == nil {
		reject(w, 503, "no signed release published yet")
		return
	}
	switch r.URL.Path {
	case "/api/v1/catalog", "/catalog.json":
		w.Header().Set("Content-Type", "application/json")
		w.Header().Set("ETag", `"`+active.PayloadHash+`"`)
		w.Write(active.Raw)
	case "/api/v1/packages":
		jsonResponse(w, 200, map[string]any{"release": active.Catalog.Version, "sequence": active.Catalog.Sequence, "packages": active.Catalog.Packages})
	case "/":
		jsonResponse(w, 200, map[string]any{"name": "BC Manager", "catalog": "/api/v1/catalog", "packages": "/api/v1/packages", "version": active.Catalog.Version})
	default:
		if !strings.HasPrefix(r.URL.Path, "/packages/") || strings.Contains(r.URL.Path[len("/packages/"):], "/") {
			http.NotFound(w, r)
			return
		}
		name := strings.TrimPrefix(r.URL.Path, "/packages/")
		if withdrawnVoLTEArchive.MatchString(name) {
			reject(w, http.StatusGone, "VoLTE package withdrawn")
			return
		}
		if !regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]{0,127}-[0-9a-f]{16}\.zip$`).MatchString(name) {
			http.NotFound(w, r)
			return
		}
		f, err := os.Open(filepath.Join(s.data, "blobs", name))
		if err != nil {
			http.NotFound(w, r)
			return
		}
		defer f.Close()
		info, err := f.Stat()
		if err != nil || !info.Mode().IsRegular() {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "application/zip")
		w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
		http.ServeContent(w, r, name, info.ModTime(), f)
	}
}
func readPart(part *multipart.Part, limit int64) ([]byte, error) {
	data, err := io.ReadAll(io.LimitReader(part, limit+1))
	if err != nil || int64(len(data)) > limit {
		return nil, errors.New("multipart field too large")
	}
	return data, nil
}
func (s *server) upload(w http.ResponseWriter, r *http.Request) {
	if !s.publish.TryLock() {
		reject(w, 429, "another publication is in progress")
		return
	}
	defer s.publish.Unlock()
	r.Body = http.MaxBytesReader(w, r.Body, maxRelease+2*maxCatalog)
	media, params, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if err != nil || media != "multipart/form-data" {
		reject(w, 400, "use multipart/form-data with catalog first")
		return
	}
	reader := multipart.NewReader(r.Body, params["boundary"])
	first, err := reader.NextPart()
	if err != nil || first.FormName() != "catalog" {
		reject(w, 400, "catalog must be the first multipart field")
		return
	}
	raw, err := readPart(first, maxCatalog)
	if err != nil {
		reject(w, 413, err.Error())
		return
	}
	incoming, err := s.verify(raw, true)
	if err != nil {
		reject(w, 403, err.Error())
		return
	}
	for _, p := range incoming.Catalog.Packages {
		if strings.EqualFold(p.Name, "volte") || strings.EqualFold(p.ID, "volte") {
			reject(w, http.StatusGone, "VoLTE package withdrawn")
			return
		}
	}
	active := s.current.Load()
	if active != nil && incoming.Catalog.Sequence <= active.Catalog.Sequence {
		if incoming.PayloadHash == active.PayloadHash {
			jsonResponse(w, 200, map[string]any{"status": "already published", "sequence": active.Catalog.Sequence})
			return
		}
		reject(w, 409, "older or conflicting release sequence")
		return
	}
	// Package versions are immutable across the complete retained release history.
	retainedLegacy := map[string]bool{}
	entries, err := os.ReadDir(filepath.Join(s.data, "releases"))
	if err != nil {
		reject(w, 500, "cannot read release history")
		return
	}
	for _, entry := range entries {
		priorRaw, err := os.ReadFile(filepath.Join(s.data, "releases", entry.Name(), "catalog.json"))
		if err != nil {
			reject(w, 500, "cannot read release history")
			return
		}
		prior, err := s.verify(priorRaw, false)
		if err != nil {
			reject(w, 500, "invalid release history")
			return
		}
		for _, old := range prior.Catalog.Packages {
			for _, next := range incoming.Catalog.Packages {
				if old.Name != next.Name {
					continue
				}
				if old.ID != next.ID {
					reject(w, 409, "package native identity must remain stable")
					return
				}
				comparison := compareVersions(next.Version, old.Version)
				if comparison < 0 || (comparison == 0 && next.Version != old.Version) {
					reject(w, 409, "package version must not decrease or relabel a published version")
					return
				}
				if comparison == 0 && old.SHA256 != next.SHA256 {
					reject(w, 409, "package version already identifies different bytes")
					return
				}
				if next.Version == old.Version && next.SHA256 == old.SHA256 {
					retainedLegacy[next.Name] = true
				}
			}
		}
	}
	for _, next := range incoming.Catalog.Packages {
		if !buildVersionPattern.MatchString(next.Version) && !retainedLegacy[next.Name] {
			reject(w, 400, "new package versions require MAJOR.MINOR.PATCH.BUILD")
			return
		}
	}
	scratch, err := os.MkdirTemp(s.data, ".publish-")
	if err != nil {
		reject(w, 500, "cannot stage release")
		return
	}
	defer os.RemoveAll(scratch)
	for _, p := range incoming.Catalog.Packages {
		part, err := reader.NextPart()
		if err != nil || part.FormName() != p.Name {
			reject(w, 400, "package fields must follow signed install order")
			return
		}
		target, err := os.OpenFile(filepath.Join(scratch, fileName(p)), os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0640)
		if err != nil {
			reject(w, 500, "cannot stage package")
			return
		}
		hash := sha256.New()
		size, copyErr := io.Copy(io.MultiWriter(target, hash), io.LimitReader(part, p.Size+1))
		syncErr := target.Sync()
		closeErr := target.Close()
		if copyErr != nil || syncErr != nil || closeErr != nil || size != p.Size || hex.EncodeToString(hash.Sum(nil)) != p.SHA256 {
			reject(w, 400, "package checksum or length mismatch")
			return
		}
	}
	if _, err := reader.NextPart(); err != io.EOF {
		reject(w, 400, "unexpected multipart fields")
		return
	}
	for _, p := range incoming.Catalog.Packages {
		destination := filepath.Join(s.data, "blobs", fileName(p))
		if existing, err := os.ReadFile(destination); err == nil {
			sum := sha256.Sum256(existing)
			if hex.EncodeToString(sum[:]) != p.SHA256 {
				reject(w, 409, "immutable package path conflict")
				return
			}
		} else if !os.IsNotExist(err) {
			reject(w, 500, "cannot inspect package destination")
			return
		} else if os.Rename(filepath.Join(scratch, fileName(p)), destination) != nil {
			reject(w, 500, "cannot commit package")
			return
		}
	}
	releaseDir := filepath.Join(s.data, "releases", fmt.Sprint(incoming.Catalog.Sequence))
	if err := os.Mkdir(releaseDir, 0750); err != nil {
		reject(w, 409, "release sequence already exists")
		return
	}
	if err := os.WriteFile(filepath.Join(releaseDir, "catalog.json"), raw, 0640); err != nil {
		reject(w, 500, "cannot preserve release catalog")
		return
	}
	temporary := filepath.Join(scratch, "catalog.json")
	if err := os.WriteFile(temporary, raw, 0640); err != nil {
		reject(w, 500, "cannot stage current catalog")
		return
	}
	if err := os.Rename(temporary, filepath.Join(s.data, "catalog.json")); err != nil {
		reject(w, 500, "cannot commit current catalog")
		return
	}
	s.current.Store(incoming)
	jsonResponse(w, 201, map[string]any{"status": "published", "sequence": incoming.Catalog.Sequence, "packages": len(incoming.Catalog.Packages)})
}
func main() {
	listen := flag.String("listen", ":8080", "listen address")
	data := flag.String("data", "/data", "persistent public release storage")
	origin := flag.String("origin", "https://bcm.blackcurrant.cloud", "public HTTPS origin")
	publicKey := flag.String("public-key", "/run/config/release-key.pem", "RSA public verification key")
	health := flag.Bool("healthcheck", false, "probe local HTTP server")
	flag.Parse()
	if *health {
		client := http.Client{Timeout: 3 * time.Second}
		response, err := client.Get("http://127.0.0.1:8080/healthz")
		if err != nil || response.StatusCode != 200 {
			os.Exit(1)
		}
		response.Body.Close()
		return
	}
	token := os.Getenv("BCM_PUBLISH_TOKEN")
	if path := os.Getenv("BCM_PUBLISH_TOKEN_FILE"); path != "" {
		if token != "" {
			log.Fatal("set only one of BCM_PUBLISH_TOKEN or BCM_PUBLISH_TOKEN_FILE")
		}
		value, err := os.ReadFile(path)
		if err != nil {
			log.Fatal("cannot read publisher token file")
		}
		token = strings.TrimSpace(string(value))
	}
	app, err := newServer(*data, *origin, *publicKey, token)
	if err != nil {
		log.Fatal(err)
	}
	httpServer := &http.Server{Addr: *listen, Handler: app, ReadHeaderTimeout: 10 * time.Second, ReadTimeout: 10 * time.Minute, WriteTimeout: 10 * time.Minute, IdleTimeout: 60 * time.Second, MaxHeaderBytes: 16384}
	log.Print("BCM update backend listening on ", *listen)
	log.Fatal(httpServer.ListenAndServe())
}
