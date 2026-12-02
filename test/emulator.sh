#!/usr/bin/env bash
# End-to-end test of the watch app in the QEMU emulator.
#
# Installs the app on a fresh emery emulator, starts a voice transcription
# server (the emulator has no microphone) and runs test/emulator_driver.py
# through `pebble repl`, which plays the phone's part and checks the app's
# APP_LOG output for every state transition. See the driver for details.

set -euo pipefail

cd "$(dirname "$0")/.."

DICTATED_TEXT="buy milk tomorrow"

quiet() { grep -v 'SyntaxWarning\|:param\|:class\|^\s*$' || true; }

pebble build 2>&1 | quiet | grep -E "error|finished successfully" | tail -1

echo "== Starting a fresh emulator"
pebble kill >/dev/null 2>&1 || true
# Wipe so no earlier run's saved settings (e.g. the configured flag) linger.
pebble wipe >/dev/null 2>&1 || true
# Any command that targets the emulator boots it; install also validates the PBW.
pebble install --emulator emery 2>&1 | quiet | tail -1
sleep 2

echo "== Starting the transcription server"
pebble transcribe --emulator emery "$DICTATED_TEXT" >build/transcribe.log 2>&1 &
TRANSCRIBE_PID=$!
trap 'kill "$TRANSCRIBE_PID" 2>/dev/null || true' EXIT
sleep 3

echo "== Running emulator checks"
printf 'exec(open("test/emulator_driver.py").read())\nexit\n' \
  | pebble repl --emulator emery 2>&1 | quiet | tee build/emulator-test.log

if grep -q "^ALL EMULATOR CHECKS PASSED" build/emulator-test.log; then
  exit 0
fi
echo "Emulator checks FAILED (see build/emulator-test.log)."
exit 1
