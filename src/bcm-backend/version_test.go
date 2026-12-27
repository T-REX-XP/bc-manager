package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

func TestBuildNumberComparison(t *testing.T) {
	for _, test := range []struct {
		left, right string
		want        int
	}{
		{"2026.10.31.10", "2026.10.31.9", 1},
		{"2026.10.31.2", "2026.10.31.10", -1},
		{"2026.11.1.0", "2026.10.31.999999999", 1},
		{"1.2.3", "1.2.3.0", 0},
		{"v1.2.3.1", "1.2.3", 1},
		{"1.2.3.01", "1.2.3.1", 0},
	} {
		if got := compareVersions(test.left, test.right); got != test.want {
			t.Errorf("compare(%q, %q) = %d, want %d", test.left, test.right, got, test.want)
		}
	}
}

func changePackageBuild(f *fixture, index int, version, content string) {
	p := &f.c.Packages[index]
	f.files[p.Name] = []byte(content)
	sum := sha256.Sum256(f.files[p.Name])
	p.SHA256 = hex.EncodeToString(sum[:])
	p.Size = int64(len(f.files[p.Name]))
	p.Version = version
	p.URL = f.app.origin + "/packages/" + fileName(*p)
}

func TestSameDayPackageBuildsAreImmutableAndPersist(t *testing.T) {
	f := setup(t)
	f.c.Packages[0].Version = "2026.10.31.9"
	old := f.c.Packages[0]
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	f.c.Sequence = 2
	changePackageBuild(f, 0, "2026.10.31.10", "new same-day build")
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	var list struct {
		Packages []Package `json:"packages"`
	}
	if err := json.Unmarshal(request(f.app, "/api/v1/packages").Body.Bytes(), &list); err != nil {
		t.Fatal(err)
	}
	if list.Packages[0].Version != "2026.10.31.10" || list.Packages[1].Version != "1.0.0.1" {
		t.Fatal("full per-package build numbers were lost")
	}
	f.c.Sequence = 3
	for _, version := range []string{"2026.10.31.2", "2026.10.31.10", "2026.10.31.010"} {
		changePackageBuild(f, 0, version, "conflicting bytes")
		if r := f.publish(t, f.signed(t)); r.Code != 409 {
			t.Fatalf("invalid build accepted: %s: %d", version, r.Code)
		}
	}
	changePackageBuild(f, 0, "2026.10.31.11", "another same-day build")
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	restarted, err := newServer(f.app.data, f.app.origin, f.keyPath, testPublisherToken)
	if err != nil {
		t.Fatal(err)
	}
	if restarted.current.Load().Catalog.Packages[0].Version != "2026.10.31.11" {
		t.Fatal("build lost on restart")
	}
	if request(restarted, "/packages/"+fileName(old)).Code != 200 {
		t.Fatal("previous build download removed")
	}
}

func TestNewPackageVersionsRequireBuild(t *testing.T) {
	f := setup(t)
	f.c.Packages[0].Version = "2026.10.31"
	if r := f.publish(t, f.signed(t)); r.Code != 400 {
		t.Fatal(r.Code, r.Body.String())
	}
	if f.app.current.Load() != nil {
		t.Fatal("invalid release activated")
	}
}

func TestLegacyCatalogCanBeLoadedAndRetainedWithNewBuilds(t *testing.T) {
	f := setup(t)
	f.c.Packages[0].Version = "2026.10.31"
	f.c.Packages[1].Version = "1.0.0"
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
		t.Fatal("legacy catalog unreadable")
	}
	if r := f.publish(t, legacy); r.Code != 200 {
		t.Fatal("legacy exact retry failed", r.Code, r.Body.String())
	}
	f.c.Sequence = 2
	changePackageBuild(f, 0, "2026.10.31.1", "first explicit build")
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
	f.c.Sequence = 3
	f.c.Packages[1].Version = "1.0.1"
	if r := f.publish(t, f.signed(t)); r.Code != 400 {
		t.Fatal("new three-part version accepted", r.Code, r.Body.String())
	}
	f.c.Packages[1].Version = "1.0.1.1"
	if r := f.publish(t, f.signed(t)); r.Code != 201 {
		t.Fatal(r.Code, r.Body.String())
	}
}
