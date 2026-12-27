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
	if err := download(client, server.URL+"/catalog", server.URL, 100, &body); err != nil {
		t.Fatal(err)
	}
	if body.String() != "signed catalog" {
		t.Fatalf("wrong bytes: %q", body.String())
	}
	// Use the system roots to prove an untrusted test certificate is rejected.
	untrusted := server.Client()
	untrusted.Transport.(*http.Transport).TLSClientConfig.RootCAs = nil
	if err := download(untrusted, server.URL, server.URL, 100, &body); err == nil {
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
		{"declared size", func(w http.ResponseWriter, r *http.Request) { w.Write([]byte("oversize")) }, 3, "size limit"},
		{"stream size", func(w http.ResponseWriter, r *http.Request) { w.(http.Flusher).Flush(); w.Write([]byte("oversize")) }, 3, "size limit"},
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
			err = download(client, server.URL, server.URL, tc.limit, &body)
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("got %v, expected %q", err, tc.want)
			}
			if int64(body.Len()) > tc.limit {
				t.Fatal("released too many bytes")
			}
		})
	}
}

func TestFixedOriginAndLimits(t *testing.T) {
	for _, target := range []string{"http://bcm.blackcurrant.cloud/catalog", "https://evil.example/catalog", "https://bcm.blackcurrant.cloud:444/catalog", "https://user@bcm.blackcurrant.cloud/catalog", "https://bcm.blackcurrant.cloud/catalog?x=1", "https://bcm.blackcurrant.cloud/catalog#x"} {
		if err := download(nil, target, origin, 100, &bytes.Buffer{}); err == nil {
			t.Fatalf("accepted %s", target)
		}
	}
	for _, limit := range []int64{0, -1, maximumBytes + 1} {
		if err := download(nil, origin, origin, limit, &bytes.Buffer{}); err == nil {
			t.Fatalf("accepted limit %d", limit)
		}
	}
	if _, err := clientForCA([]byte("not a certificate")); err == nil {
		t.Fatal("invalid CA accepted")
	}
}

func TestRegistryDoesNotSendDeviceTelemetry(t *testing.T) {
	t.Setenv("BCM_META_DEVICE_PIN", "0123ABCD")
	client := &http.Client{Transport: testTransport(func(request *http.Request) (*http.Response, error) {
		if request.URL.String() != registryURL || request.Header.Get("X-Service-ID") != "" || request.Header.Get("X-Device-PIN") != "" {
			t.Fatalf("unexpected registry request: %s %v", request.URL, request.Header)
		}
		return &http.Response{StatusCode: 200, Body: io.NopCloser(strings.NewReader("{}"))}, nil
	})}
	if err := download(client, registryURL, registryOrigin, 512*1024, io.Discard); err != nil {
		t.Fatal(err)
	}
}

type testTransport func(*http.Request) (*http.Response, error)

func (transport testTransport) RoundTrip(request *http.Request) (*http.Response, error) {
	return transport(request)
}

func TestLegacyPackageUsesNewHost(t *testing.T) {
	const path = "/packages/weather-0123456789abcdef.zip"
	client := &http.Client{Transport: testTransport(func(request *http.Request) (*http.Response, error) {
		if request.URL.String() != origin+path {
			t.Fatalf("download requested %s", request.URL)
		}
		return &http.Response{StatusCode: 200, Body: io.NopCloser(strings.NewReader("zip"))}, nil
	})}
	var output bytes.Buffer
	if err := download(client, legacyOrigin+path, origin, 3, &output); err != nil || output.String() != "zip" {
		t.Fatalf("download returned %q, %v", output.String(), err)
	}
	for _, target := range []string{legacyOrigin + "/api/v1/catalog", legacyOrigin + path + "?debug=1", legacyOrigin + path + "?", legacyOrigin + "/packages/%77eather-0123456789abcdef.zip"} {
		if err := download(client, target, origin, 3, io.Discard); err == nil {
			t.Fatalf("accepted %s", target)
		}
	}
}
