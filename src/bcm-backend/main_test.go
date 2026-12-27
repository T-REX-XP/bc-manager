package main

import (
	"bytes"
	"crypto"
	"crypto/rand"
	"crypto/rsa"
	"crypto/sha256"
	"crypto/x509"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"image"
	"image/png"
	"io"
	"mime/multipart"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

type fixture struct {
	app     *server
	key     *rsa.PrivateKey
	keyPath string
	c       catalog
	files   map[string][]byte
}

const testPublisherToken = "bcm-test-publisher-token-0123456789"

func setup(t *testing.T) *fixture {
	t.Helper()
	key, err := rsa.GenerateKey(rand.Reader, 2048)
	if err != nil {
		t.Fatal(err)
	}
	directory := t.TempDir()
	keyBytes, _ := x509.MarshalPKIXPublicKey(&key.PublicKey)
	keyPath := filepath.Join(directory, "public.pem")
	if err := os.WriteFile(keyPath, pem.EncodeToMemory(&pem.Block{Type: "PUBLIC KEY", Bytes: keyBytes}), 0600); err != nil {
		t.Fatal(err)
	}
	app, err := newServer(filepath.Join(directory, "data"), "https://bcm.blackcurrant.cloud", keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	f := &fixture{app: app, key: key, keyPath: keyPath, files: map[string][]byte{"bbid": []byte("signed bbid ZIP fixture"), "weather": []byte("signed weather ZIP fixture")}}
	f.c = catalog{Schema: 1, Version: "2026.10.30", Sequence: 1, Issued: time.Now().Unix() - 1, Expires: time.Now().Unix() + 3600, Notes: "Fixture release"}
	var icon bytes.Buffer
	if err := png.Encode(&icon, image.NewRGBA(image.Rect(0, 0, 2, 2))); err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"bbid", "weather"} {
		data := f.files[name]
		sum := sha256.Sum256(data)
		digest := hex.EncodeToString(sum[:])
		p := Package{Name: name, ID: name, Title: name, Version: "1.0.0.1", URL: "https://bcm.blackcurrant.cloud/packages/" + name + "-" + digest[:16] + ".zip", SHA256: digest, Size: int64(len(data)), Verify: "f:/var/addons/" + name + "/data/file:1:2"}
		p.IconPNG = base64.StdEncoding.EncodeToString(icon.Bytes())
		p.Author = "Fixture Creator"
		if name == "weather" {
			p.Requires = []string{"bbid"}
		}
		f.c.Packages = append(f.c.Packages, p)
	}
	return f
}
func (f *fixture) signed(t *testing.T) []byte {
	t.Helper()
	payload, _ := json.Marshal(f.c)
	return f.signPayload(t, payload)
}
func (f *fixture) signPayload(t *testing.T, payload []byte) []byte {
	t.Helper()
	sum := sha256.Sum256(payload)
	signature, err := rsa.SignPKCS1v15(rand.Reader, f.key, crypto.SHA256, sum[:])
	if err != nil {
		t.Fatal(err)
	}
	outer, _ := json.Marshal(envelope{Schema: 1, Payload: base64.StdEncoding.EncodeToString(payload), Signature: base64.StdEncoding.EncodeToString(signature)})
	return outer
}
func (f *fixture) publish(t *testing.T, raw []byte) *httptest.ResponseRecorder {
	t.Helper()
	var body bytes.Buffer
	writer := multipart.NewWriter(&body)
	first, _ := writer.CreateFormFile("catalog", "catalog.json")
	first.Write(raw)
	for _, p := range f.c.Packages {
		part, _ := writer.CreateFormFile(p.Name, fileName(p))
		part.Write(f.files[p.Name])
	}
	writer.Close()
	request := httptest.NewRequest("POST", "/api/v1/releases", &body)
	request.Header.Set("Content-Type", writer.FormDataContentType())
	request.Header.Set("Authorization", "Bearer "+testPublisherToken)
	result := httptest.NewRecorder()
	f.app.ServeHTTP(result, request)
	return result
}
func request(app *server, path string) *httptest.ResponseRecorder {
	result := httptest.NewRecorder()
	app.ServeHTTP(result, httptest.NewRequest("GET", path, nil))
	return result
}
func TestPublishReadPackagesRangeAndRestart(t *testing.T) {
	f := setup(t)
	raw := f.signed(t)
	if r := f.publish(t, raw); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	if r := request(f.app, "/api/v1/catalog"); r.Code != 200 || !bytes.Equal(r.Body.Bytes(), raw) {
		t.Fatal("catalog parity")
	}
	r := request(f.app, "/api/v1/packages")
	if r.Code != 200 || !bytes.Contains(r.Body.Bytes(), []byte(`"version":"1.0.0.1"`)) {
		t.Fatal(r.Body.String())
	}
	p := f.c.Packages[1]
	req := httptest.NewRequest("GET", "/packages/"+fileName(p), nil)
	req.Header.Set("Range", "bytes=0-5")
	out := httptest.NewRecorder()
	f.app.ServeHTTP(out, req)
	if out.Code != 206 || out.Body.String() != string(f.files[p.Name][:6]) {
		t.Fatal("range", out.Code, out.Body.String())
	}
	restarted, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if request(restarted, "/api/v1/catalog").Code != 200 {
		t.Fatal("persistent catalog unavailable")
	}
	if r := f.publish(t, raw); r.Code != 200 {
		t.Fatal("idempotency", r.Code)
	}
}

func TestWithdrawnVoLTEArchiveAndPublicationReturnGone(t *testing.T) {
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != http.StatusCreated {
		t.Fatal(r.Code, r.Body.String())
	}
	p := f.c.Packages[1]
	p.Name, p.ID = "volte", "volte"
	p.URL = f.app.origin + "/packages/" + fileName(p)
	p.Verify = "f:/var/addons/volte/data/file:1:2"
	f.files[p.Name] = f.files["weather"]
	if err := os.WriteFile(filepath.Join(f.app.data, "blobs", fileName(p)), f.files[p.Name], 0600); err != nil {
		t.Fatal(err)
	}
	for _, method := range []string{http.MethodGet, http.MethodHead} {
		out := httptest.NewRecorder()
		f.app.ServeHTTP(out, httptest.NewRequest(method, "/packages/"+fileName(p), nil))
		if out.Code != http.StatusGone || out.Header().Get("Cache-Control") != "no-store" {
			t.Fatal(method, out.Code, out.Header())
		}
	}
	f.c.Sequence++
	f.c.Packages[1] = p
	if r := f.publish(t, f.signed(t)); r.Code != http.StatusGone {
		t.Fatal(r.Code, r.Body.String())
	}
	if r := request(f.app, "/packages/"+fileName(f.app.current.Load().Catalog.Packages[1])); r.Code != http.StatusOK {
		t.Fatal(r.Code, r.Body.String())
	}
}
func TestInvalidSignatureDoesNotChangeCurrentRelease(t *testing.T) {
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Body.String())
	}
	before := request(f.app, "/api/v1/catalog").Body.String()
	f.c.Sequence = 2
	raw := f.signed(t)
	raw[bytes.Index(raw, []byte(`"signature":"`))+14] ^= 1
	if r := f.publish(t, raw); r.Code != 403 {
		t.Fatal(r.Code, r.Body.String())
	}
	if request(f.app, "/api/v1/catalog").Body.String() != before {
		t.Fatal("unsigned catalog became current")
	}
}

func TestLegacyCatalogSurvivesOriginMigration(t *testing.T) {
	f := setup(t)
	f.app.origin = "https://bcm.futurein.cloud"
	for i := range f.c.Packages {
		p := &f.c.Packages[i]
		p.URL = f.app.origin + "/packages/" + fileName(*p)
	}
	raw := f.signed(t)
	if r := f.publish(t, raw); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	migrated, err := newServer(f.app.data, "https://bcm.blackcurrant.cloud", f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if r := request(migrated, "/api/v1/catalog"); r.Code != 200 || !bytes.Equal(r.Body.Bytes(), raw) {
		t.Fatal("persisted signed catalog changed during migration")
	}
	if _, err := migrated.verify(raw, true); err == nil {
		t.Fatal("new publications must use the new origin")
	}
}
func TestCorruptPackagePreservesCurrentAndCleansStaging(t *testing.T) {
	f := setup(t)
	raw := f.signed(t)
	f.files["weather"] = []byte("bad bytes")
	if r := f.publish(t, raw); r.Code != 400 {
		t.Fatal(r.Code, r.Body.String())
	}
	if f.app.current.Load() != nil {
		t.Fatal("partial release published")
	}
	staged, _ := filepath.Glob(filepath.Join(f.app.data, ".publish-*"))
	if len(staged) != 0 {
		t.Fatal("staging leak")
	}
}
func TestRollbackVersionConflictAndOriginRejected(t *testing.T) {
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Body.String())
	}
	f.c.Notes = "conflict"
	if r := f.publish(t, f.signed(t)); r.Code != 409 {
		t.Fatal(r.Code)
	}
	f.c.Sequence = 2
	f.files["weather"] = []byte("changed ZIP")
	sum := sha256.Sum256(f.files["weather"])
	p := &f.c.Packages[1]
	p.SHA256 = hex.EncodeToString(sum[:])
	p.Size = int64(len(f.files["weather"]))
	p.URL = f.app.origin + "/packages/" + fileName(*p)
	if r := f.publish(t, f.signed(t)); r.Code != 409 {
		t.Fatal("mutable version accepted", r.Code, r.Body.String())
	}
	p.Version = "2.0.0"
	p.URL = "https://other.example/packages/" + fileName(*p)
	if r := f.publish(t, f.signed(t)); r.Code != 403 {
		t.Fatal("other origin accepted", r.Code)
	}
}
func TestExpiredDuplicateKeysAndBadDependenciesRejected(t *testing.T) {
	for _, kind := range []string{"expiry", "duplicate", "dependency"} {
		t.Run(kind, func(t *testing.T) {
			f := setup(t)
			var raw []byte
			switch kind {
			case "expiry":
				f.c.Expires = time.Now().Unix() - 1
				raw = f.signed(t)
			case "dependency":
				f.c.Packages[0].Requires = []string{"weather"}
				raw = f.signed(t)
			case "duplicate":
				payload, _ := json.Marshal(f.c)
				payload = bytes.Replace(payload, []byte(`"sequence":1`), []byte(`"sequence":1,"sequence":2`), 1)
				raw = f.signPayload(t, payload)
			}
			if r := f.publish(t, raw); r.Code != 403 {
				t.Fatal(r.Code, r.Body.String())
			}
		})
	}
}
func TestPublishAndRestoreCatalogWithRequiredSources(t *testing.T) {
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	f.c.Schema, f.c.Sequence = 2, 2
	digest := strings.Repeat("a", 64)
	f.c.Packages[1].RequiredSources = requiredSources{
		"/base/bin/provider":                                 digest,
		"/base/usr/bin/provider":                             digest,
		"/base/usr/lib/libprovider.so":                       digest,
		"/base/usr/sbin/provider":                            digest,
		"/base/usr/hmi/path+mod/provider":                    digest,
		"/usr/lib/libprovider.so":                            digest,
		"/apps/sys.example.release-1/native/lib/provider.so": digest,
	}
	raw := f.signed(t)
	if r := f.publish(t, raw); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	restarted, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if r := request(restarted, "/api/v1/catalog"); r.Code != 200 || !bytes.Equal(raw, r.Body.Bytes()) {
		t.Fatal("schema 2 signed catalog was not retained exactly")
	}
	if r := request(restarted, "/api/v1/packages"); r.Code != 200 || !bytes.Contains(r.Body.Bytes(), []byte(`"required_sources"`)) {
		t.Fatal("expected package source digests", r.Code, r.Body.String())
	}
}

func TestMalformedRequiredSourcesRejected(t *testing.T) {
	f := setup(t)
	hash := strings.Repeat("a", 64)
	member := `"/base/bin/provider":"` + hash + `"`
	tooMany := make([]string, 33)
	for i := range tooMany {
		tooMany[i] = `"/base/bin/provider` + strings.Repeat("x", i) + `":"` + hash + `"`
	}
	for _, tc := range []struct {
		name   string
		schema int
		fields string
	}{
		{"schema 1", 1, `"required_sources":{` + member + `},`},
		{"schema 2 without constraints", 2, ""},
		{"schema 3", 3, `"required_sources":{` + member + `},`},
		{"null", 2, `"required_sources":null,`},
		{"empty", 2, `"required_sources":{},`},
		{"array", 2, `"required_sources":[],`},
		{"too many", 2, `"required_sources":{` + strings.Join(tooMany, ",") + `},`},
		{"duplicate source", 2, `"required_sources":{` + member + `,` + member + `},`},
		{"duplicate field", 2, `"required_sources":{` + member + `},"required_sources":{` + member + `},`},
		{"field alias", 2, `"REQUIRED_SOURCES":{` + member + `},`},
		{"null digest", 2, `"required_sources":{"/base/bin/provider":null},`},
		{"wrong digest", 2, `"required_sources":{"/base/bin/provider":"123"},`},
		{"uppercase digest", 2, `"required_sources":{"/base/bin/provider":"` + strings.ToUpper(hash) + `"},`},
	} {
		t.Run(tc.name, func(t *testing.T) {
			f.c.Schema = tc.schema
			payload, _ := json.Marshal(f.c)
			payload = bytes.Replace(payload, []byte(`"title":"bbid"`), []byte(tc.fields+`"title":"bbid"`), 1)
			if r := f.publish(t, f.signPayload(t, payload)); r.Code != 403 {
				t.Fatal(r.Code, r.Body.String())
			}
		})
	}
	f.c.Schema = 2
	for _, path := range []string{
		"/base/bin/" + strings.Repeat("x", 503), "/base/bin", "/base/bin/./provider", "/base/bin/provider/..",
		"/base/bin//provider", "/var/addons/weather/data/private", "/apps/vendor/native/provider", "/usr/lib/provider/",
		"/base/bin/providers/secret.KEY", "/usr/lib/cert.p12", "/usr/lib/cert.PfX", "/base/bin/providér",
	} {
		t.Run(path, func(t *testing.T) {
			f.c.Packages[0].RequiredSources = requiredSources{path: hash}
			if r := f.publish(t, f.signed(t)); r.Code != 403 {
				t.Fatal(r.Code, r.Body.String())
			}
		})
	}
}

func TestNoDirectoryListingAndNoPrivateKeyRequired(t *testing.T) {
	f := setup(t)
	if request(f.app, "/healthz").Code != 200 {
		t.Fatal("health")
	}
	if request(f.app, "/api/v1/catalog").Code != 503 {
		t.Fatal("false empty release")
	}
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Body.String())
	}
	for _, path := range []string{"/packages/", "/packages/../../public.pem", "/data/catalog.json", "/run/config/release-key.pem"} {
		if r := request(f.app, path); r.Code != 404 {
			t.Fatal(path, r.Code)
		}
	}
}
func TestIncompleteMultipartCannotPublish(t *testing.T) {
	f := setup(t)
	var body bytes.Buffer
	writer := multipart.NewWriter(&body)
	first, _ := writer.CreateFormFile("catalog", "catalog.json")
	first.Write(f.signed(t))
	writer.Close()
	req := httptest.NewRequest(http.MethodPost, "/api/v1/releases", &body)
	req.Header.Set("Content-Type", writer.FormDataContentType())
	req.Header.Set("Authorization", "Bearer "+testPublisherToken)
	out := httptest.NewRecorder()
	f.app.ServeHTTP(out, req)
	if out.Code != 400 {
		t.Fatal(out.Code, out.Body.String())
	}
	if _, err := os.Stat(filepath.Join(f.app.data, "catalog.json")); !os.IsNotExist(err) {
		t.Fatal("partial catalog persisted")
	}
}
func TestPersistedPackageTamperingRefusesStartup(t *testing.T) {
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Body.String())
	}
	if err := os.WriteFile(filepath.Join(f.app.data, "blobs", fileName(f.c.Packages[0])), []byte("tamper"), 0640); err != nil {
		t.Fatal(err)
	}
	if _, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken); err == nil {
		t.Fatal("tampered persistence accepted")
	}
}

var _ io.Reader

func TestPublisherAuthentication(t *testing.T) {
	f := setup(t)
	for _, authorization := range []string{"", "Basic ignored", "Bearer wrong", "Bearer another-publisher-token-0123456789"} {
		req := httptest.NewRequest("POST", "/api/v1/releases", bytes.NewBufferString("not parsed before authentication"))
		if authorization != "" {
			req.Header.Set("Authorization", authorization)
		}
		out := httptest.NewRecorder()
		f.app.ServeHTTP(out, req)
		if out.Code != 401 || out.Header().Get("WWW-Authenticate") == "" {
			t.Fatalf("authentication accepted: %q: %d", authorization, out.Code)
		}
	}
	if _, err := newServer(f.app.data, f.app.origin, f.keyPath, ""); err == nil {
		t.Fatal("server started without authentication")
	}
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	if request(f.app, "/api/v1/catalog").Code != 200 || request(f.app, "/api/v1/packages").Code != 200 {
		t.Fatal("public app routes require publisher credentials")
	}
}

func TestMultipleHigherPackageVersionsPersist(t *testing.T) {
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Body.String())
	}
	original := append([]Package(nil), f.c.Packages...)
	f.c.Sequence = 2
	f.c.Version = "2026.11.01"
	for i := range f.c.Packages {
		p := &f.c.Packages[i]
		f.files[p.Name] = append(f.files[p.Name], []byte(" version two")...)
		sum := sha256.Sum256(f.files[p.Name])
		p.SHA256 = hex.EncodeToString(sum[:])
		p.Size = int64(len(f.files[p.Name]))
		p.URL = f.app.origin + "/packages/" + fileName(*p)
		p.Version = []string{"1.0.1.1", "1.10.0.1"}[i]
	}
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	restarted, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if restarted.current.Load().Catalog.Packages[1].Version != "1.10.0.1" {
		t.Fatal("higher package version lost on restart")
	}
	for _, p := range original {
		if request(restarted, "/packages/"+fileName(p)).Code != 200 {
			t.Fatal("previous package version was removed")
		}
	}
	f.c.Sequence = 3
	f.c.Packages[1].Version = "1.9.0.1"
	if r := f.publish(t, f.signed(t)); r.Code != 409 {
		t.Fatal("numeric package downgrade accepted", r.Code, r.Body.String())
	}
}

func TestPackageVersionContractAndIdentity(t *testing.T) {
	for _, version := range []string{"1", "1.0", "1.2.3.4.5", "release", "1.0.0-rc1", "1000000000.0.0"} {
		f := setup(t)
		f.c.Packages[0].Version = version
		if r := f.publish(t, f.signed(t)); r.Code != 403 {
			t.Fatalf("invalid package version accepted %q: %d", version, r.Code)
		}
	}
	f := setup(t)
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Body.String())
	}
	f.c.Sequence = 2
	f.c.Packages[0].Version = "v1.0.0.1"
	if r := f.publish(t, f.signed(t)); r.Code != 409 {
		t.Fatal("equivalent version relabel accepted")
	}
	f.c.Packages[0].Version = "1.0.1.1"
	f.c.Packages[0].ID = "other-native-addon"
	f.c.Packages[0].Verify = "f:/var/addons/other-native-addon/data/file:1:2"
	if r := f.publish(t, f.signed(t)); r.Code != 409 {
		t.Fatal("native package identity changed", r.Code, r.Body.String())
	}
}
