//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bufio"
	"bytes"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

// A two-response loopback fixture for the unmodified ZIP. It has no
// forwarding path. Only the test process tree sees the public certificate,
// via Go 1.27's SSL_CERT_FILE. Do not change the Windows trust store.
func guestFixture(t *testing.T, id, threads string, count *atomic.Int32) (string, string) {
	t.Helper()
	const watch = "www.nicovideo.jp"
	const comments = "public.nvcomment.nicovideo.jp"
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	cert := &x509.Certificate{
		DNSNames: []string{watch, comments}, NotBefore: time.Now().Add(-time.Minute),
		NotAfter: time.Now().Add(5 * time.Minute), ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}
	der, err := x509.CreateCertificate(rand.Reader, cert, cert, &key.PublicKey, key)
	if err != nil {
		t.Fatal(err)
	}
	certPath := filepath.Join(t.TempDir(), "fixture.pem")
	if err := os.WriteFile(certPath, pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der}), 0600); err != nil {
		t.Fatal(err)
	}
	config := &tls.Config{Certificates: []tls.Certificate{{PrivateKey: key, Certificate: [][]byte{der}}}}
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		n := count.Add(1)
		if r.Method != "CONNECT" || (r.Host != watch+":443" && r.Host != comments+":443") {
			t.Error("unexpected connection")
			http.Error(w, "unexpected connection", 400)
			return
		}
		conn, _, err := w.(http.Hijacker).Hijack()
		if err != nil {
			t.Error(err)
			return
		}
		defer conn.Close()
		conn.SetDeadline(time.Now().Add(10 * time.Second))
		fmt.Fprint(conn, "HTTP/1.1 200 OK\r\n\r\n")
		socket := tls.Server(conn, config)
		defer socket.Close()
		req, err := http.ReadRequest(bufio.NewReader(socket))
		if err != nil {
			t.Error(err)
			return
		}
		defer req.Body.Close()
		if req.Header.Get("Cookie") != "" || req.Header.Get("Authorization") != "" || r.Host != req.Host+":443" {
			t.Error("unexpected guest headers")
			return
		}
		status, body := "200 OK", threads
		switch {
		case n == 1 && req.Host == watch && req.Method == "GET" && req.URL.Path == "/api/watch/v3_guest/"+id:
			body = strings.Replace(testWatch, "sm9", id, 1)
		case n == 2 && req.Host == comments && req.Method == "POST" && req.URL.Path == "/v1/threads":
			request, err := io.ReadAll(io.LimitReader(req.Body, 4096))
			if err != nil || !bytes.Contains(request, []byte(`"threadKey":"synthetic"`)) {
				t.Error("unexpected request body")
				return
			}
			if threads == "" {
				status = "503 Service Unavailable"
			}
		default:
			t.Error("unexpected request")
			return
		}
		fmt.Fprintf(socket, "HTTP/1.1 %s\r\nContent-Type: application/json\r\nSet-Cookie: fixture=private; Domain=nicovideo.jp; Path=/\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", status, len(body), body)
	}))
	t.Cleanup(server.Close)
	return server.URL, certPath
}

func TestWindowsPackagedCommentCache(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	store := commentCache(t.TempDir())
	config := t.TempDir()
	run := func(mode, id, threads, notice, cue string) {
		t.Helper()
		var calls atomic.Int32
		fixture, cert := guestFixture(t, id, threads, &calls)
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/comment-cache-smoke.ps1",
			"-Mode", mode, "-VideoID", id, "-Notice", notice, "-Cue", cue)
		cmd.Env = append(os.Environ(), "LOCALAPPDATA="+string(store), "APPDATA="+config,
			"HTTPS_PROXY="+fixture, "NO_PROXY=", "SSL_CERT_FILE="+cert, "SSL_CERT_DIR=")
		log, err := cmd.CombinedOutput()
		t.Logf("%s %s: %s", mode, id, log)
		if err != nil {
			t.Fatal(err)
		}
		if mode == "demo" && calls.Load() != 0 || mode != "demo" && calls.Load() != 2 {
			t.Fatalf("unexpected request count: %d", calls.Load())
		}
	}
	check := func(id, body string) commentSnapshot {
		t.Helper()
		s, err := store.load(id)
		color := uint32(0xffff00)
		if id == "nm9" {
			color = 0x00ffff
		}
		if err != nil || len(s.rows) != 1 || s.rows[0].Body != body || s.rows[0].VposMs != 0 ||
			parseCommentStyle(s.rows[0].Commands) != (commentStyle{topComment, 38, color}) {
			t.Fatalf("wrong cache after process exit for %s: %v", id, err)
		}
		if _, err := os.Lstat(filepath.Join(string(store), appName, "comments", id+".lock")); !errors.Is(err, os.ErrNotExist) {
			t.Fatalf("lock left after exit for %s: %v", id, err)
		}
		t.Logf("reopened %s with one expected row and no lock, fetched %s", id, s.fetchedAt)
		return s
	}
	reply := strings.Replace(guestThreads(mainThread, ownerThread), "LIVE", "FIRST", 1)
	const ok = "コメント 1 件"
	run("filename", "sm9", reply, ok, "yellow")
	first := check("sm9", "FIRST")
	if _, err := store.load("nm9"); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("different ID matched the first file")
	}
	// Different colors make the actual pixels distinguish the two saved
	// IDs, as well as a partial live result from the older saved one.
	secondReply := strings.NewReplacer("FIRST", "SECOND", "yellow", "cyan").Replace(reply)
	run("manual", "nm9", secondReply, ok, "cyan")
	second := check("nm9", "SECOND")
	for _, partial := range []string{
		guestThreads(mainThread),
		guestThreads(strings.Replace(mainThread, liveRow, liveRow+`,{"body":"no time"},{"vposMs":1}`, 1), ownerThread),
	} {
		run("filename", "sm9", strings.Replace(partial, "yellow", "cyan", 1), ok, "cyan")
		if !check("sm9", "FIRST").fetchedAt.Equal(first.fetchedAt) {
			t.Fatal("live display of a partial reply replaced the last complete snapshot")
		}
	}
	const saved = "保存済みコメント 1 件"
	const unavailable = "コメントを取得できませんでした（HTTP 503）"
	run("switch", "sm9", "", saved, "yellow")
	run("manual", "nm9", "{", saved, "cyan")
	run("filename", "sm9", strings.Replace(emptyThreads, `"commentCount":0`, `"commentCount":1`, 1), saved, "yellow")
	run("filename", "so9", "", unavailable, "hidden")
	if _, err := store.load("so9"); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("missing entry was created on failure")
	}
	renamed, err := os.ReadFile(cacheFile(store, "nm9"))
	if err != nil {
		t.Fatal(err)
	}
	for id, data := range map[string][]byte{"so10": []byte("{"), "so11": renamed} {
		path := cacheFile(store, id)
		if err := os.WriteFile(path, data, 0600); err != nil {
			t.Fatal(err)
		}
		run("filename", id, "", unavailable, "hidden")
		if after, err := os.ReadFile(path); err != nil || !bytes.Equal(data, after) {
			t.Fatalf("modified corrupt or renamed cache for %s: %v", id, err)
		}
	}
	if !check("nm9", "SECOND").fetchedAt.Equal(second.fetchedAt) {
		t.Fatal("manual fallback changed the saved timestamp")
	}
	const noComments = "表示できるコメントはありません"
	run("filename", "nm9", emptyThreads, noComments, "hidden")
	empty, err := store.load("nm9")
	if err != nil || empty.rows == nil || len(empty.rows) != 0 || !empty.fetchedAt.After(second.fetchedAt) {
		t.Fatalf("could not reopen explicit zero: %v", err)
	}
	run("filename", "nm9", "", "保存済みコメント 0 件", "hidden")
	if got, err := store.load("nm9"); err != nil || !got.fetchedAt.Equal(empty.fetchedAt) || len(got.rows) != 0 {
		t.Fatal("fallback changed the authoritative empty snapshot")
	}
	run("demo", "sm9", "", "同期デモ（合成コメント・通信なし）", "yellow")
	run("locked", "sm9", strings.Replace(reply, "FIRST", "BLOCKED", 1), ok+cacheSaveNotice, "yellow")
	if !check("sm9", "FIRST").fetchedAt.Equal(first.fetchedAt) {
		t.Fatal("failed request, demo or denied write changed the last good file")
	}
	run("filename", "sm9", strings.Replace(reply, "FIRST", "UPDATED", 1), ok, "yellow")
	if !check("sm9", "UPDATED").fetchedAt.After(first.fetchedAt) {
		t.Fatal("normal refresh did not replace the old entry")
	}
	if _, err := os.Stat(filepath.Join(config, appName, "settings.json")); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("unexpected settings write")
	}
}
