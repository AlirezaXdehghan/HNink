package main

import (
	"bytes"
	"context"
	"encoding/base64"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

type fixtureTransport map[string]string

func (fixtures fixtureTransport) RoundTrip(request *http.Request) (*http.Response, error) {
	data, ok := fixtures[request.URL.Path]
	if !ok {
		return nil, errors.New("offline")
	}
	return &http.Response{StatusCode: 200, Body: io.NopCloser(strings.NewReader(data))}, nil
}

func TestRefreshPagingAndOfflineCache(t *testing.T) {
	ctx := context.Background()
	fixtures := fixtureTransport{"/v0/topstories.json": "[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15]"}
	for id := 1; id <= 15; id++ {
		fixtures[fmt.Sprintf("/v0/item/%d.json", id)] = fmt.Sprintf(
			`{"id":%d,"title":"Story %d &amp; notes","by":"alice","score":7,"kids":[50],"url":"https://example.org/story"}`, id, id)
	}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: fixtures}}
	var output bytes.Buffer
	command := func(args ...string) string {
		t.Helper()
		output.Reset()
		if err := run(ctx, a, &output, args); err != nil {
			t.Fatalf("%v: %v", args, err)
		}
		return output.String()
	}
	command("sync", "top", "1", "6")
	if _, ok := a.getItem(12); !ok {
		t.Fatal("second page was not prefetched")
	}
	if _, ok := a.getItem(13); ok {
		t.Fatal("opening the feed fetched beyond the next page")
	}
	command("hydrate", "top", "3", "6")
	if _, ok := a.getItem(13); !ok {
		t.Fatal("third page did not hydrate")
	}
	command("bookmark", "13")
	command("read", "13")
	delete(fixtures, "/v0/topstories.json")
	if err := run(ctx, a, &output, []string{"sync", "top"}); err == nil {
		t.Fatal("offline refresh should report failure")
	}
	if got := command("view", "top", "3", "6"); strings.Count(got, "\nrow\t") != 3 {
		t.Fatalf("offline feed lost page: %s", got)
	}
	if got := command("view", "top", "1", "14"); strings.Count(got, "\nrow\t") != 14 {
		t.Fatalf("feed ignored a page size above 12: %s", got)
	}
	if got := command("view", "saved"); strings.Count(got, "\nrow\t") != 1 {
		t.Fatalf("bookmark missing offline: %s", got)
	}
	if got, _ := a.getItem(1); got.Title != "Story 1 & notes" {
		t.Fatalf("HTML title decoded incorrectly: %s", got.Title)
	}
}

func TestCommentRepliesAndJobs(t *testing.T) {
	text := strings.Repeat("Keep this sentence. ", 30) + "The final line."
	fixtures := fixtureTransport{
		"/v0/jobstories.json": "[100]",
		"/v0/item/100.json":   `{"id":100,"title":"A job","kids":[101]}`,
		"/v0/item/101.json":   `{"id":101,"by":"bob","text":"First<p>Second","kids":[102]}`,
		"/v0/item/102.json":   fmt.Sprintf(`{"id":102,"by":"alice","text":%q,"kids":[103]}`, text),
		"/v0/item/103.json":   `{"id":103,"by":"chris","text":"Third level","kids":[104]}`,
		"/v0/item/104.json":   `{"id":104,"by":"dana","text":"Fourth level"}`,
	}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: fixtures}}
	ctx := context.Background()
	for _, args := range [][]string{{"sync", "jobs"}, {"fetch-comments", "100"}} {
		if err := run(ctx, a, io.Discard, args); err != nil {
			t.Fatalf("%v: %v", args, err)
		}
	}
	if _, ok := a.getItem(102); !ok {
		t.Fatal("inline reply preview was not prefetched")
	}
	if _, ok := a.getItem(104); ok {
		t.Fatal("fetched level four before opening its thread")
	}
	a.client.Transport = fixtureTransport{}
	var output bytes.Buffer
	if err := run(ctx, a, &output, []string{"comments", "101"}); err != nil ||
		!strings.Contains(output.String(), "\ncomment\t") {
		t.Fatalf("cached reply missing: %s / %v", output.String(), err)
	}
	if !strings.Contains(output.String(), "\ncontext\t") {
		t.Fatal("opened thread lost the parent comment")
	}
	output.Reset()
	if err := run(ctx, a, &output, []string{"comments", "100"}); err != nil ||
		strings.Count(output.String(), "\ncomment\t") != 3 ||
		!strings.Contains(output.String(), base64.StdEncoding.EncodeToString([]byte(text))) {
		t.Fatalf("cached feed discussion lost its inline reply: %s / %v", output.String(), err)
	}
	if item, _ := a.getItem(101); item.Text != "First\n\nSecond" {
		t.Fatalf("unexpected paragraph text %q", item.Text)
	}
}

func TestReaderTextAndAnchor(t *testing.T) {
	page, _, pages := pageOf([]int{10, 20, 30, 40, 50}, anchorPage([]int{10, 20, 30, 40, 50}, 40, 1, 2), 2)
	if pages != 3 || len(page) != 2 || page[1] != 40 {
		t.Fatalf("anchor moved: %v out of %d pages", page, pages)
	}
	html := "<body><nav>Navigation</nav><article><p>" + strings.Repeat("Reader &amp; reader. ", 12) +
		"</p><script>Script data</script></article></body>"
	content := articleText(html)
	if content == "" || strings.Contains(content, "Navigation") || strings.Contains(content, "Script data") ||
		!strings.Contains(content, "Reader & reader.") {
		t.Fatalf("bad article extraction: %q", content)
	}
	if _, err := webURL("https://someone@example.com/"); err == nil {
		t.Fatal("accepted credentials in publisher URL")
	}
}

func TestDiscussionStreamsEveryRootAndPreservesLinkTarget(t *testing.T) {
	a := app{dir: t.TempDir(), client: &http.Client{Transport: fixtureTransport{}}}
	var kids []int
	for i := 21; i <= 33; i++ {
		kids = append(kids, i)
		if err := write(a.path("items", num(i)), item{ID: i, Text: "A complete comment."}); err != nil {
			t.Fatal(err)
		}
	}
	if err := write(a.path("items", "20"), item{ID: 20, Title: "Discussion", Kids: kids, Fetched: time.Now()}); err != nil {
		t.Fatal(err)
	}
	var result bytes.Buffer
	if err := a.discussion(context.Background(), &result, 20, 0, false); err != nil {
		t.Fatal(err)
	}
	frames := strings.Split(result.String(), "\n.\n")
	if len(frames) < 2 || strings.Count(frames[0], "\ncomment\t") != 13 {
		t.Fatalf("expected all 13 roots in the first cached frame: %q", frames[0])
	}
	got := commentLinks(`<a href="https://example.org/story?x=1&amp;y=2">example.org/...</a> <a href='javascript:alert(1)'>bad</a> <a href="item?id=42">HN</a>`)
	if len(got) != 2 || got[0] != "https://example.org/story?x=1&y=2" || got[1] != "https://news.ycombinator.com/item?id=42" {
		t.Fatalf("incorrect comment link destinations: %v", got)
	}
}

type countingTransport struct {
	fixtureTransport
	hits map[string]int
	mu   sync.Mutex
}

func (c *countingTransport) RoundTrip(request *http.Request) (*http.Response, error) {
	c.mu.Lock()
	c.hits[request.URL.Path]++
	c.mu.Unlock()
	return c.fixtureTransport.RoundTrip(request)
}

func TestDiscussionRefreshesCachedComments(t *testing.T) {
	old := time.Now().Add(-time.Hour)
	fixtures := fixtureTransport{
		"/v0/item/1.json": `{"id":1,"title":"Story","descendants":3,"kids":[2]}`,
		"/v0/item/2.json": `{"id":2,"by":"a","text":"top","kids":[3]}`,
		"/v0/item/3.json": `{"id":3,"by":"b","text":"reply","kids":[4]}`,
		"/v0/item/4.json": `{"id":4,"by":"c","text":"new deep reply"}`,
	}
	counts := &countingTransport{fixtures, map[string]int{}, sync.Mutex{}}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: counts}}
	for id, kids := range map[int][]int{1: {2}, 2: {3}, 3: nil} {
		write(a.path("items", num(id)), item{ID: id, Title: map[bool]string{true: "Story"}[id == 1], Text: "old", Kids: kids, Fetched: old})
	}
	ctx := context.Background()
	var out bytes.Buffer
	if err := a.discussion(ctx, &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if got, _ := a.withThread(1).getItem(3); got.Text != "reply" || len(got.Kids) != 1 {
		t.Fatalf("depth-two comment was not refetched: %+v", got)
	}
	if _, ok := a.withThread(1).getItem(4); !ok {
		t.Fatal("new reply at depth three was not fetched")
	}
	mark, ok := load[discussionMark](a.path("discussion", "1"))
	if !ok || mark.Descendants != 3 || len(mark.Kids) != 1 {
		t.Fatalf("bad marker %+v", mark)
	}
	// Unchanged story with an old marker: children come from the cache.
	mark.Checked = old
	write(a.path("discussion", "1"), mark)
	counts.hits = map[string]int{}
	write(a.path("items", "1"), func() item { i, _ := a.getItem(1); i.Fetched = old; return i }())
	if err := a.discussion(ctx, io.Discard, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if counts.hits["/v0/item/1.json"] != 1 || counts.hits["/v0/item/2.json"] != 0 || counts.hits["/v0/item/3.json"] != 0 {
		t.Fatalf("unchanged story refetched its comments: %v", counts.hits)
	}
	// A changed comment count refetches again.
	write(a.path("discussion", "1"), discussionMark{Checked: old, Full: time.Now(), Descendants: 2, Kids: []int{2}})
	thread := a.withThread(1)
	thread.saveItem(item{ID: 2, Text: "old", Kids: []int{3}, Fetched: old})
	if err := thread.saveThread(); err != nil {
		t.Fatal(err)
	}
	counts.hits = map[string]int{}
	if err := a.discussion(ctx, io.Discard, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if counts.hits["/v0/item/2.json"] != 1 {
		t.Fatalf("changed story did not refetch comments: %v", counts.hits)
	}
	// An unreadable legacy marker just means not fresh.
	os.WriteFile(a.path("discussion", "1"), []byte(`"2020-01-01T00:00:00Z"`), 0644)
	if err := a.discussion(ctx, io.Discard, 1, 0, false); err != nil {
		t.Fatal(err)
	}
}

func TestHydrateRefetchesItemsOlderThanSync(t *testing.T) {
	fixtures := fixtureTransport{
		"/v0/item/1.json": `{"id":1,"title":"One","score":99}`,
		"/v0/item/2.json": `{"id":2,"title":"Two","score":99}`,
	}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: fixtures}}
	now := time.Now()
	write(a.path("feeds", "top"), snapshot{IDs: []int{1, 2}, Updated: now})
	write(a.path("items", "1"), item{ID: 1, Title: "One", Score: 1, Fetched: now.Add(-10 * time.Minute)})
	write(a.path("items", "2"), item{ID: 2, Title: "Two", Score: 1, Fetched: now.Add(-30 * time.Second)})
	if err := a.hydrate(context.Background(), "top", 1, 6); err != nil {
		t.Fatal(err)
	}
	if i, _ := a.getItem(1); i.Score != 99 {
		t.Fatal("item older than the sync was not refreshed")
	}
	if i, _ := a.getItem(2); i.Score != 1 {
		t.Fatal("item fetched with the sync was refetched")
	}
	write(a.path("saved", "1"), time.Now())
	write(a.path("items", "1"), item{ID: 1, Title: "One", Score: 1})
	if err := a.hydrate(context.Background(), "saved", 1, 6); err != nil {
		t.Fatal(err)
	}
	if i, _ := a.getItem(1); i.Score != 1 {
		t.Fatal("saved feed should keep cached items")
	}
}

func TestPlainKeepsCodeIndentation(t *testing.T) {
	got := plain("Intro   text<p><pre><code>def f():\n    if x:\n\treturn 1\n\n    &lt;script&gt;\n</code></pre><p>After  text")
	want := "Intro text\n\ndef f():\n    if x:\n\treturn 1\n\n    <script>\n\nAfter text"
	if got != want {
		t.Fatalf("got %q want %q", got, want)
	}
	if plain("a  \t b<p>c\x01d &lt;b&gt;") != "a b\n\ncd <b>" {
		t.Fatal("prose handling changed")
	}
}

func TestOfflineAndPrune(t *testing.T) {
	fixtures := fixtureTransport{
		"/v0/item/1.json": `{"id":1,"title":"Story","kids":[2]}`,
		"/v0/item/2.json": `{"id":2,"text":"hi","kids":[3]}`,
		"/v0/item/3.json": `{"id":3,"text":"deep"}`,
	}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: fixtures}}
	ctx := context.Background()
	if err := run(ctx, a, io.Discard, []string{"offline", "1"}); err != nil {
		t.Fatal(err)
	}
	if _, ok := a.withThread(1).getItem(3); !ok {
		t.Fatal("offline did not fetch the comment tree")
	}
	if err := run(ctx, a, io.Discard, []string{"offline", "99"}); err == nil {
		t.Fatal("missing story should fail")
	}

	old := time.Now().Add(-45 * 24 * time.Hour)
	touch := func(group, name string, at time.Time) string {
		path := filepath.Join(a.dir, group, name)
		os.MkdirAll(filepath.Dir(path), 0755)
		os.WriteFile(path, []byte("{}"), 0644)
		os.Chtimes(path, at, at)
		return path
	}
	write(a.path("saved", "1"), time.Now())
	write(a.path("feeds", "top"), snapshot{IDs: []int{7}})
	for _, group := range []string{"items", "articles", "discussion"} {
		for _, id := range []string{"1", "2", "3", "7", "8"} {
			if path := filepath.Join(a.dir, group, id+".json"); group == "items" && id == "1" {
				os.Chtimes(path, old, old)
			} else {
				touch(group, id+".json", old)
			}
		}
	}
	os.Chtimes(a.path("threads", "1"), old, old)
	touch("threads", "8.json", time.Now().Add(-8*24*time.Hour))
	touch("threads", "9.json", time.Now().Add(-6*24*time.Hour))
	touch("articles", "about.json", old)
	touch("read", "8.json", old)
	touch("read", "1.json", old)
	touch("read", "7.json", old)
	touch("read", "9.json", time.Now())
	touch("items", ".hnink-old", time.Now().Add(-2*24*time.Hour))
	touch("items", ".hnink-new", time.Now())
	touch(".", "settings.json", old)
	touch("saved", "5.json", old)
	if err := run(ctx, a, io.Discard, []string{"prune"}); err != nil {
		t.Fatal(err)
	}
	exists := func(group, name string) bool {
		_, err := os.Stat(filepath.Join(a.dir, group, name))
		return err == nil
	}
	for _, name := range []string{"1.json", "7.json"} {
		if !exists("items", name) {
			t.Fatalf("items/%s should be kept", name)
		}
	}
	if exists("items", "8.json") || exists("articles", "about.json") || exists("read", "8.json") ||
		exists("items", ".hnink-old") || exists("articles", "2.json") || exists("discussion", "7.json") {
		t.Fatal("stale files were kept")
	}
	if !exists("threads", "1.json") || exists("threads", "8.json") || !exists("threads", "9.json") {
		t.Fatal("discussions were not pruned by age, or a saved one was lost")
	}
	if !exists("articles", "1.json") || !exists("discussion", "1.json") || !exists("read", "9.json") || !exists("read", "1.json") || !exists("read", "7.json") ||
		!exists("items", ".hnink-new") || !exists(".", "settings.json") || !exists("saved", "5.json") {
		t.Fatal("protected or recent files were deleted")
	}
	// A second run within 24h is skipped.
	touch("items", "8.json", old)
	run(ctx, a, io.Discard, []string{"prune"})
	if !exists("items", "8.json") {
		t.Fatal("prune ran twice within a day")
	}
}

func TestPageTextCharsetAndPublisherAgent(t *testing.T) {
	if got := pageText([]byte("caf\xe9 \x93q\x94"), "text/html; charset=ISO-8859-1"); got != "café “q”" {
		t.Fatalf("latin1: %q", got)
	}
	if got := pageText([]byte(`<head><meta http-equiv="Content-Type" content="text/html; charset=windows-1252">x`+"\x80"), ""); !strings.HasSuffix(got, "x€") {
		t.Fatalf("http-equiv: %q", got)
	}
	if got := pageText([]byte(`<meta charset="iso-8859-1">na`+"\xefve"), ""); !strings.HasSuffix(got, "naïve") {
		t.Fatalf("meta charset: %q", got)
	}
	if got := pageText([]byte("ok\xffz"), "text/html; charset=shift_jis"); got != "ok\uFFFDz" {
		t.Fatalf("fallback: %q", got)
	}
	var agent string
	body := "<html><body><article>" + strings.Repeat("Caf\xe9 au lait. ", 20) + "</article></body></html>"
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		agent = r.Header.Get("User-Agent")
		w.Header().Set("Content-Type", "text/html; charset=iso-8859-1")
		io.WriteString(w, body)
	}))
	defer server.Close()
	text, err := fetchPage(context.Background(), server.Client(), server.URL)
	if err != nil || !strings.Contains(text, "Café au lait.") {
		t.Fatalf("%q / %v", text, err)
	}
	if agent != "Mozilla/5.0 (compatible; HNink/"+version+"; +https://github.com/AlirezaXdehghan/HNink)" {
		t.Fatalf("user agent %q", agent)
	}
}

func TestLinkCachesReadableText(t *testing.T) {
	hits := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		hits++
		w.Header().Set("Content-Type", "text/html")
		io.WriteString(w, "<html><body><article>"+strings.Repeat("Linked words. ", 20)+"</article></body></html>")
	}))
	defer server.Close()
	fetch := func(ctx context.Context, address string) (string, error) {
		return fetchPage(ctx, server.Client(), address)
	}
	a := app{dir: t.TempDir()}
	ctx := context.Background()
	if _, err := a.link(ctx, server.URL, true, fetch); err == nil || hits != 0 {
		t.Fatalf("cached-only must fail without network: %v, hits %d", err, hits)
	}
	if _, err := a.link(ctx, "ftp://example.com/x", false, fetch); err == nil {
		t.Fatal("invalid address accepted")
	}
	text, err := a.link(ctx, server.URL, false, fetch)
	if err != nil || !strings.Contains(text, "Linked words.") || hits != 1 {
		t.Fatalf("%q / %v / hits %d", text, err, hits)
	}
	again, err := a.link(ctx, server.URL, true, fetch)
	if err != nil || again != text || hits != 1 {
		t.Fatalf("cache: %q / %v / hits %d", again, err, hits)
	}
	files, _ := filepath.Glob(filepath.Join(a.dir, "articles", "link-????????????????.json"))
	if len(files) != 1 {
		t.Fatalf("cache files %v", files)
	}
	old := time.Now().Add(-31 * 24 * time.Hour)
	os.Chtimes(files[0], old, old)
	a.pruneGroup(ctx, "articles", map[int]bool{})
	if _, err := os.Stat(files[0]); err == nil {
		t.Fatal("old link cache was not pruned")
	}
}

func TestFailedRefetchDoesNotMarkDiscussionLoaded(t *testing.T) {
	old := time.Now().Add(-time.Hour)
	fixtures := fixtureTransport{"/v0/item/1.json": `{"id":1,"title":"Story","descendants":5,"kids":[2]}`}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: fixtures}}
	write(a.path("items", "1"), item{ID: 1, Title: "Story", Descendants: 1, Kids: []int{2}, Fetched: old})
	write(a.path("items", "2"), item{ID: 2, Text: "cached reply", Fetched: old})
	var out bytes.Buffer
	if err := a.discussion(context.Background(), &out, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(out.String(), base64.StdEncoding.EncodeToString([]byte("cached reply"))) {
		t.Fatal("cached comment was not shown")
	}
	if _, ok := load[discussionMark](a.path("discussion", "1")); ok {
		t.Fatal("marker written although a comment could not be refreshed")
	}
}

func TestUnchangedShortcutExpires(t *testing.T) {
	old := time.Now().Add(-time.Hour)
	fixtures := fixtureTransport{
		"/v0/item/1.json": `{"id":1,"title":"Story","descendants":1,"kids":[2]}`,
		"/v0/item/2.json": `{"id":2,"text":"edited"}`,
	}
	counts := &countingTransport{fixtures, map[string]int{}, sync.Mutex{}}
	a := app{dir: t.TempDir(), api: apiBase, client: &http.Client{Transport: counts}}
	setup := func(full time.Time) {
		write(a.path("items", "1"), item{ID: 1, Title: "Story", Descendants: 1, Kids: []int{2}, Fetched: old})
		write(a.path("items", "2"), item{ID: 2, Text: "original", Fetched: old})
		write(a.path("discussion", "1"), discussionMark{Checked: old, Full: full, Descendants: 1, Kids: []int{2}})
		counts.hits = map[string]int{}
	}
	fullAt := time.Now().Add(-10 * time.Minute)
	setup(fullAt)
	if err := a.discussion(context.Background(), io.Discard, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if counts.hits["/v0/item/2.json"] != 0 {
		t.Fatal("recent full load should allow the shortcut")
	}
	if mark, _ := load[discussionMark](a.path("discussion", "1")); !mark.Full.Equal(fullAt) || time.Since(mark.Checked) > time.Minute {
		t.Fatalf("shortcut renewed the full-refetch time: %+v", mark)
	}
	setup(time.Now().Add(-2 * time.Hour))
	if err := a.discussion(context.Background(), io.Discard, 1, 0, false); err != nil {
		t.Fatal(err)
	}
	if i, _ := a.withThread(1).getItem(2); i.Text != "edited" {
		t.Fatal("old full load should refetch comments even when counts match")
	}
}

func TestPruneAbortsWhenKeepPhaseIsUncertain(t *testing.T) {
	a := app{dir: t.TempDir()}
	old := time.Now().Add(-45 * 24 * time.Hour)
	write(a.path("saved", "1"), time.Now())
	os.MkdirAll(filepath.Join(a.dir, "items"), 0755)
	broken := a.path("items", "1")
	os.WriteFile(broken, []byte("{not json"), 0644)
	victim := a.path("items", "2")
	os.WriteFile(victim, []byte("{}"), 0644)
	os.Chtimes(victim, old, old)
	if err := a.prune(context.Background()); err == nil {
		t.Fatal("undecodable saved story should abort the prune")
	}
	if _, err := os.Stat(victim); err != nil {
		t.Fatal("prune deleted files despite aborting")
	}
	// A saved story that was never cached is normal.
	os.Remove(broken)
	os.Remove(filepath.Join(a.dir, "prune-last"))
	if err := a.prune(context.Background()); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(victim); err == nil {
		t.Fatal("prune did nothing")
	}
	// An undecodable feed snapshot aborts too.
	os.MkdirAll(filepath.Join(a.dir, "feeds"), 0755)
	os.WriteFile(a.path("feeds", "top"), []byte("garbage"), 0644)
	os.Remove(filepath.Join(a.dir, "prune-last"))
	if err := a.prune(context.Background()); err == nil {
		t.Fatal("undecodable snapshot should abort the prune")
	}
}

func TestCodeLineBreaksAndPlainTextPages(t *testing.T) {
	if got := plain("<pre><code>a<br>  b<br/>c</code></pre>"); got != "a\n  b\nc" {
		t.Fatalf("got %q", got)
	}
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/plain; charset=windows-1252")
		io.WriteString(w, "caf\xe9\x81 line\n\tindented")
	}))
	defer server.Close()
	text, err := fetchPage(context.Background(), server.Client(), server.URL)
	if err != nil || text != "café line\n\tindented" {
		t.Fatalf("%q / %v", text, err)
	}
}
