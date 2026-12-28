package main

import (
	"bytes"
	"os"
	"os/exec"
	"strings"
)

const (
	realBin       = "/usr/sbin/arc-prepare-host-generated-dir.real"
	modifiedProp  = "/run/arcvm/host_generated/modified.prop"
	extraPropsIn  = "/usr/local/arc_extra_props.conf" // optional: extra props appended to modified.prop
	extraLine     = "ro.hw_timeout_multiplier=60\n"
)

func main() {
	args := append([]string{}, os.Args[1:]...)
	cmd := exec.Command(realBin, args...)
	cmd.Stdin = os.Stdin
	cmd.Stdout = os.Stdout
	cmd.Stderr = os.Stderr
	err := cmd.Run()
	code := 0
	if err != nil {
		if ee, ok := err.(*exec.ExitError); ok {
			code = ee.ExitCode()
		} else {
			code = 1
		}
	}
	if code == 0 {
		appendLine(modifiedProp, extraLine)
		if data, derr := os.ReadFile(extraPropsIn); derr == nil {
			for _, l := range strings.Split(string(data), "\n") {
				l = strings.TrimSpace(l)
				if l == "" || strings.HasPrefix(l, "#") {
					continue
				}
				appendLine(modifiedProp, l+"\n")
			}
		}
	}
	os.Exit(code)
}

func appendLine(path, line string) {
	data, err := os.ReadFile(path)
	if err != nil {
		return
	}
	eq := strings.Index(line, "=")
	if eq <= 0 {
		return
	}
	key := line[:eq+1]
	if bytes.Contains(data, []byte("\n"+key)) || strings.HasPrefix(string(data), key) {
		return
	}
	f, err := os.OpenFile(path, os.O_APPEND|os.O_WRONLY, 0644)
	if err != nil {
		return
	}
	defer f.Close()
	f.WriteString(line)
}
