package main

import (
	"bytes"
	"crypto/tls"
	"encoding/pem"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func TestVerifiedHTTPS(t *testing.T) {
	server := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.TLS.Version < tls.VersionTLS12 {
			t.Error("obsolete TLS negotiated")
		}
		if r.Header.Get("Accept-Encoding") != "identity" {
			t.Error("missing identity transfer encoding")
		}
		w.Write([]byte("signed catalog"))
	}))
	defer server.Close()
	ca := pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: server.Certificate().Raw})
	client, err := clientForCA(ca)
	if err != nil {
		t.Fatal(err)
	}
	defer client.CloseIdleConnections()
	var body bytes.Buffer
	if err := download(client, server.URL+"/catalog", 100, &body); err != nil {
		t.Fatal(err)
	}
	if body.String() != "signed catalog" {
		t.Fatalf("wrong bytes: %q", body.String())
	}
	// Use the system roots to prove an untrusted test certificate is rejected.
	untrusted := server.Client()
	untrusted.Transport.(*http.Transport).TLSClientConfig.RootCAs = nil
	if err := download(untrusted, server.URL, 100, &body); err == nil {
		t.Fatal("untrusted certificate accepted")
	}
}

func TestHTTPRefusalsAndBounds(t *testing.T) {
	for _, tc := range []struct {
		name    string
		handler http.HandlerFunc
		limit   int64
		want    string
	}{
		{"status", func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(503) }, 100, "HTTP 503"},
		{"redirect", func(w http.ResponseWriter, r *http.Request) { http.Redirect(w, r, "/elsewhere", 302) }, 100, "redirect"},
		{"declared size", func(w http.ResponseWriter, r *http.Request) { w.Write([]byte("oversize")) }, 3, "expected download size"},
		{"stream size", func(w http.ResponseWriter, r *http.Request) { w.(http.Flusher).Flush(); w.Write([]byte("oversize")) }, 3, "expected download size"},
		{"compressed", func(w http.ResponseWriter, r *http.Request) {
			w.Header().Set("Content-Encoding", "gzip")
			w.Write([]byte("x"))
		}, 100, "compressed"},
		{"truncated", func(w http.ResponseWriter, r *http.Request) {
			w.Header().Set("Content-Length", "100")
			w.Write([]byte("x"))
		}, 100, "interrupted"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := httptest.NewTLSServer(tc.handler)
			defer server.Close()
			ca := pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: server.Certificate().Raw})
			client, err := clientForCA(ca)
			if err != nil {
				t.Fatal(err)
			}
			defer client.CloseIdleConnections()
			var body bytes.Buffer
			err = download(client, server.URL, tc.limit, &body)
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("got %v, expected %q", err, tc.want)
			}
			if int64(body.Len()) > tc.limit {
				t.Fatal("released too many bytes")
			}
		})
	}
}

const releaseZIP = "https://github.com/T-REX-XP/bc-manager/releases/download/weather-v2027.1.2.0/weather-2027.1.2.0.zip"

func TestOnlyRegistryAndReleasePackagesAreAllowed(t *testing.T) {
	for target, want := range map[string]int64{registryURL: maximumRegistryBytes, releaseZIP: maximumPackageBytes} {
		if got, err := allowedLimit(target); err != nil || got != want {
			t.Fatalf("%s: %d, %v", target, got, err)
		}
	}
	for _, target := range []string{
		"http" + strings.TrimPrefix(releaseZIP, "https"), registryURL + "?x=1", releaseZIP + "?x=1", releaseZIP + "#x",
		strings.Replace(releaseZIP, "github.com", "github.com:444", 1), strings.Replace(releaseZIP, "github.com", "u@github.com", 1),
		strings.Replace(releaseZIP, "T-REX-XP", "someone", 1), strings.Replace(releaseZIP, "/weather-2027", "/maps-2027", 1),
		strings.Replace(releaseZIP, "weather-v2027.1.2.0", "weather-v2027.1.3.0", 1),
		"https://" + assetHost + "/file", "https://bcm.blackcurrant.cloud/api/v1/catalog",
	} {
		if _, err := allowedLimit(target); err == nil {
			t.Fatalf("accepted %s", target)
		}
	}
}

type testTransport func(*http.Request) (*http.Response, error)

func (transport testTransport) RoundTrip(request *http.Request) (*http.Response, error) {
	return transport(request)
}

func redirectingClient(t *testing.T, locations map[string]string) *http.Client {
	client, err := clientForCA(pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: httptestCertificate(t)}))
	if err != nil {
		t.Fatal(err)
	}
	client.Transport = testTransport(func(request *http.Request) (*http.Response, error) {
		if request.Header.Get("Referer") != "" || len(request.Header["X-Device-Pin"]) != 0 {
			t.Errorf("unexpected request headers: %v", request.Header)
		}
		if location, ok := locations[request.URL.String()]; ok {
			return &http.Response{StatusCode: 302, Header: http.Header{"Location": {location}}, Body: http.NoBody, Request: request}, nil
		}
		return &http.Response{StatusCode: 200, Header: http.Header{}, Body: io.NopCloser(strings.NewReader("zip")), Request: request}, nil
	})
	return client
}

func httptestCertificate(t *testing.T) []byte {
	server := httptest.NewTLSServer(http.NotFoundHandler())
	defer server.Close()
	return server.Certificate().Raw
}

func TestReleaseDownloadFollowsOneStorageRedirect(t *testing.T) {
	storage := "https://" + assetHost + "/asset?sig=abc"
	var output bytes.Buffer
	if err := download(redirectingClient(t, map[string]string{releaseZIP: storage}), releaseZIP, 3, &output); err != nil || output.String() != "zip" {
		t.Fatalf("%q, %v", output.String(), err)
	}
	for name, hops := range map[string]map[string]string{
		"other host":    {releaseZIP: "https://evil.example/asset"},
		"plain HTTP":    {releaseZIP: "http://" + assetHost + "/asset"},
		"second hop":    {releaseZIP: storage, storage: storage + "2"},
		"registry":      {registryURL: storage},
		"with password": {releaseZIP: "https://u:p@" + assetHost + "/asset"},
	} {
		target := releaseZIP
		if name == "registry" {
			target = registryURL
		}
		if err := download(redirectingClient(t, hops), target, 3, io.Discard); err == nil || !strings.Contains(err.Error(), "redirect") {
			t.Fatalf("%s: got %v", name, err)
		}
	}
}

func TestInvalidCA(t *testing.T) {
	if _, err := clientForCA([]byte("not a certificate")); err == nil {
		t.Fatal("invalid CA accepted")
	}
}
