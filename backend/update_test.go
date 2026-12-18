package main

import (
	"archive/zip"
	"os"
	"path/filepath"
	"testing"
)

func TestNewer(t *testing.T) {
	cases := []struct {
		a, b string
		want bool
	}{
		{"0.99.0-beta.4", "0.99.0-beta.3", true},
		{"0.99.0-beta.10", "0.99.0-beta.9", true},
		{"0.99.0", "0.99.0-beta.9", true},
		{"0.99.0-beta.9", "0.99.0", false},
		{"1.0.0", "0.99.0", true},
		{"0.99.0-beta.3", "0.99.0-beta.3+5c2eb76", false},
		{"0.99.0-beta.3", "dev", true},
		{"0.99.0", "0.99.0", false},
		{"v1.2.3", "1.2.2", true},
	}
	for _, c := range cases {
		if got := newer(c.a, c.b); got != c.want {
			t.Errorf("newer(%q, %q) = %v, want %v", c.a, c.b, got, c.want)
		}
	}
}

func TestLatestReleaseSkipsBetasUnlessWanted(t *testing.T) {
	zipFor := func(v string) []releaseAsset { return []releaseAsset{{Name: "HNink-" + v + ".zip"}} }
	releases := []release{
		{Tag: "v0.99.0-beta.4", Prerelease: true, Assets: zipFor("0.99.0-beta.4")},
		{Tag: "v0.98.0", Assets: zipFor("0.98.0")},
		{Tag: "v1.0.0", Draft: true, Assets: zipFor("1.0.0")},
		{Tag: "v0.97.0", Assets: nil},
	}
	if got, ok := latestRelease(releases, false); !ok || got.version != "0.98.0" {
		t.Fatalf("without betas got %q %v, want 0.98.0", got.version, ok)
	}
	if got, ok := latestRelease(releases, true); !ok || got.version != "0.99.0-beta.4" {
		t.Fatalf("with betas got %q %v, want 0.99.0-beta.4", got.version, ok)
	}
	if _, ok := latestRelease(releases[:1], false); ok {
		t.Fatal("a lone beta must not count as an update when betas are off")
	}
}

func TestUnpackAppTakesOnlyTheAppFolder(t *testing.T) {
	dir := t.TempDir()
	archive := filepath.Join(dir, "u.zip")
	f, err := os.Create(archive)
	if err != nil {
		t.Fatal(err)
	}
	zw := zip.NewWriter(f)
	for _, name := range []string{"Kindle/hnink/launch.sh", "Kindle/hnink/hnink-data", "Kindle/hnink/hnink-ui-armhf",
		"Kindle/hnink/hnink-ui-armel", "Kindle/hnink/cover.jpg", "Kindle/documents/HNink.sh"} {
		w, _ := zw.Create(name)
		w.Write([]byte(name))
	}
	zw.Close()
	f.Close()
	dest := filepath.Join(dir, "hnink.new")
	if err := unpackApp(archive, dest); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(dest, "cover.jpg")); err != nil {
		t.Fatal("app file missing:", err)
	}
	if _, err := os.Stat(filepath.Join(dest, "..", "documents")); err == nil {
		t.Fatal("unpacked a file from outside the app folder")
	}
}

func TestUnpackAppRefusesIncompleteDownload(t *testing.T) {
	dir := t.TempDir()
	archive := filepath.Join(dir, "u.zip")
	f, _ := os.Create(archive)
	zw := zip.NewWriter(f)
	w, _ := zw.Create("Kindle/hnink/launch.sh")
	w.Write([]byte("#!/bin/sh"))
	zw.Close()
	f.Close()
	if err := unpackApp(archive, filepath.Join(dir, "hnink.new")); err == nil {
		t.Fatal("accepted a download without the app binaries")
	}
}
