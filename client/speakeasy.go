// Package speakeasy talks to the Speakeasy runtime on an MPC over its local socket
// (/run/speakeasy.sock): commands, status and events. The protocol is in docs/PROTOCOL.md.
package speakeasy

import (
	"bufio"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"strings"
	"sync"
	"time"
)

// DefaultSocket is where Speakeasy listens on the MPC.
const DefaultSocket = "/run/speakeasy.sock"

// Client is one connection. Its methods are safe to call from several goroutines; commands are
// sent one at a time.
type Client struct {
	conn    net.Conn
	mu      sync.Mutex
	replies chan string
	events  chan Event
	done    chan struct{}
}

// Event is one line a subscription brings: its topic and its JSON payload.
type Event struct {
	Topic string
	Data  json.RawMessage
}

// Error is Speakeasy's "err ..." reply.
type Error struct{ Msg string }

func (e *Error) Error() string { return "speakeasy: " + e.Msg }

// Dial connects to the socket at path (DefaultSocket if empty).
func Dial(path string) (*Client, error) {
	if path == "" {
		path = DefaultSocket
	}
	conn, err := net.DialTimeout("unix", path, 3*time.Second)
	if err != nil {
		return nil, err
	}
	c := &Client{conn: conn, replies: make(chan string, 1), events: make(chan Event, 256), done: make(chan struct{})}
	go c.read()
	return c, nil
}

func (c *Client) read() {
	defer close(c.done)
	defer close(c.events)
	s := bufio.NewScanner(c.conn)
	s.Buffer(make([]byte, 64*1024), 64*1024)
	for s.Scan() {
		line := s.Text()
		if rest, ok := strings.CutPrefix(line, "event "); ok {
			topic, data, _ := strings.Cut(rest, " ")
			select {
			case c.events <- Event{Topic: topic, Data: json.RawMessage(data)}:
			default: // a reader too slow: drop rather than block the replies
			}
			continue
		}
		c.replies <- line
	}
}

// Close ends the connection.
func (c *Client) Close() error { return c.conn.Close() }

// Events delivers what Subscribe asked for. It closes when the connection does.
func (c *Client) Events() <-chan Event { return c.events }

// Do sends one command and returns its reply's payload (after "ok"), or an *Error.
func (c *Client) Do(cmd string) (string, error) {
	if strings.ContainsAny(cmd, "\r\n") {
		return "", errors.New("speakeasy: a command is one line")
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	if _, err := fmt.Fprintf(c.conn, "%s\n", cmd); err != nil {
		return "", err
	}
	select {
	case r := <-c.replies:
		if rest, ok := strings.CutPrefix(r, "err "); ok {
			return "", &Error{Msg: rest}
		}
		if r == "ok" {
			return "", nil
		}
		if rest, ok := strings.CutPrefix(r, "ok "); ok {
			return rest, nil
		}
		return "", fmt.Errorf("speakeasy: unexpected reply %q", r)
	case <-c.done:
		return "", errors.New("speakeasy: connection closed")
	case <-time.After(20 * time.Second):
		return "", errors.New("speakeasy: no reply")
	}
}

// Subscribe asks for events on topics ("bank", "mode", "learn", "step_seq", "knob", "button",
// "cc", "led", "touch", or "all").
func (c *Client) Subscribe(topics ...string) error {
	_, err := c.Do("subscribe " + strings.Join(topics, " "))
	return err
}

// Status is what "status" reports.
type Status struct {
	Version  string  `json:"version"`
	Firmware string  `json:"firmware"`
	OS       *string `json:"os"`
	Device   string  `json:"device"`
	Tested   bool    `json:"tested"`
	Control  bool    `json:"control"`
	Panel    struct {
		Found  bool `json:"found"`
		Inject bool `json:"inject"`
	} `json:"panel"`
	Touchscreen bool `json:"touchscreen"`
	Direct      struct {
		QLinkMode bool `json:"qlink_mode"`
		Learn     bool `json:"learn"`
		StepSeq   bool `json:"step_seq"`
	} `json:"direct"`
	Bank int `json:"bank"`
	Mode *struct {
		Mode  int    `json:"mode"`
		Name  string `json:"name"`
		Exact bool   `json:"exact"`
	} `json:"mode"`
	Learn struct {
		On        *bool   `json:"on"`
		Add       *bool   `json:"add"`
		Range     *bool   `json:"range"`
		Behaviour *string `json:"behaviour"`
	} `json:"learn"`
	StepSeq *struct {
		Bar   int `json:"bar"`
		Page  int `json:"page"`
		Pages int `json:"pages"`
	} `json:"step_seq"`
	Knob *struct {
		Bank    int `json:"bank"`
		Knob    int `json:"knob"`
		Touches int `json:"touches"`
	} `json:"knob"`
}

// Status asks for the runtime's state.
func (c *Client) Status() (Status, error) {
	var s Status
	r, err := c.Do("status")
	if err != nil {
		return s, err
	}
	err = json.Unmarshal([]byte(r), &s)
	return s, err
}

// Press presses and releases a panel button by name ("shift", "qlink", "step_next", "note:60", ...).
func (c *Client) Press(button string) error { _, err := c.Do("press " + button); return err }

// QLinkBank selects a bank: "1"-"4", "next" or "prev".
func (c *Client) QLinkBank(bank string) error { _, err := c.Do("qlink bank " + bank); return err }

// QLinkMode selects a Q-Link mode by name ("pan", "screen", ...) or number (1-15).
func (c *Client) QLinkMode(mode string) error { _, err := c.Do("qlink mode " + mode); return err }

// Learn turns MPC's Q-Link LEARN on or off.
func (c *Client) Learn(on bool) error {
	_, err := c.Do(map[bool]string{true: "learn on", false: "learn off"}[on])
	return err
}
