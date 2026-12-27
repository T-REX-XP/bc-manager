// bcm-fetch supplies modern verified HTTPS to the native Cascades application.
// It is an unprivileged, one-request child process; stdout contains only body bytes.
package main

import (
	"crypto/tls"
	"crypto/x509"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"time"
)

const originHost = "bcm.blackcurrant.cloud"
const origin = "https://" + originHost
const registryURL = "https://t-rex-xp.github.io/bc-manager/registry.json"
const registryOrigin = "https://t-rex-xp.github.io"
const legacyOrigin = "https://bcm.futurein.cloud"
const maximumBytes int64 = 128 * 1024 * 1024

var legacyPackagePath = regexp.MustCompile(`^/packages/[a-zA-Z0-9][a-zA-Z0-9._-]{0,127}-[a-f0-9]{16}\.zip$`)
var registryPackagePath = regexp.MustCompile(`^/bc-manager/addons/[a-z0-9-]+-[0-9]+(\.[0-9]+){3}\.zip$`)

func clientForCA(pem []byte) (*http.Client, error) {
	roots := x509.NewCertPool()
	if !roots.AppendCertsFromPEM(pem) {
		return nil, errors.New("BCM's public HTTPS trust certificate is missing or invalid")
	}
	return &http.Client{
		Timeout: 30 * time.Minute,
		Transport: &http.Transport{
			Proxy:                 nil,
			DialContext:           (&net.Dialer{Timeout: 15 * time.Second}).DialContext,
			TLSClientConfig:       &tls.Config{MinVersion: tls.VersionTLS12, RootCAs: roots},
			TLSHandshakeTimeout:   15 * time.Second,
			ResponseHeaderTimeout: 30 * time.Second,
			DisableCompression:    true,
			DisableKeepAlives:     true,
			MaxConnsPerHost:       1,
		},
		CheckRedirect: func(*http.Request, []*http.Request) error {
			return errors.New("BCM does not accept download redirects")
		},
	}, nil
}

func download(client *http.Client, target, allowedOrigin string, limit int64, output io.Writer) error {
	u, err := url.Parse(target)
	if err != nil || u.Scheme != "https" || u.User != nil || u.Fragment != "" || u.RawQuery != "" || u.ForceQuery || u.Opaque != "" {
		return errors.New("the download address is outside the fixed BCM HTTPS service")
	}
	// Existing signed catalogs can still name the old host for immutable ZIPs.
	if allowedOrigin == origin && u.Scheme+"://"+u.Host == legacyOrigin && legacyPackagePath.MatchString(u.EscapedPath()) {
		u.Host = originHost
	}
	if u.Scheme+"://"+u.Host != allowedOrigin {
		return errors.New("the download address is outside the fixed BCM HTTPS service")
	}
	if limit < 1 || limit > maximumBytes {
		return errors.New("invalid download size limit")
	}
	request, err := http.NewRequest(http.MethodGet, u.String(), nil)
	if err != nil {
		return err
	}
	if allowedOrigin != registryOrigin {
		if err := addTelemetry(request); err != nil {
			return err
		}
	}
	request.Header.Set("Accept-Encoding", "identity")
	response, err := client.Do(request)
	if err != nil {
		return fmt.Errorf("HTTPS request failed: %w", err)
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		return fmt.Errorf("BCM returned HTTP %d", response.StatusCode)
	}
	if response.ContentLength > limit {
		return errors.New("the response exceeds the signed download size limit")
	}
	if value := response.Header.Get("Content-Encoding"); value != "" && value != "identity" {
		return errors.New("unexpected compressed HTTP response")
	}
	// Copy at most the signed bound. Read one further byte without releasing it to stdout.
	written, err := io.Copy(output, io.LimitReader(response.Body, limit))
	if err != nil {
		return fmt.Errorf("download interrupted after %d bytes: %w", written, err)
	}
	var extra [1]byte
	if n, err := response.Body.Read(extra[:]); n != 0 || err != io.EOF {
		if n != 0 {
			return errors.New("the response exceeds the signed download size limit")
		}
		return fmt.Errorf("download did not finish: %w", err)
	}
	return nil
}

func run() error {
	report := len(os.Args) == 2 && os.Args[1] == "--report"
	if !report && len(os.Args) != 3 {
		return errors.New("expected bcm-fetch HTTPS_URL MAX_BYTES")
	}
	var limit int64
	if !report {
		var err error
		limit, err = strconv.ParseInt(os.Args[2], 10, 64)
		if err != nil {
			return errors.New("invalid download size limit")
		}
	}
	executable, err := os.Executable()
	if err != nil {
		return err
	}
	pem, err := os.ReadFile(filepath.Join(filepath.Dir(executable), "config", "tls-ca.pem"))
	if err != nil {
		return errors.New("cannot read BCM's public HTTPS trust certificate")
	}
	client, err := clientForCA(pem)
	if err != nil {
		return err
	}
	defer client.CloseIdleConnections()
	if report {
		client.Timeout = 15 * time.Second
		return reportInventory(client)
	}
	allowedOrigin := origin
    target, parseErr := url.Parse(os.Args[1])
    if (os.Args[1] == registryURL && limit <= 512*1024) ||
        (parseErr == nil && target.Scheme+"://"+target.Host == registryOrigin && registryPackagePath.MatchString(target.EscapedPath())) {
		allowedOrigin = registryOrigin
	}
	return download(client, os.Args[1], allowedOrigin, limit, os.Stdout)
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
