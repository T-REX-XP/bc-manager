package main

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestPackageAuthorRequiredAndValidated(t *testing.T) {
	f := setup(t)
	for _, author := range []string{"", " ", " admin", "admin ", "ad\nmin", "ad\x00min", "a\x7fb", "a\u0085b", "a\u2028b", strings.Repeat("é", 97)} {
		f.c.Packages[0].Author = author
		if result := f.publish(t, f.signed(t)); result.Code != 403 {
			t.Fatalf("invalid author %q accepted: %d", author, result.Code)
		}
		if f.app.current.Load() != nil {
			t.Fatal("invalid author activated a release")
		}
	}
	f.c.Packages[0].Author = "admin"
	f.c.Packages[1].Author = "Renée & Team"
	if result := f.publish(t, f.signed(t)); result.Code != 201 {
		t.Fatal(result.Code, result.Body.String())
	}
	var metadata struct {
		Packages []Package `json:"packages"`
	}
	if err := json.Unmarshal(request(f.app, "/api/v1/packages").Body.Bytes(), &metadata); err != nil {
		t.Fatal(err)
	}
	if metadata.Packages[0].Author != "admin" || metadata.Packages[1].Author != "Renée & Team" {
		t.Fatal("per-package author lost")
	}
	restarted, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if restarted.current.Load().Catalog.Packages[1].Author != "Renée & Team" {
		t.Fatal("author lost on restart")
	}
	f.c.Sequence++
	f.c.Packages[0].Author = "Updated credit"
	if result := f.publish(t, f.signed(t)); result.Code != 201 {
		t.Fatal(result.Code, result.Body.String())
	}
}

func TestLegacyAuthorCanBeAddedWithoutChangingPackages(t *testing.T) {
	f := setup(t)
	for i := range f.c.Packages {
		f.c.Packages[i].Author = ""
	}
	legacy := f.signed(t)
	history := filepath.Join(f.app.data, "releases", "1")
	if err := os.MkdirAll(history, 0700); err != nil {
		t.Fatal(err)
	}
	for _, path := range []string{filepath.Join(history, "catalog.json"), filepath.Join(f.app.data, "catalog.json")} {
		if err := os.WriteFile(path, legacy, 0600); err != nil {
			t.Fatal(err)
		}
	}
	for _, p := range f.c.Packages {
		if err := os.WriteFile(filepath.Join(f.app.data, "blobs", fileName(p)), f.files[p.Name], 0640); err != nil {
			t.Fatal(err)
		}
	}
	var err error
	f.app, err = newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if request(f.app, "/api/v1/catalog").Code != 200 {
		t.Fatal("legacy catalog unavailable")
	}
	f.c.Sequence++
	if result := f.publish(t, f.signed(t)); result.Code != 403 {
		t.Fatal("publication without credit accepted", result.Code)
	}
	for i := range f.c.Packages {
		f.c.Packages[i].Author = "admin"
	}
	if result := f.publish(t, f.signed(t)); result.Code != 201 {
		t.Fatal(result.Code, result.Body.String())
	}
}
