#!/usr/bin/env bash
# Wait until this h4ck process has actually exited, then start a new one.
# A zombie still answers kill -0, so the wait looks at /proc state.
set -u
pid="${1:-}"
echo "reload: waiting for pid ${pid}"
if [[ -z "${pid}" ]]; then
  echo "reload: missing pid"
  exit 1
fi
deadline=$((SECONDS + 45))
while [[ -d "/proc/${pid}" ]]; do
  state="$(awk '{print $3}' "/proc/${pid}/stat" 2>/dev/null || echo gone)"
  case "${state}" in
    Z* | gone) break ;;
  esac
  if ((SECONDS >= deadline)); then
    echo "reload: pid ${pid} is still running"
    exit 1
  fi
  sleep 0.2
done
for _ in $(seq 50); do
  [[ -S /tmp/h4ck.sock ]] || break
  sleep 0.1
done
echo "reload: starting h4ck"
# The old h4ck passes on that it runs in a log terminal. The new one needs a terminal of its own.
exec env -u H4CK_IN_LOG_TERMINAL "$(cd "$(dirname "$0")" && pwd)/launch-h4ck.sh"
