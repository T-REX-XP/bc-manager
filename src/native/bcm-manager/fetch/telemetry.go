package main

import (
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"regexp"
	"strconv"
	"strings"
)

var metadataName = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$`)
var metadataPIN = regexp.MustCompile(`^[0-9A-F]{8}$`)

// Identification is sent only by the fixed-origin client. Publisher credentials
// and account data are never read by the handset downloader.
func addTelemetry(request *http.Request) error {
	request.Header.Set("X-Service-ID", "bcm")
	for environment, header := range map[string]string{
		"BCM_META_APP_ID": "X-App-ID", "BCM_META_APP_NAME": "X-App-Name",
		"BCM_META_APP_VERSION": "X-App-Version", "BCM_META_DEVICE_MODEL": "X-Device-Model",
		"BCM_META_DEVICE_PIN": "X-Device-PIN", "BCM_META_PACKAGE_VERSIONS": "X-Package-Versions",
		"BCM_META_INVENTORY_AT": "X-Package-Inventory-At",
	} {
		value := os.Getenv(environment)
		if value == "" {
			continue
		}
		limit := 128
		if header == "X-Package-Versions" {
			limit = 6144
		}
		if len(value) > limit || strings.IndexFunc(value, func(r rune) bool { return r < 32 || r > 126 }) >= 0 {
			return fmt.Errorf("invalid %s telemetry field", header)
		}
		if header == "X-Device-PIN" && !metadataPIN.MatchString(value) {
			return errors.New("invalid device PIN metadata")
		}
		if header == "X-App-ID" && !metadataName.MatchString(value) {
			return errors.New("invalid application identity metadata")
		}
		if header == "X-Package-Inventory-At" {
			if _, err := strconv.ParseInt(value, 10, 64); err != nil {
				return errors.New("invalid inventory timestamp")
			}
		}
		request.Header.Set(header, value)
	}
	version := os.Getenv("BCM_META_APP_VERSION")
	if version == "" {
		version = "unknown"
	}
	request.Header.Set("User-Agent", "BC Manager/"+version+" (BlackBerry10; Go)")
	return nil
}

func reportInventory(client *http.Client) error {
	request, err := http.NewRequest(http.MethodPost, origin+"/api/v1/telemetry", http.NoBody)
	if err != nil {
		return err
	}
	if err := addTelemetry(request); err != nil {
		return err
	}
	response, err := client.Do(request)
	if err != nil {
		return err
	}
	defer response.Body.Close()
	_, _ = io.Copy(io.Discard, io.LimitReader(response.Body, 16384))
	if response.StatusCode != http.StatusNoContent {
		return fmt.Errorf("telemetry returned HTTP %d", response.StatusCode)
	}
	return nil
}
