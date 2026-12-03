#!/usr/bin/env bash
# End-to-end test of the watch app in the QEMU emulator.
#
# For each platform given (default: every platform the app targets) it
# installs the app on a fresh emulator, starts a voice transcription server
# (the emulator has no microphone) and runs test/emulator_driver.py through
# `pebble repl`, which plays the phone's part and checks the app's APP_LOG
# output for every state transition. See the driver for details.
#
# Usage: test/emulator.sh [platform ...]

set -euo pipefail

cd "$(dirname "$0")/.."

DICTATED_TEXT="buy milk tomorrow"
if [ "$#" -eq 0 ]; then
  set -- emery gabbro
fi

quiet() { grep -v 'SyntaxWarning\|:param\|:class\|^\s*$' || true; }

pebble build 2>&1 | quiet | grep -E "error|warning|finished successfully" | tail -3

failed=()
for platform in "$@"; do
  echo "== $platform: starting a fresh emulator"
  pkill -f "pebble transcribe" 2>/dev/null || true
  pebble kill >/dev/null 2>&1 || true
  # Wipe so no earlier run's saved settings (e.g. the configured flag) linger.
  pebble wipe >/dev/null 2>&1 || true
  # Any command that targets the emulator boots it; install also validates the PBW.
  pebble install --emulator "$platform" 2>&1 | quiet | tail -1
  sleep 2

  echo "== $platform: starting the transcription server"
  pebble transcribe --emulator "$platform" "$DICTATED_TEXT" >"build/transcribe-$platform.log" 2>&1 &
  TRANSCRIBE_PID=$!
  sleep 3

  echo "== $platform: running emulator checks"
  PEBBLE_PLATFORM="$platform" pebble repl --emulator "$platform" 2>&1 \
      < <(printf 'exec(open("test/emulator_driver.py").read())\nexit\n') | quiet \
      > "build/emulator-test-$platform.log"
  grep -E "^  (ok|FAIL) " "build/emulator-test-$platform.log" || true
  if grep -q "^ALL EMULATOR CHECKS PASSED" "build/emulator-test-$platform.log"; then
    echo "== $platform: PASSED"
  else
    echo "== $platform: FAILED (see build/emulator-test-$platform.log)"
    grep -E "^  \| " "build/emulator-test-$platform.log" || true
    failed+=("$platform")
  fi
  kill "$TRANSCRIBE_PID" 2>/dev/null || true
  echo
done

if [ "${#failed[@]}" -ne 0 ]; then
  echo "Emulator checks FAILED on: ${failed[*]}"
  exit 1
fi
