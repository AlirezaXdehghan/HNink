package main

import (
	"archive/zip"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

// Updates come from the project's GitHub releases. Only the app folder (Kindle/hnink in the
// release zip) is replaced; settings, sign-in and cache live elsewhere and are never touched.

const releasesURL = "https://api.github.com/repos/AlirezaXdehghan/HNink/releases?per_page=20"

type releaseAsset struct {
	Name   string `json:"name"`
	URL    string `json:"browser_download_url"`
	Size   int64  `json:"size"`
	Digest string `json:"digest"`
}

type release struct {
	Tag        string         `json:"tag_name"`
	Draft      bool           `json:"draft"`
	Prerelease bool           `json:"prerelease"`
	Assets     []releaseAsset `json:"assets"`
}

type found struct {
	version string
	asset   releaseAsset
}

// semver splits "0.99.0-beta.3+abc" into its numbers and pre-release parts. ok is false for
// anything that isn't a version, such as "dev".
func semver(v string) (core [3]int, pre []string, ok bool) {
	v = strings.TrimPrefix(v, "v")
	if i := strings.IndexByte(v, '+'); i >= 0 {
		v = v[:i]
	}
	numbers, suffix, hasPre := strings.Cut(v, "-")
	parts := strings.Split(numbers, ".")
	if len(parts) != 3 {
		return core, nil, false
	}
	for i, p := range parts {
		n, err := strconv.Atoi(p)
		if err != nil || n < 0 {
			return core, nil, false
		}
		core[i] = n
	}
	if hasPre {
		pre = strings.Split(suffix, ".")
	}
	return core, pre, true
}

// newer reports whether version a comes after b, by semantic-versioning rules:
// 1.0.0-beta.2 < 1.0.0-beta.10 < 1.0.0.
func newer(a, b string) bool {
	ac, ap, aok := semver(a)
	bc, bp, bok := semver(b)
	if !aok {
		return false
	}
	if !bok {
		return true
	}
	for i := range ac {
		if ac[i] != bc[i] {
			return ac[i] > bc[i]
		}
	}
	if len(ap) == 0 || len(bp) == 0 {
		return len(ap) == 0 && len(bp) > 0
	}
	for i := 0; i < len(ap) && i < len(bp); i++ {
		an, aerr := strconv.Atoi(ap[i])
		bn, berr := strconv.Atoi(bp[i])
		switch {
		case aerr == nil && berr == nil:
			if an != bn {
				return an > bn
			}
		case aerr == nil:
			return false
		case berr == nil:
			return true
		case ap[i] != bp[i]:
			return ap[i] > bp[i]
		}
	}
	return len(ap) > len(bp)
}

// latestRelease picks the newest installable release, skipping betas unless they're wanted.
func latestRelease(releases []release, betas bool) (found, bool) {
	var best found
	have := false
	for _, r := range releases {
		version := strings.TrimPrefix(r.Tag, "v")
		_, pre, ok := semver(version)
		if r.Draft || !ok || ((r.Prerelease || len(pre) > 0) && !betas) {
			continue
		}
		for _, asset := range r.Assets {
			if asset.Name == "HNink-"+version+".zip" && (!have || newer(version, best.version)) {
				best, have = found{version, asset}, true
			}
		}
	}
	return best, have
}

func fetchReleases(ctx context.Context, client *http.Client) ([]release, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, releasesURL, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Accept", "application/vnd.github+json")
	req.Header.Set("User-Agent", "HNink/"+version)
	resp, err := client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("GitHub answered %s", resp.Status)
	}
	var releases []release
	err = json.NewDecoder(io.LimitReader(resp.Body, 4<<20)).Decode(&releases)
	return releases, err
}

func appDir() (string, error) {
	exe, err := os.Executable()
	if err != nil {
		return "", err
	}
	if resolved, err := filepath.EvalSymlinks(exe); err == nil {
		exe = resolved
	}
	return filepath.Dir(exe), nil
}

// installedByKPM: KPM unpacks its package with a manifest.json beside the app. KPM keeps its
// own record of the version, so updates go through KPM there.
func installedByKPM(dir string) bool {
	_, err := os.Stat(filepath.Join(dir, "manifest.json"))
	return err == nil
}

func megabytes(size int64) string {
	return strconv.FormatFloat(float64(size)/(1<<20), 'f', 1, 64) + " MB"
}

// runUpdate answers "update-check BETAS" and "update-install BETAS". Each line it prints is
// a record: update VERSION SIZE, current, kpm, progress PERCENT, installed VERSION, error TEXT.
func runUpdate(ctx context.Context, w io.Writer, args []string) error {
	if len(args) != 2 {
		return errors.New("usage: update-check|update-install 0|1")
	}
	betas := args[1] == "1"
	client := &http.Client{Timeout: 20 * time.Second}
	releases, err := fetchReleases(ctx, client)
	if err != nil {
		record(w, "error", "Couldn’t reach GitHub. Check Wi-Fi and try again.")
		return nil
	}
	best, ok := latestRelease(releases, betas)
	if !ok || !newer(best.version, version) {
		record(w, "current")
		return nil
	}
	dir, err := appDir()
	if err != nil {
		return err
	}
	if installedByKPM(dir) {
		record(w, "kpm", best.version)
		return nil
	}
	if args[0] == "update-check" {
		record(w, "update", best.version, megabytes(best.asset.Size))
		return nil
	}
	if err := install(ctx, w, dir, best); err != nil {
		record(w, "error", "Update failed: "+err.Error()+". The current version is unchanged.")
		return nil
	}
	record(w, "installed", best.version)
	return nil
}

func install(ctx context.Context, w io.Writer, dir string, best found) error {
	parent := filepath.Dir(dir)
	archive := filepath.Join(parent, ".hnink-update.zip")
	defer os.Remove(archive)
	if err := download(ctx, w, best.asset, archive); err != nil {
		return err
	}
	staging := dir + ".new"
	os.RemoveAll(staging)
	if err := unpackApp(archive, staging); err != nil {
		os.RemoveAll(staging)
		return err
	}
	// Two renames: at every moment one complete app folder sits at dir, or can be put back.
	old := dir + ".old"
	os.RemoveAll(old)
	if err := os.Rename(dir, old); err != nil {
		os.RemoveAll(staging)
		return err
	}
	if err := os.Rename(staging, dir); err != nil {
		os.Rename(old, dir)
		return err
	}
	return nil
}

func download(ctx context.Context, w io.Writer, asset releaseAsset, path string) error {
	// No overall timeout: a slow Kindle connection may need minutes. The context still bounds it.
	client := &http.Client{}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, asset.URL, nil)
	if err != nil {
		return err
	}
	req.Header.Set("User-Agent", "HNink/"+version)
	resp, err := client.Do(req)
	if err != nil {
		return errors.New("download interrupted")
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("download refused (%s)", resp.Status)
	}
	file, err := os.Create(path)
	if err != nil {
		return err
	}
	hash := sha256.New()
	var got int64
	last := -1
	buffer := make([]byte, 64<<10)
	for {
		n, readErr := resp.Body.Read(buffer)
		if n > 0 {
			if _, err := file.Write(buffer[:n]); err != nil {
				file.Close()
				return err
			}
			hash.Write(buffer[:n])
			got += int64(n)
			if asset.Size > 0 {
				if percent := int(got * 100 / asset.Size); percent/5 != last/5 {
					last = percent
					record(w, "progress", num(percent))
				}
			}
		}
		if readErr == io.EOF {
			break
		}
		if readErr != nil {
			file.Close()
			return errors.New("download interrupted")
		}
	}
	if err := file.Close(); err != nil {
		return err
	}
	if asset.Size > 0 && got != asset.Size {
		return errors.New("download incomplete")
	}
	if want, ok := strings.CutPrefix(asset.Digest, "sha256:"); ok && want != hex.EncodeToString(hash.Sum(nil)) {
		return errors.New("download damaged")
	}
	return nil
}

// unpackApp writes the zip's Kindle/hnink/ folder to dest. Reading checks every file's CRC.
func unpackApp(archive, dest string) error {
	reader, err := zip.OpenReader(archive)
	if err != nil {
		return errors.New("download damaged")
	}
	defer reader.Close()
	const prefix = "Kindle/hnink/"
	for _, entry := range reader.File {
		name, ok := strings.CutPrefix(entry.Name, prefix)
		if !ok || name == "" {
			continue
		}
		target := filepath.Join(dest, filepath.FromSlash(name))
		if !strings.HasPrefix(target, dest+string(filepath.Separator)) {
			return errors.New("bad file name in the download")
		}
		if entry.FileInfo().IsDir() {
			if err := os.MkdirAll(target, 0o755); err != nil {
				return err
			}
			continue
		}
		if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
			return err
		}
		if err := writeEntry(entry, target); err != nil {
			return err
		}
	}
	for _, need := range []string{"launch.sh", "hnink-data", "hnink-ui-armhf", "hnink-ui-armel"} {
		if _, err := os.Stat(filepath.Join(dest, need)); err != nil {
			return errors.New("the download is missing " + need)
		}
	}
	return nil
}

func writeEntry(entry *zip.File, target string) error {
	in, err := entry.Open()
	if err != nil {
		return err
	}
	defer in.Close()
	mode := os.FileMode(0o644)
	if entry.Mode()&0o111 != 0 || strings.HasSuffix(target, ".sh") || strings.HasPrefix(filepath.Base(target), "hnink-") {
		mode = 0o755
	}
	out, err := os.OpenFile(target, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, mode)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		out.Close()
		return errors.New("download damaged")
	}
	return out.Close()
}
