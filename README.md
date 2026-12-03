# HA Voice Tasks

Dictate voice notes on your Pebble and save them as tasks to Home Assistant todo lists.

Inspired by the [RePebble Index 01](https://repebble.com/index) — capture fleeting thoughts before they slip away, sent straight to your smart home.

## Features

- **Voice dictation** — press SELECT to speak, confirm, and your note becomes a task in Home Assistant
- **View tasks** — press UP to scroll through your HA todo list (newest 20, with a count in the header when the list is longer)
- **Complete tasks** — press SELECT on a task to mark it done
- **Multiple todo lists** — pick any HA todo entity in settings (shopping, work, personal, etc.)
- **Colorful UI** — blue idle screen, orange sending, green confirmation, red errors, and a dark task list that is easy on the eyes
- **Touchscreen** — on the Pebble Time 2 and Pebble Round 2, tap, swipe and drag as well as press buttons
- **Two watches** — built for the Pebble Time 2 (rectangular) and the Pebble Round 2 (round), with a layout that fits each screen

## Screens

| Screen  | Description                                                                                     |
| ------- | ----------------------------------------------------------------------------------------------- |
| Setup   | Shows on first launch until configured                                                          |
| Record  | Red dot + SELECT (or tap) to dictate                                                            |
| Sending | Animated indicator while HA processes                                                           |
| Added   | Green checkmark confirmation                                                                    |
| Tasks   | Dark list; the selected task is highlighted and scrolls into view if it is too long for its row |

## Controls

| Button | Idle Screen     | Task Screen             |
| ------ | --------------- | ----------------------- |
| SELECT | Start dictation | Complete selected task  |
| UP     | —               | Navigate up             |
| DOWN   | —               | Navigate down           |
| BACK   | Exit app        | Return to record screen |

On the touchscreen of the Time 2 and Round 2 (Settings → Display → Touch must be on):

| Gesture     | Idle Screen           | Task Screen                        |
| ----------- | --------------------- | ---------------------------------- |
| Tap         | Start dictation       | Complete the task under the finger |
| Swipe       | Open tasks (swipe up) | Move through the list              |
| Drag        |                       | Scroll by rows                     |
| Swipe right | Exit app              | Return to record screen            |

A selected task that is too long for its row scrolls sideways so all of it can be read.

The first touch must follow a button press or a wrist wake, as elsewhere on the watch.

## Setup

1. Sideload `build/ha-voice-tasks.pbw` to your phone and install via the Pebble app
2. Open the Pebble phone app → find **HA Voice Tasks** → tap the gear icon
3. Enter your Home Assistant settings:
   - **HA URL** — e.g. `http://192.168.1.100:8123`
   - **Access Token** — long-lived token from HA Profile → Security
   - **Todo Entity** — e.g. `todo.personal_tasks`

Dictation runs on the phone, so the watch must be connected to it for SELECT to work.

### Permissions

The app uses manifest version 2, so `package.json` declares what its JavaScript may do in `usesPermissions`:

- `LocalNetwork`: reaches a Home Assistant on your network, such as `http://192.168.1.100:8123`.
- `Internet`: reaches a Home Assistant on a public host, such as a Nabu Casa URL.

Both are declared because the address is entered in settings and is not known at build time. Without them the phone refuses every request and the watch shows "Timeout". Dictation does not need `WatchMicrophone`; that permission is only for apps that record audio themselves with the Microphone API.

## Home Assistant Setup

You need a todo list entity in HA. If you don't have one, add a local todo list:

```yaml
# configuration.yaml
todo:
  - platform: local_todo
    name: Personal Tasks
```

Then restart HA. The entity will be `todo.personal_tasks`.

### Creating an Access Token

1. Open HA in your browser
2. Go to your profile (bottom-left avatar)
3. Scroll to **Long-Lived Access Tokens**
4. Click **Create Token**, name it "Pebble"
5. Copy the full token string

## Build

Requires the [Pebble SDK](https://sdk.coredevices.com/) and `npm`/`bun`:

```bash
bun install
pebble build
```

Output: `build/ha-voice-tasks.pbw`

## Testing

The phone-side JavaScript has unit tests that stub the Pebble runtime and Home Assistant:

```bash
node --test
```

`test/emulator.sh` installs the app on an emulator for each platform it targets and drives it through every state: dictation (with `pebble transcribe` standing in for the microphone), the task list, completing a task, the confirmation screen, and error recovery. It checks the app's log output for each transition and fails if the app leaks memory on exit. Pass platform names to test only those, for example `test/emulator.sh gabbro`.

```bash
test/emulator.sh
```

## License

MIT
