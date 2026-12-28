#!/bin/bash
# Tiny VM control helper: vmctl.sh <start|stop|status|monitor|ssh> [name]
set -euo pipefail
cd "$(dirname "$0")"
CMD="${1:-status}"
NAME="${2:-vm}"
PIDFILE="run/${NAME}.pid"
SOCK="run/${NAME}-monitor.sock"

mon() { python3 - "$SOCK" "$1" <<'PY'
import socket, sys, time
sock, cmd = sys.argv[1], sys.argv[2]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2); s.connect(sock)
time.sleep(0.2)
try: s.recv(65536)
except Exception: pass
s.sendall((cmd + "\n").encode()); time.sleep(0.4)
try: print(s.recv(65536).decode(errors="replace"))
except Exception: pass
s.close()
PY
}

case "$CMD" in
  status)
    if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; then
      echo "running pid $(cat "$PIDFILE")"
    else
      echo "not running"
    fi ;;
  stop)
    if [ -f "$PIDFILE" ]; then
      pid="$(cat "$PIDFILE")"
      kill "$pid" 2>/dev/null || true
      for _ in $(seq 1 30); do kill -0 "$pid" 2>/dev/null || break; sleep 0.5; done
      kill -9 "$pid" 2>/dev/null || true
    fi
    echo stopped ;;
  monitor)
    mon "${3:-info status}" ;;
  ssh)
    shift 2
    ssh -i testing_rsa -p "${SSH_PORT:-9555}" -o UserKnownHostsFile=/dev/null -o StrictHostKeyChecking=no -o LogLevel=ERROR root@127.0.0.1 "$@" ;;
  *)
    echo "usage: $0 <status|stop|monitor [cmd]|ssh [cmd]> [name]" >&2; exit 2 ;;
esac
