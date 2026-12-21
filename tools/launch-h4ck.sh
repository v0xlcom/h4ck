#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REL="${ROOT}/_build/linux-x86_64/release"
export H4CK_ROOT="${H4CK_ROOT:-${ROOT}}"
export DISPLAY="${DISPLAY:-:0}"
export XAUTHORITY="${XAUTHORITY:-${HOME}/.Xauthority}"

# A separate terminal owns the log. It stays open after h4ck exits or crashes.
if [[ "${H4CK_IN_LOG_TERMINAL:-}" != 1 ]]; then
  if [[ ! -x /usr/bin/gnome-terminal ]]; then
    echo "h4ck: gnome-terminal is required so the log stays readable after a crash" >&2
    exit 1
  fi
  exec /usr/bin/gnome-terminal \
    --title="h4ck logs" \
    --working-directory="${ROOT}" \
    -- env H4CK_IN_LOG_TERMINAL=1 "${ROOT}/tools/launch-h4ck.sh" "$@"
fi

python3 "${ROOT}/tools/skip-materialx.py"

LOG_DIR="${REL}/logs/h4ck"
mkdir -p "${LOG_DIR}"
LOG="${LOG_DIR}/session-$(date +%Y%m%d_%H%M%S).log"
echo "h4ck log: ${LOG}"
echo "Kit log directory: ${REL}/logs/Kit/h4ck.app/0.1/"

set +e
set -o pipefail
stdbuf -oL -eL "${REL}/kit/kit" "${ROOT}/source/apps/h4ck.app.kit" \
  --allow-root \
  --portable \
  --portable-root "${REL}" \
  --ext-folder "${REL}/exts" \
  --ext-folder "${REL}/extscache" \
  --/exts/omni.gpu_foundation/startup/skipErrorDialogs=true \
  --/renderer/multiGpu/enabled=false \
  --/renderer/multiGpu/autoEnable=false \
  --/renderer/multiGpu/maxGpuCount=1 \
  --/log/flushStandardStreamOutput=1 \
  --/crashreporter/preserveDump=true \
  "$@" 2>&1 | tee -a "${LOG}"
status=${PIPESTATUS[0]}
set +o pipefail
printf '\n----- h4ck exited (%s) -----\n' "${status}"
printf 'This terminal stays open so the log above can be read.\n'
printf 'Press Enter to close.\n'
read -r _
exit "${status}"
