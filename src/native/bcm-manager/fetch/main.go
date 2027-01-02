// bcm-fetch supplies modern verified HTTPS to the native Cascades application.
// It is an unprivileged, one-request child process; stdout contains only body bytes.
// The registry comes from GitHub Pages and patch ZIPs come from GitHub Releases.
package main

import (
	"crypto/tls"
	"crypto/x509"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"time"
)

const registryURL = "https://t-rex-xp.github.io/bc-manager/registry.json"
const assetHost = "release-assets.githubusercontent.com"
const maximumRegistryBytes int64 = 512 * 1024
const maximumPackageBytes int64 = 128 * 1024 * 1024

var releasePackage = regexp.MustCompile(`^https://github\.com/T-REX-XP/bc-manager/releases/download/([a-z0-9-]+)-v([0-9]+(?:\.[0-9]+){3})/([a-z0-9-]+)-([0-9]+(?:\.[0-9]+){3})\.zip$`)

func allowedLimit(target string) (int64, error) {
	if target == registryURL {
		return maximumRegistryBytes, nil
	}
	if part := releasePackage.FindStringSubmatch(target); part != nil && part[1] == part[3] && part[2] == part[4] {
		return maximumPackageBytes, nil
	}
	return 0, errors.New("the download address is not the patch registry or a patch release")
}

// GitHub answers a release download with one redirect to its asset storage.
// No other redirect is followed. The caller checks the size and SHA-256.
func checkRedirect(next *http.Request, via []*http.Request) error {
	if len(via) == 1 && releasePackage.MatchString(via[0].URL.String()) &&
		next.URL.Scheme == "https" && next.URL.Host == assetHost && next.URL.User == nil {
		next.Header.Del("Referer")
		return nil
	}
	return errors.New("unexpected download redirect")
}

func clientForCA(pem []byte) (*http.Client, error) {
	roots := x509.NewCertPool()
	if !roots.AppendCertsFromPEM(pem) {
		return nil, errors.New("BC Manager's public HTTPS trust certificate is missing or invalid")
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
		CheckRedirect: checkRedirect,
	}, nil
}

func download(client *http.Client, target string, limit int64, output io.Writer) error {
	request, err := http.NewRequest(http.MethodGet, target, nil)
	if err != nil {
		return err
	}
	request.Header.Set("Accept-Encoding", "identity")
	request.Header.Set("User-Agent", "bc-manager")
	response, err := client.Do(request)
	if err != nil {
		return fmt.Errorf("HTTPS request failed: %w", err)
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		return fmt.Errorf("the server returned HTTP %d", response.StatusCode)
	}
	if response.ContentLength > limit {
		return errors.New("the response exceeds the expected download size")
	}
	if value := response.Header.Get("Content-Encoding"); value != "" && value != "identity" {
		return errors.New("unexpected compressed HTTP response")
	}
	// Copy at most the expected size. Read one further byte without releasing it to stdout.
	written, err := io.Copy(output, io.LimitReader(response.Body, limit))
	if err != nil {
		return fmt.Errorf("download interrupted after %d bytes: %w", written, err)
	}
	var extra [1]byte
	if n, err := response.Body.Read(extra[:]); n != 0 || err != io.EOF {
		if n != 0 {
			return errors.New("the response exceeds the expected download size")
		}
		return fmt.Errorf("download did not finish: %w", err)
	}
	return nil
}

func run() error {
	if len(os.Args) != 3 {
		return errors.New("expected bcm-fetch HTTPS_URL MAX_BYTES")
	}
	maximum, err := allowedLimit(os.Args[1])
	if err != nil {
		return err
	}
	limit, err := strconv.ParseInt(os.Args[2], 10, 64)
	if err != nil || limit < 1 || limit > maximum {
		return errors.New("invalid download size limit")
	}
	executable, err := os.Executable()
	if err != nil {
		return err
	}
	pem, err := os.ReadFile(filepath.Join(filepath.Dir(executable), "config", "tls-ca.pem"))
	if err != nil {
		return errors.New("cannot read BC Manager's public HTTPS trust certificate")
	}
	client, err := clientForCA(pem)
	if err != nil {
		return err
	}
	defer client.CloseIdleConnections()
	return download(client, os.Args[1], limit, os.Stdout)
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
