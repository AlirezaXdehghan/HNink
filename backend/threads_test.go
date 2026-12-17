package main

import (
	"bytes"
	"context"
	"encoding/base64"
	"io"
	"net/http"
	"strings"
	"sync"
	"testing"
	"time"
)

const searchTree = `{"id":1,"author":"op","title":"Story","children":[
	{"id":2,"author":"a","text":"first <a href=\"https://example.org/\">x</a>","created_at_i":10,"children":[
		{"id":4,"author":"b","text":"older","created_at_i":11,"children":[]},
		{"id":5,"author":"c","text":"better","created_at_i":12,"children":[
			{"id":6,"author":"d","text":"three","created_at_i":13,"children":[
				{"id":7,"author":"e","text":"four","created_at_i":14,"children":[
					{"id":8,"author":"f","text":"five","created_at_i":15,"children":[]}]}]}]}]},
	{"id":3,"author":"g","text":"second","created_at_i":16,"children":[]}]}`

func searchApp(t *testing.T, fixtures fixtureTransport) (app, *countingTransport) {
	counts := &countingTransport{fixtures, map[string]int{}, sync.Mutex{}}
	return app{dir: t.TempDir(), api: apiBase, search: searchBase, client: &http.Client{Transport: counts}}, counts
}

func order(t *testing.T, frame string, words ...string) {
	t.Helper()
	at := 0
	for _, word := range words {
		next := strings.Index(frame[at:], base64.StdEncoding.EncodeToString([]byte(word)))
		if next < 0 {
			t.Fatalf("%q is missing or out of order in %s", word, frame)
		}
		at += next
	}
}

func TestDiscussionLoadsInOneRequest(t *testing.T) {
	a, counts := searchApp(t, fixtureTransport{
		"/api/v1/items/1": searchTree,
		"/v0/item/1.json": `{"id":1,"title":"Story","descendants":8,"kids":[3,2,9]}`,
		"/v0/item/2.json": `{"id":2,"by":"a","text":"first <a href=\"https://example.org/\">x</a>","kids":[5,4]}`,
		"/v0/item/9.json": `{"id":9,"by":"h","text":"not indexed yet"}`,
	})
	ctx := context.Background()
	var out bytes.Buffer
	if err := a.discussion(ctx, &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	// Ranked by Hacker News at the top level and below it, not by age.
	if strings.Count(out.String(), "\n.\n") != 1 {
		t.Fatalf("expected one finished frame: %s", out.String())
	}
	order(t, out.String(), "second", "first x", "better", "three", "older", "not indexed yet")
	for path, hits := range map[string]int{"/api/v1/items/1": 1, "/v0/item/1.json": 1, "/v0/item/2.json": 1,
		"/v0/item/9.json": 1, "/v0/item/3.json": 0, "/v0/item/4.json": 0, "/v0/item/5.json": 0} {
		if counts.hits[path] != hits {
			t.Fatalf("%s requested %d times, want %d", path, counts.hits[path], hits)
		}
	}
	// Reopening it, and opening a deep reply, use no network.
	counts.hits = map[string]int{}
	out.Reset()
	if err := a.discussion(ctx, &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if err := a.discussion(ctx, &out, 6, 1, false); err != nil {
		t.Fatal(err)
	}
	order(t, out.String(), "second", "four", "five")
	if len(counts.hits) != 0 {
		t.Fatalf("a cached discussion used the network: %v", counts.hits)
	}
}

func TestRefreshKeepsRankingAndIgnoresAge(t *testing.T) {
	a, counts := searchApp(t, fixtureTransport{
		"/api/v1/items/1": searchTree,
		"/v0/item/1.json": `{"id":1,"title":"Story","descendants":7,"kids":[2,3]}`,
		"/v0/item/2.json": `{"id":2,"by":"a","text":"first <a href=\"https://example.org/\">x</a>","kids":[5,4]}`,
	})
	ctx := context.Background()
	if err := a.discussion(ctx, io.Discard, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	old := time.Now().Add(-2 * time.Hour)
	story, _ := a.getItem(1)
	story.Fetched = old
	write(a.path("items", "1"), story)
	write(a.path("discussion", "1"), discussionMark{old, old, 7, []int{2, 3}})
	counts.hits = map[string]int{}
	var out bytes.Buffer
	if err := a.discussion(ctx, &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	order(t, out.String(), "better", "older")
	if counts.hits["/v0/item/2.json"] != 0 || counts.hits["/api/v1/items/1"] != 1 {
		t.Fatalf("known ranking was fetched again: %v", counts.hits)
	}
	if strings.Count(out.String(), "\n.\n") != 1 {
		t.Fatal("an unchanged discussion was offered as an update")
	}
}

func TestDiscussionFallsBackToOfficialAPI(t *testing.T) {
	a, _ := searchApp(t, fixtureTransport{
		"/v0/item/1.json": `{"id":1,"title":"Story","descendants":1,"kids":[2]}`,
		"/v0/item/2.json": `{"id":2,"by":"a","text":"from the official API"}`,
	})
	var out bytes.Buffer
	if err := a.discussion(context.Background(), &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	order(t, out.String(), "from the official API")
}

func TestPrefetchMakesDiscussionsOffline(t *testing.T) {
	a, counts := searchApp(t, fixtureTransport{
		"/api/v1/items/1": searchTree,
		"/v0/item/1.json": `{"id":1,"title":"Story","descendants":7,"kids":[2,3]}`,
		"/v0/item/2.json": `{"id":2,"by":"a","text":"first <a href=\"https://example.org/\">x</a>","kids":[5,4]}`,
	})
	write(a.path("feeds", "top"), snapshot{[]int{1}, time.Now()})
	ctx := context.Background()
	a.prefetch(ctx, "top", 1, 6, func() bool { return false })
	if len(counts.hits) > 1 {
		t.Fatalf("prefetch continued after HNink closed: %v", counts.hits)
	}
	a.prefetch(ctx, "top", 1, 6, func() bool { return true })
	if _, read := load[bool](a.path("read", "1")); read {
		t.Fatal("downloading ahead marked the story as read")
	}
	counts.hits = map[string]int{}
	a.prefetch(ctx, "top", 1, 6, func() bool { return true })
	a.client.Transport = fixtureTransport{}
	var out bytes.Buffer
	if err := a.discussion(ctx, &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	order(t, out.String(), "first x", "better", "older", "second")
	if len(counts.hits) != 0 {
		t.Fatalf("prefetch repeated finished work: %v", counts.hits)
	}
}
