package redisrepo

import (
	"bufio"
	"context"
	"fmt"
	"io"
	"net"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

// readCommand returns the lower-cased name of the next RESP command.
func readCommand(reader *bufio.Reader) (string, error) {
	var words, size int
	name := ""
	if _, err := fmt.Fscanf(reader, "*%d\r\n", &words); err != nil {
		return "", err
	}
	for index := range words {
		if _, err := fmt.Fscanf(reader, "$%d\r\n", &size); err != nil {
			return "", err
		}
		word := make([]byte, size+2)
		if _, err := io.ReadFull(reader, word); err != nil {
			return "", err
		}
		if index == 0 {
			name = strings.ToLower(string(word[:size]))
		}
	}
	return name, nil
}

// serve connects a Repository to a server that answers GET with get(number of the connection,
// commands before its first GET) and counts the connections.
func serve(t *testing.T, get func(int32, []string) string) (*Repository, *atomic.Int32) {
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { listener.Close() })
	var opened atomic.Int32
	go func() {
		for {
			conn, err := listener.Accept()
			if err != nil {
				return
			}
			number := opened.Add(1)
			go func() {
				defer conn.Close()
				reader := bufio.NewReader(conn)
				var setup []string
				for {
					name, err := readCommand(reader)
					if err != nil {
						return
					}
					reply := "+OK\r\n"
					switch name {
					case "get":
						reply = get(number, setup)
					case "hello":
						reply = "%0\r\n"
						fallthrough
					default:
						setup = append(setup, name)
					}
					if _, err := io.WriteString(conn, reply); err != nil {
						return
					}
				}
			}()
		}
	}()
	repo := New(listener.Addr().String(), 0, "")
	t.Cleanup(func() { repo.Close() })
	return repo, &opened
}

func mustGet(t *testing.T, repo *Repository) {
	t.Helper()
	if value, found, err := repo.Get(context.Background(), "job"); value != "ok" || !found || err != nil {
		t.Errorf("Get = %q, %v, %v", value, found, err)
	}
}

func TestNewConnectionsAreCheapAndReused(t *testing.T) {
	const burst = 8
	var arrived sync.WaitGroup // Holds every reply until the burst uses all its connections at once.
	repo, opened := serve(t, func(_ int32, setup []string) string {
		arrived.Done()
		arrived.Wait()
		if !slices.Equal(setup, []string{"hello"}) {
			t.Errorf("commands before the first request = %v", setup)
		}
		return "$2\r\nok\r\n"
	})
	for range 2 {
		arrived.Add(burst)
		var requests sync.WaitGroup
		for range burst {
			requests.Add(1)
			go func() {
				defer requests.Done()
				mustGet(t, repo)
			}()
		}
		requests.Wait()
	}
	if got := opened.Load(); got != burst {
		t.Errorf("two bursts of %d requests opened %d connections", burst, got)
	}
}

func TestConnectionsThatDiedWhileIdleAreNotUsed(t *testing.T) {
	var dead atomic.Int32 // Connections up to this number no longer answer.
	repo, opened := serve(t, func(number int32, _ []string) string {
		if number <= dead.Load() {
			return ""
		}
		return "$2\r\nok\r\n"
	})
	mustGet(t, repo)
	dead.Store(opened.Load())
	time.Sleep(5 * time.Second)
	mustGet(t, repo)
}
