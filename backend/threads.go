package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"slices"
	"strings"
	"sync"
	"time"
)

// The official API serves one comment per request. Hacker News Search returns a whole
// discussion at once, so it loads the text; the official API then supplies the story, the
// ranking of replies, and anything the search index doesn't have yet.
const searchBase = "https://hn.algolia.com/api/v1/"

const (
	maxThread  = 32 << 20
	orderGrace = time.Second // how long a new discussion waits for the ranking before it shows
)

// threadStore holds every comment of one story. It is one file on disk, because a Kindle
// takes far longer to open hundreds of small files than to read one large one.
type threadStore struct {
	mu      sync.Mutex
	story   int
	items   map[int]item
	changed bool
}

func (t *threadStore) get(id int) (item, bool) {
	t.mu.Lock()
	defer t.mu.Unlock()
	i, ok := t.items[id]
	return i, ok
}

func (t *threadStore) put(i item) {
	t.mu.Lock()
	defer t.mu.Unlock()
	t.items[i.ID] = i
	t.changed = true
}

func (t *threadStore) empty() bool {
	t.mu.Lock()
	defer t.mu.Unlock()
	return len(t.items) == 0
}

// withThread returns a copy of the app that reads and writes comments through the story's file.
func (a app) withThread(story int) app {
	if a.thread != nil && a.thread.story == story {
		return a
	}
	items, _ := loadLimit[[]item](a.path("threads", num(story)), maxThread)
	a.thread = &threadStore{story: story, items: make(map[int]item, len(items))}
	for _, i := range items {
		a.thread.items[i.ID] = i
	}
	return a
}

func (a app) saveThread() error {
	t := a.thread
	t.mu.Lock()
	defer t.mu.Unlock()
	if !t.changed {
		return nil
	}
	items := make([]item, 0, len(t.items))
	for _, i := range t.items {
		items = append(items, i)
	}
	if err := write(a.path("threads", num(t.story)), items); err != nil {
		return err
	}
	t.changed = false
	return nil
}

func (a app) saveItem(i item) error {
	if a.thread != nil && i.ID != a.thread.story {
		a.thread.put(i)
		return nil
	}
	return write(a.path("items", num(i.ID)), i)
}

type searchNode struct {
	ID       int          `json:"id"`
	Author   string       `json:"author"`
	Text     string       `json:"text"`
	Created  int64        `json:"created_at_i"`
	Children []searchNode `json:"children"`
}

// fetchTree loads the whole discussion in one request. The search index lists replies by age,
// so a comment with several replies keeps its known ranking, or is left due for a refetch.
func (a app) fetchTree(ctx context.Context, story int) error {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, a.search+"items/"+num(story), nil)
	if err != nil {
		return err
	}
	req.Header.Set("Accept", "application/json")
	req.Header.Set("User-Agent", "HNink/"+version)
	client := *a.client
	client.Timeout = 20 * time.Second
	resp, err := client.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("Hacker News Search returned HTTP %d", resp.StatusCode)
	}
	var root searchNode
	if err := json.NewDecoder(io.LimitReader(resp.Body, maxThread)).Decode(&root); err != nil {
		return err
	}
	if root.ID != story {
		return errors.New("Hacker News Search returned another story")
	}
	now := time.Now()
	var add func(nodes []searchNode, depth int)
	add = func(nodes []searchNode, depth int) {
		for _, node := range nodes {
			if node.ID <= 0 {
				continue
			}
			old, have := a.thread.get(node.ID)
			known := len(old.Kids)
			kids := slices.Clone(old.Kids)
			for _, child := range node.Children {
				kids = append(kids, child.ID)
			}
			kids = uniqueIDs(kids, 2000)
			i := item{ID: node.ID, By: shorten(oneLine(node.Author), 96), Text: plain(node.Text),
				Links: commentLinks(node.Text), Time: node.Created, Kids: kids, Fetched: now,
				Deleted: node.Author == "" && node.Text == "" || old.Deleted, Dead: old.Dead}
			ranked := have && !old.Fetched.IsZero() && known == len(kids)
			if !ranked && len(kids) > 1 && depth < inlineCommentDepth {
				i.Fetched = time.Time{}
			}
			a.thread.put(i)
			add(node.Children, depth+1)
		}
	}
	add(root.Children, 1)
	return nil
}

// complete reports whether every comment shown inline under id is cached.
func (a app) complete(id, depth int) bool {
	i, ok := a.getItem(id)
	if !ok {
		return false
	}
	if depth < inlineCommentDepth {
		for _, kid := range i.Kids {
			if !a.complete(kid, depth+1) {
				return false
			}
		}
	}
	return true
}

// frame renders a discussion, with a key that changes only when there is something new to
// read: not when a comment gets older or moves.
func (a app) frame(id int) ([]byte, string, error) {
	var out bytes.Buffer
	if err := a.comments(&out, id, 1, 0); err != nil {
		return nil, "", err
	}
	var key []string
	for _, line := range strings.Split(out.String(), "\n") {
		if fields := strings.Split(line, "\t"); len(fields) > 3 && fields[0] != "page" {
			key = append(key, fields[0]+fields[1]+"\t"+fields[3])
		}
	}
	slices.Sort(key)
	out.WriteString(".\n")
	return out.Bytes(), strings.Join(key, "\n"), nil
}

// discussion writes what is cached at once, then a newer version if there is one. Replies
// opened on their own name the story they belong to, whose file already has them.
func (a app) discussion(ctx context.Context, w io.Writer, id, story int, fresh bool) error {
	if parent, ok := a.getItem(id); ok && parent.Title != "" {
		_ = write(a.path("read", num(id)), true)
	}
	sent := ""
	first := true
	return a.loadDiscussion(ctx, id, story, fresh, func(a app) error {
		out, key, err := a.frame(id)
		if err != nil || !first && key == sent {
			return err
		}
		first, sent = false, key
		_, err = w.Write(out)
		return err
	})
}

// loadDiscussion brings a discussion up to date, calling publish whenever there is more to show.
func (a app) loadDiscussion(ctx context.Context, id, story int, fresh bool, publish func(app) error) error {
	if story <= 0 {
		story = id
	}
	a = a.withThread(story)
	defer a.saveThread()
	parent, cached := a.getItem(id)
	freshness := a.path("discussion", num(id))
	mark, marked := load[discussionMark](freshness)
	shown := false
	if cached {
		// A list of nothing but placeholders isn't worth a screen refresh.
		readable := parent.Text != "" || len(parent.Kids) == 0
		for _, kid := range parent.Kids {
			if readable {
				break
			}
			_, readable = a.getItem(kid)
		}
		if readable {
			if err := publish(a); err != nil {
				return err
			}
			shown = true
		}
		if !fresh && marked && time.Since(mark.Checked) < parentMaxAge && !parent.Fetched.After(mark.Checked) {
			return nil
		}
		if !fresh && id != story && a.complete(id, 0) {
			return nil
		}
	}

	bulk := a.search != "" && id == story
	tree := make(chan error, 1)
	fetchTree := func() { tree <- a.fetchTree(ctx, id) }
	early := bulk && a.thread.empty()
	if early {
		go fetchTree()
	}
	update := fresh || !cached || time.Since(parent.Fetched) > parentMaxAge
	before := parent.Fetched
	if update {
		if have, _ := a.fetchItem(ctx, id, refetchAlways); !have {
			return errors.New("discussion is unavailable")
		}
	}
	parent, ok := a.getItem(id)
	if !ok {
		return errors.New("discussion is unavailable")
	}
	complete := !update || parent.Fetched.After(before)
	maxAge, full := childMaxAge, time.Now().Add(-childMaxAge)
	if fresh {
		maxAge, full = refetchAlways, time.Now()
	} else if marked && mark.unchanged(parent) {
		maxAge, full = cachedOnly, mark.Full
	}

	seeded := false
	if early || bulk && maxAge != cachedOnly {
		if !early {
			go fetchTree()
		}
		seeded = <-tree == nil
	}
	if seeded {
		if maxAge != cachedOnly {
			maxAge, full = childMaxAge, time.Now()
		}
		ranked := make(chan error, 1)
		go func() { ranked <- a.fetchCommentTree(ctx, id, parent.Kids, maxAge) }()
		var err error
		select {
		case err = <-ranked:
		case <-time.After(orderGrace):
			if !shown {
				if err := publish(a); err != nil {
					return err
				}
			}
			_ = a.saveThread()
			err = <-ranked
		}
		complete = complete && err == nil
	} else {
		const batchSize = 10
		last := time.Now()
		for start := 0; start < len(parent.Kids) && ctx.Err() == nil; start += batchSize {
			end := min(start+batchSize, len(parent.Kids))
			if err := a.fetchCommentTree(ctx, id, parent.Kids[start:end], maxAge); err != nil {
				complete = false
			}
			if end < len(parent.Kids) && (start == 0 || time.Since(last) >= 3*time.Second) {
				if err := publish(a); err != nil {
					return err
				}
				last = time.Now()
			}
		}
	}
	// Saved before the last publish: the reader may have left, which ends this process.
	saved := a.saveThread() == nil
	if complete && saved && ctx.Err() == nil {
		_ = write(freshness, discussionMark{time.Now(), full, parent.Descendants, parent.Kids})
	}
	return publish(a)
}

// offline downloads a story, its comments and its article for reading without a network.
func (a app) offline(ctx context.Context, id int) error {
	a.fetchItem(ctx, id, refetchAlways)
	story, ok := a.getItem(id)
	if !ok || story.Deleted || story.Dead {
		return errors.New("story is unavailable")
	}
	err := a.loadDiscussion(ctx, id, id, false, func(app) error { return nil })
	if story.URL != "" {
		_, _ = a.article(ctx, id, false)
	}
	return err
}

const articleRetry = 24 * time.Hour

// prefetch downloads the discussions and articles of a feed page and the one after it, so
// opening them needs no network. alive stops it when the reader has closed HNink.
func (a app) prefetch(ctx context.Context, name string, page, size int, alive func() bool) {
	lowerPriority()
	ids := a.feed(name).IDs
	visible, page, pages := pageOf(ids, page, size)
	batches := [][]int{visible}
	if page < pages {
		next, _, _ := pageOf(ids, page+1, size)
		batches = append(batches, next)
	}
	each := func(ids []int, work func(int, item)) {
		var wg sync.WaitGroup
		jobs := make(chan int, len(ids))
		for _, id := range ids {
			jobs <- id
		}
		close(jobs)
		for range 2 {
			wg.Add(1)
			go func() {
				defer wg.Done()
				for id := range jobs {
					if ctx.Err() != nil || !alive() {
						return
					}
					if story, ok := a.getItem(id); ok && !story.Deleted && !story.Dead {
						work(id, story)
					}
				}
			}()
		}
		wg.Wait()
	}
	for _, batch := range batches {
		a.fetchItems(ctx, batch, cachedOnly)
		each(batch, func(id int, story item) {
			if mark, ok := load[discussionMark](a.path("discussion", num(id))); ok && mark.unchanged(story) {
				return
			}
			_ = a.loadDiscussion(ctx, id, id, false, func(app) error { return nil })
		})
		each(batch, func(id int, story item) {
			if _, err := os.Stat(a.path("articles", num(id))); err == nil || story.URL == "" {
				return
			}
			failed := a.path("failed", num(id))
			if at, ok := load[time.Time](failed); ok && time.Since(at) < articleRetry {
				return
			}
			if _, err := a.article(ctx, id, false); err != nil && !errors.Is(err, errUnreachable) && ctx.Err() == nil {
				_ = write(failed, time.Now())
			}
		})
	}
}
