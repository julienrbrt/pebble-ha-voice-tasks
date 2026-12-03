"""End-to-end test of the watch app in the QEMU emulator.

Run by test/emulator.sh, which installs the app, starts `pebble transcribe`
(the emulator has no microphone) and then executes this file inside
`pebble repl`, where a connected ``pebble`` object is in scope.

The emulator has no phone app, so this plays the phone's part: it injects
AppMessages with AppMessageService and presses buttons through
`pebble emu-button`. Each step asserts on the app's own APP_LOG output.
"""

import os
import re
import subprocess
import time
import uuid

from libpebble2.protocol.logs import AppLogMessage, AppLogShippingControl
from libpebble2.services.appmessage import AppMessageService, CString, Uint32

APP_UUID = uuid.UUID("5f21ee2c-2982-4a5f-ac1a-df454d41d7f2")
PLATFORM = os.environ.get("PEBBLE_PLATFORM", "emery")


def load_message_keys():
    # Keep in step with package.json by reading what the build generated.
    keys = {}
    with open("build/src/message_keys.auto.c") as f:
        for name, value in re.findall(r"uint32_t MESSAGE_KEY_(\w+) = (\d+);", f.read()):
            keys[name] = int(value)
    return keys


K = load_message_keys()

DICTATED_TEXT = "buy milk tomorrow"

# The firmware's dictation subsystem holds on to 36 bytes after a completed
# transcription, even in an app that does nothing but dictation (verified with
# a minimal probe app), so that much is not counted as a leak.
DICTATION_RETAINED_BYTES = 36

logs = []
all_logs = []
failures = 0


def on_log(packet):
    all_logs.append(packet.message)
    logs.append(packet.message)


pebble.register_endpoint(AppLogMessage, on_log)
pebble.send_packet(AppLogShippingControl(enable=True))
pebble.run_async()
time.sleep(1)


def send(**entries):
    dictionary = {}
    for key, value in entries.items():
        dictionary[K[key]] = Uint32(value) if isinstance(value, int) else CString(value)
    AppMessageService(pebble).send_message(APP_UUID, dictionary)


def button(name, times=1):
    for _ in range(times):
        subprocess.run(
            ["pebble", "emu-button", "click", name, "--emulator", PLATFORM],
            capture_output=True, check=True,
        )
        time.sleep(0.4)


def install():
    # Installing also launches the app, so this is done after the log
    # listener is attached in order to capture the launch line.
    subprocess.run(
        ["pebble", "install", "--emulator", PLATFORM],
        capture_output=True, check=True,
    )


def wait_for(pattern, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if any(re.search(pattern, line) for line in logs):
            return True
        time.sleep(0.25)
    return False


def check(description, pattern, timeout=10.0):
    global failures
    if wait_for(pattern, timeout):
        print("  ok   " + description)
        return True
    print("  FAIL " + description + "  (wanted /%s/)" % pattern)
    failures += 1
    return False


def ok(description):
    print("  ok   " + description)


def fail(description):
    global failures
    print("  FAIL " + description)
    failures += 1


def dump_logs():
    for line in all_logs:
        print("  | " + line)


def exit_app():
    # BACK on the idle screen exits the app and the system prints a heap
    # report. The emulator occasionally swallows a press, so retry until the
    # report shows up; a BACK that lands on the launcher is harmless.
    for _ in range(3):
        button("back")
        if wait_for(r"Still allocated <\d+B>?", timeout=5):
            return True
        time.sleep(2)
    return False


def check_clean_exit(description):
    retained = None
    for line in logs:
        m = re.search(r"Still allocated <(\d+)B>?", line)
        if m:
            retained = int(m.group(1))
    if retained is not None and retained <= DICTATION_RETAINED_BYTES:
        ok("%s (%dB retained)" % (description, retained))
    else:
        fail("%s: %s bytes still allocated" % (description, retained))


print("== Installing and launching the app with the log listener attached")
print("   platform: " + PLATFORM)
install()

print("== 1. First launch: no saved configuration, so the setup screen shows")
check("ready, needs setup", r"Ready \(needs setup\)")
# Touch cannot be injected into the emulator, but this proves the touch setup
# ran without taking the app down.
check("touch availability probed", r"Touch (enabled|disabled)")

print("== 2. Phone reports configuration saved")
send(HA_CONFIGURED=1)
check("goes to IDLE", r"UNCONFIGURED -> IDLE")

print("== 2b. Relaunch goes straight to idle: the setup screen must not flash")
logs.clear()
if exit_app():
    check_clean_exit("app exited without leaks")
else:
    fail("app did not exit on BACK")
time.sleep(1.5)  # let any trailing system lines land before we clear
logs.clear()
# From the watchface, SELECT opens the launcher with the app highlighted and
# a second SELECT launches it. The exit animation must finish first or the
# presses are swallowed.
time.sleep(3)
button("select")
time.sleep(1.5)
button("select")
check("ready, configured", r"Ready \(configured\)", timeout=15)
if any("UNCONFIGURED" in line for line in logs):
    fail("setup screen state was entered after relaunch")
else:
    ok("no UNCONFIGURED state after relaunch")

print("== 3. Dictation: SELECT records, confirm the text, and the note is sent")
button("select")
check("enters DICTATING", r"IDLE -> DICTATING")
# The transcribe server answers after a moment; the watch then shows its
# confirmation screen, which SELECT accepts.
time.sleep(6)
button("select")
check("transcription received", r"Heard: " + DICTATED_TEXT, timeout=20)
check("sends to phone", r"DICTATING -> SENDING")
# The emulator runs the app's pkjs, which has no HA token and answers with an
# error. The watch must show it rather than hang on "Sending".
check("phone reply surfaced", r"SENDING -> ERROR")

print("== 4. BACK from an error returns to idle")
button("back")
check("returns to IDLE", r"ERROR -> IDLE")

print("== 5. UP asks for tasks; the list renders once the phone sends it")
button("up")
check("loads tasks", r"IDLE -> LOADING_TASKS")
# pkjs answers "No token" first; acknowledge it, then deliver the list.
check("phone reply surfaced", r"LOADING_TASKS -> ERROR", timeout=15)
button("back")
check("back to idle", r"ERROR -> IDLE")
send(TASK_COUNT=3, TASK_TOTAL=12,
     TASK_1="Buy milk", TASK_1_UID="uid-milk",
     TASK_2="Book dentist appointment for next Thursday", TASK_2_UID="uid-dentist",
     TASK_3="", TASK_3_UID="uid-empty")
check("shows tasks", r"IDLE -> SHOWING_TASKS")
check("count and total are right", r"Got 3 of 12 tasks")

print("== 6. DOWN moves the cursor, SELECT completes by uid")
logs.clear()
button("down")
# A task too long for its row starts scrolling into view.
check("long task scrolls", r"Marquee \d+ px")
button("select")
check("completes second task", r"Completing task 1")
check("waits for the refresh", r"SHOWING_TASKS -> LOADING_TASKS")
check("phone reply surfaced", r"LOADING_TASKS -> ERROR", timeout=15)
button("back")

print("== 7. A successful add shows the confirmation, then returns to idle by itself")
send(HA_STATUS=1)
check("shows Added", r"IDLE -> SENT_OK")
check("confirmation auto-dismissed", r"SENT_OK -> IDLE", timeout=6)

print("== 8. Phone errors are shown; BACK recovers")
send(ERROR_MSG="HTTP 401: Unauthorized")
check("shows error", r"IDLE -> ERROR")
check("error text logged", r"HTTP 401: Unauthorized")
button("back")
check("back to idle", r"ERROR -> IDLE")

print("== 9. BACK from idle exits the app without leaking memory")
time.sleep(1.5)  # let any trailing system lines land before we clear
all_logs.clear()
if exit_app():
    check_clean_exit("app exited cleanly")
else:
    fail("app did not exit on BACK")
crash = [l for l in all_logs if "fault" in l.lower() or "watchdog" in l.lower() or "mem manage" in l.lower()]
if crash:
    fail("crash or memory error:")
    for line in crash:
        print("  | " + line)
else:
    ok("no crash or memory errors")

print()
if failures:
    print("EMULATOR CHECKS FAILED (%d). Full log:" % failures)
    dump_logs()
else:
    print("ALL EMULATOR CHECKS PASSED")
