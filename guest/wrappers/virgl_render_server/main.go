package main

import (
	"fmt"
	"os"
	"strings"
	"syscall"
)

const (
	realPath = "/usr/libexec/virgl_render_server.real"
	confPath = "/usr/local/virgl_debug.conf"
	logPath  = "/var/log/virgl_render_server.log"
)

func main() {
	real := realPath
	envMap := map[string]string{}
	order := []string{}
	for _, e := range os.Environ() {
		k, v, ok := strings.Cut(e, "=")
		if !ok {
			continue
		}
		if strings.HasPrefix(k, "LD_PRELOAD") || strings.HasPrefix(k, "__MINIJAIL_") {
			continue
		}
		if _, seen := envMap[k]; !seen {
			order = append(order, k)
		}
		envMap[k] = v
	}

	// Venus lets the GPU write "done" to shared memory after the work of a
	// submission. Metal may do that write before the work before it is done, so
	// waits returned too early. Ask the renderer instead; that is also faster.
	if _, set := envMap["VN_PERF"]; !set {
		order = append(order, "VN_PERF")
		envMap["VN_PERF"] = "no_fence_feedback,no_semaphore_feedback"
	}

	logToFile := false
	extraEnv := false
	if data, err := os.ReadFile(confPath); err == nil {
		logToFile = true
		for _, raw := range strings.Split(string(data), "\n") {
			l := strings.TrimSpace(raw)
			if l == "" || strings.HasPrefix(l, "#") {
				continue
			}
			k, v, ok := strings.Cut(l, "=")
			if !ok {
				continue
			}
			k = strings.TrimSpace(k)
			if k == "log" {
				logToFile = v == "1" || v == "true"
				continue
			}
			if k == "MESA_DEBUG" || k == "LIBGL_DEBUG" || k == "VK_LOADER_DEBUG" || k == "LP_DEBUG" ||
				k == "GALLIUM_PRINT_OPTIONS" || k == "VIRGL_RENDER_SERVER_DEBUG" || k == "LP_NUM_THREADS" ||
				k == "VK_DEBUG" || strings.HasPrefix(k, "MESA_") || strings.HasPrefix(k, "LP_") || strings.HasPrefix(k, "VK_") {
				if _, seen := envMap[k]; !seen {
					order = append(order, k)
				}
				envMap[k] = v
				extraEnv = true
			}
		}
	}

	env := make([]string, 0, len(order))
	for _, k := range order {
		env = append(env, k+"="+envMap[k])
	}

	args := append([]string{real}, os.Args[1:]...)

	if logToFile || extraEnv {
		if f, err := os.OpenFile(logPath, os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0644); err == nil {
			syscall.Dup3(int(f.Fd()), 1, 0)
			syscall.Dup3(int(f.Fd()), 2, 0)
			// keep f open for child (fds 1/2 hold it)
		}
	}

	if err := syscall.Exec(real, args, env); err != nil {
		fmt.Fprintf(os.Stderr, "virgl_render_server wrapper: exec failed: %v\n", err)
		os.Exit(127)
	}
}
