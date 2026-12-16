// speakeasy: a command line for the Speakeasy runtime on an MPC.
//
//	speakeasy status                  the runtime's state, as JSON
//	speakeasy watch [topics...]       print events as they come (default: all)
//	speakeasy <command...>            any command, e.g. speakeasy qlink mode pan
package main

import (
	"encoding/json"
	"fmt"
	"os"
	"strings"

	speakeasy "github.com/jhirn/mpc-speakeasy/client"
)

var version = "dev"

func main() {
	args := os.Args[1:]
	if len(args) == 0 || args[0] == "-h" || args[0] == "--help" {
		fmt.Fprintln(os.Stderr, "usage: speakeasy status | speakeasy watch [topics...] | speakeasy <command...> (speakeasy help)")
		os.Exit(2)
	}
	if args[0] == "--version" {
		fmt.Println(version)
		return
	}
	c, err := speakeasy.Dial(os.Getenv("SPEAKEASY_SOCKET"))
	if err != nil {
		fmt.Fprintln(os.Stderr, "speakeasy: can't reach the runtime:", err)
		os.Exit(1)
	}
	defer c.Close()
	switch args[0] {
	case "status":
		r, err := c.Do("status")
		exitOn(err)
		var v any
		_ = json.Unmarshal([]byte(r), &v)
		out, _ := json.MarshalIndent(v, "", "  ")
		fmt.Println(string(out))
	case "watch":
		topics := args[1:]
		if len(topics) == 0 {
			topics = []string{"all"}
		}
		exitOn(c.Subscribe(topics...))
		for ev := range c.Events() {
			fmt.Printf("%s %s\n", ev.Topic, ev.Data)
		}
	default:
		r, err := c.Do(strings.Join(args, " "))
		exitOn(err)
		if r != "" {
			fmt.Println(r)
		}
	}
}

func exitOn(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
