package main

import (
	"bytes"
	"encoding/json"
	"net/http"
	"testing"
)

func TestDependencyMinimumVersions(t *testing.T) {
	f := setup(t)
	f.c.Packages[0].Version = "1.2.3.10"
	for _, test := range []struct {
		minimum string
		valid   bool
	}{
		{"1.2.3.9", true}, {"v1.2.3.10", true}, {"1.2.3.010", true},
		{"1.2.3", true}, {"1.2.3.0", true}, {"1.2.3.11", false},
		{"1.2.4", false}, {"1.2", false}, {"1.2.3.1000000000", false},
	} {
		t.Run(test.minimum, func(t *testing.T) {
			f.c.Packages[1].RequiresVersions = dependencyVersions{"bbid": test.minimum}
			for _, checkTime := range []bool{true, false} {
				_, err := f.app.verify(f.signed(t), checkTime)
				if (err == nil) != test.valid {
					t.Fatalf("verify(checkTime=%v): %v, want valid=%v", checkTime, err, test.valid)
				}
			}
		})
	}
}

func TestInvalidDependencyMetadataRejectedBeforeActivation(t *testing.T) {
	f := setup(t)
	for _, metadata := range []string{
		`{}`, `null`, `[]`, `{"bbid":null}`, `{"bbid":12}`, `{"weather":"1.0.0"}`,
		`{"bbid":"1.0.0.1","missing":"1.0.0"}`, `{"bbid":"1.0.0.2"}`,
		`{"bbid":"1.0.0","bbid":"1.0.0.1"}`,
	} {
		t.Run(metadata, func(t *testing.T) {
			payload, _ := json.Marshal(f.c)
			var document map[string]any
			json.Unmarshal(payload, &document)
			document["packages"].([]any)[1].(map[string]any)["requires_versions"] = json.RawMessage(metadata)
			payload, _ = json.Marshal(document)
			if result := f.publish(t, f.signPayload(t, payload)); result.Code != http.StatusForbidden {
				t.Fatalf("status=%d: %s", result.Code, result.Body.String())
			}
			if f.app.current.Load() != nil {
				t.Fatal("invalid release was activated")
			}
		})
	}
}

func TestDependencyVersionsArePublicAndPersisted(t *testing.T) {
	f := setup(t)
	f.c.Packages[1].RequiresVersions = dependencyVersions{"bbid": "1.0.0"}
	raw := f.signed(t)
	if result := f.publish(t, raw); result.Code != http.StatusCreated {
		t.Fatalf("publish: %d %s", result.Code, result.Body.String())
	}
	for _, restart := range []bool{false, true} {
		if restart {
			var err error
			f.app, err = newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
			if err != nil {
				t.Fatal(err)
			}
		}
		result := request(f.app, "/api/v1/packages")
		var public struct {
			Packages []Package `json:"packages"`
		}
		if result.Code != http.StatusOK || json.Unmarshal(result.Body.Bytes(), &public) != nil ||
			len(public.Packages) != 2 || public.Packages[1].RequiresVersions["bbid"] != "1.0.0" {
			t.Fatalf("public dependencies after restart=%v: %s", restart, result.Body.String())
		}
	}
	// The catalog remains the exact signed document on disk and over HTTP.
	result := request(f.app, "/api/v1/catalog")
	if result.Code != http.StatusOK || !bytes.Equal(result.Body.Bytes(), raw) {
		t.Fatal("signed catalog changed")
	}
}
