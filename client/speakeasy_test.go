package speakeasy

import (
	"bufio"
	"errors"
	"net"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// fake serves a tiny Speakeasy: replies by command, and an event after "subscribe".
func fake(t *testing.T) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), "s.sock")
	l, err := net.Listen("unix", path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { l.Close() })
	go func() {
		for {
			conn, err := l.Accept()
			if err != nil {
				return
			}
			go func(c net.Conn) {
				defer c.Close()
				s := bufio.NewScanner(c)
				for s.Scan() {
					switch line := s.Text(); {
					case line == "status":
						c.Write([]byte(`ok {"version":"0.1.0","os":"3.11","bank":2,"tested":true,"mode":{"mode":9,"name":"pan","exact":true},"learn":{"on":false,"add":true,"range":null,"behaviour":"none"}}` + "\n"))
					case strings.HasPrefix(line, "subscribe "):
						c.Write([]byte(`event bank {"bank":2}` + "\n")) // an event can arrive before the reply
						c.Write([]byte(`ok {"topics":["bank"]}` + "\n"))
						c.Write([]byte(`event bank {"bank":3}` + "\n"))
					case line == "qlink bank 9":
						c.Write([]byte("err bank: expects 1-4, next or prev\n"))
					default:
						c.Write([]byte("ok\n"))
					}
				}
			}(conn)
		}
	}()
	return path
}

func TestDoAndStatus(t *testing.T) {
	c, err := Dial(fake(t))
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	s, err := c.Status()
	if err != nil {
		t.Fatal(err)
	}
	if s.Bank != 2 || *s.OS != "3.11" || s.Mode.Name != "pan" || !s.Mode.Exact || *s.Learn.On || s.Learn.Range != nil {
		t.Fatalf("status: %+v", s)
	}
	if err := c.Press("shift"); err != nil {
		t.Fatal(err)
	}
	var e *Error
	if err := c.QLinkBank("9"); !errors.As(err, &e) || !strings.Contains(e.Msg, "expects 1-4") {
		t.Fatalf("an err reply: %v", err)
	}
	if _, err := c.Do("two\nlines"); err == nil {
		t.Fatal("a command with a newline should be refused")
	}
}

func TestEvents(t *testing.T) {
	c, err := Dial(fake(t))
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	if err := c.Subscribe("bank"); err != nil {
		t.Fatal(err)
	}
	for _, want := range []string{`{"bank":2}`, `{"bank":3}`} {
		select {
		case ev := <-c.Events():
			if ev.Topic != "bank" || string(ev.Data) != want {
				t.Fatalf("event: %s %s, want %s", ev.Topic, ev.Data, want)
			}
		case <-time.After(2 * time.Second):
			t.Fatal("no event")
		}
	}
}
