package main

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"io/fs"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

const (
	pruneEvery   = 24 * time.Hour
	pruneMaxAge  = 30 * 24 * time.Hour
	pruneTempAge = 24 * time.Hour
	// Discussions are the largest files and most are downloaded ahead, never opened.
	pruneThreadAge = 7 * 24 * time.Hour
)

var pruneGroups = []string{"items", "articles", "read", "discussion", "threads", "failed"}

func jsonID(name string) (int, bool) {
	stem, ok := strings.CutSuffix(name, ".json")
	id, err := strconv.Atoi(stem)
	return id, ok && err == nil && id > 0
}

// readDir lists a directory; a missing one is empty, any other failure is an error.
func readDir(dir string) ([]os.DirEntry, error) {
	entries, err := os.ReadDir(dir)
	if errors.Is(err, fs.ErrNotExist) {
		return nil, nil
	}
	return entries, err
}

// loadStrict is load, except a file that exists but cannot be read or decoded is an error.
func loadStrict[T any](path string) (data T, found bool, err error) {
	f, err := os.Open(path)
	if errors.Is(err, fs.ErrNotExist) {
		return data, false, nil
	}
	if err != nil {
		return data, false, err
	}
	defer f.Close()
	if err = json.NewDecoder(io.LimitReader(f, 1<<20)).Decode(&data); err != nil {
		return data, false, err
	}
	return data, true, nil
}

type keepSets struct {
	items   map[int]bool // everything protected in items/
	stories map[int]bool // saved and feed story ids, protected in read/
	saved   map[int]bool // saved ids, protected in articles/, discussion/ and threads/
}

// pruneKeep decides what must survive; any doubt aborts the prune with an error.
func (a app) pruneKeep(ctx context.Context) (keepSets, error) {
	keep := keepSets{map[int]bool{}, map[int]bool{}, map[int]bool{}}
	entries, err := readDir(filepath.Join(a.dir, "saved"))
	if err != nil {
		return keep, err
	}
	for _, entry := range entries {
		if id, ok := jsonID(entry.Name()); ok {
			keep.saved[id], keep.stories[id] = true, true
		}
	}
	entries, err = readDir(filepath.Join(a.dir, "feeds"))
	if err != nil {
		return keep, err
	}
	for _, entry := range entries {
		if name, ok := strings.CutSuffix(entry.Name(), ".json"); ok && entry.Type().IsRegular() {
			snap, _, err := loadStrict[snapshot](a.path("feeds", name))
			if err != nil {
				return keep, err
			}
			for _, id := range snap.IDs {
				keep.items[id], keep.stories[id] = true, true
			}
		}
	}
	visited := map[int]bool{}
	var walk func(id int) error
	walk = func(id int) error {
		if visited[id] {
			return nil
		}
		visited[id] = true
		keep.items[id] = true
		i, _, err := loadStrict[item](a.path("items", strconv.Itoa(id)))
		for _, kid := range i.Kids {
			if err == nil && ctx.Err() == nil {
				err = walk(kid)
			}
		}
		return err
	}
	for id := range keep.saved {
		if err := walk(id); err != nil {
			return keep, err
		}
	}
	return keep, ctx.Err()
}

func (a app) prune(ctx context.Context) error {
	marker := filepath.Join(a.dir, "prune-last")
	if info, err := os.Stat(marker); err == nil && time.Since(info.ModTime()) < pruneEvery {
		return nil
	}
	// Stamped before scanning so a run that hits its deadline is not repeated on every launch.
	_ = os.WriteFile(marker, nil, 0644)
	keep, err := a.pruneKeep(ctx)
	if err != nil {
		return err
	}
	for _, group := range pruneGroups {
		protected := map[int]bool{}
		switch group {
		case "items":
			protected = keep.items
		case "read":
			protected = keep.stories
		case "articles", "discussion", "threads":
			protected = keep.saved
		}
		a.pruneGroup(ctx, group, protected)
	}
	return nil
}

func (a app) pruneGroup(ctx context.Context, group string, keep map[int]bool) {
	dir := filepath.Join(a.dir, group)
	entries, _ := os.ReadDir(dir)
	maxAge := pruneMaxAge
	if group == "threads" {
		maxAge = pruneThreadAge
	}
	for _, entry := range entries {
		if ctx.Err() != nil {
			return
		}
		name := entry.Name()
		if !entry.Type().IsRegular() || name != filepath.Base(name) {
			continue
		}
		info, err := entry.Info()
		if err != nil {
			continue
		}
		since := time.Since(info.ModTime())
		if strings.HasPrefix(name, ".hnink-") {
			if since > pruneTempAge {
				_ = os.Remove(filepath.Join(dir, name))
			}
			continue
		}
		id, numbered := jsonID(name)
		if strings.HasSuffix(name, ".json") && since > maxAge && !(numbered && keep[id]) {
			_ = os.Remove(filepath.Join(dir, name))
		}
	}
}
