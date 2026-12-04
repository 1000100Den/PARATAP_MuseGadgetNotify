# SDK modifications (overlay)

This project is built on Meta's official Muse Gadgets SDK
(facebookincubator/muse-gadget-sdk). The SDK itself is **not** included in
this repository. This directory holds only the files this project added or
changed, laid out at their upstream-relative paths.

## Base version

- Upstream: https://github.com/facebookincubator/muse-gadget-sdk
- Base commit: `d47b5746c8f8707ddae14083b9391a5469d1a53b`

## How to use

1. Clone the upstream SDK and check out the base commit.
2. Copy the contents of this directory over the clone (same relative paths,
   overwriting the upstream files).
3. Build for this project's board profile:

   ```
   cd esp32
   IDF_PATH=<your ESP-IDF v6.0.3> tools/board.sh esp32-2432s024 build
   ```

4. Flash `muse-gadget.bin` (app partition only, offset `0x20000`) and enter
   your own SDK token over serial afterwards (`>sdk_token=...`). No token is
   included anywhere in this repository.

## What is changed and why

- `esp32/devices/sdkconfig.esp32-2432s024`, `esp32/tools/board.sh`,
  `esp32/main/Kconfig.projbuild`: new board profile for the ESP32-2432S024
  (240x320 ILI9341, backlight GPIO27), the 2.4" sibling of the upstream
  ESP32-2432S028 profile.
- `esp32/devices/sdkconfig.esp32-2432s024-landscape`: landscape variant of
  the profile above (board.sh stacks it after the portrait profile). It
  only sets `HOMEHUB_LED_BACKEND_ESP32_2432S024_LANDSCAPE=y`, which makes
  led_status.c drive the panel 320x240 via swap_xy so the avatar's left
  side faces the USB-C edge, with the animation at scale 2 so the stock
  centred layout still fits (see build-log-stage-f.md). Build it with
  `tools/board.sh esp32-2432s024-landscape build`; switching orientation
  means flashing the other build.
- `esp32/main/approval_watch.c` / `.h` (new): a standing `/chat/subscribe`
  subscription (via the daemon request channel) that counts pending Muse
  approvals from `approvals.snapshot` events and derives a "Muse is
  working" flag from `agent.status` / `sessions.updated`. Approval ids and
  text are never stored or logged. See the build logs for the design.
- `esp32/main/led_status.c` / `.h`: the ESP32-2432S024 display backend —
  the pending-approval banner (`PENDING: n`), the touch snooze (XPT2046
  PENIRQ only), the `WORKING` indicator row, and the approval buzzer
  (a passive buzzer on GPIO22 via LEDC, with its sound policy and the
  `buzz_*` console bench words). This panel is BGR-ordered; the
  banner's red is written as the raw stored value `0x1F00` for that
  reason (see build-log-stage-c.md).
- `esp32/main/sdk_token_console.c`: one guarded branch in the console
  command dispatcher for the buzzer bench words above (024 only).
- `esp32/main/app.c`, `esp32/main/CMakeLists.txt`: start `approval_watch`
  and link it.
- `esp32/main/noise_control.cpp`: session buffer rework so a large
  `approvals.snapshot` frame fits this PSRAM-less board (shared rx/tf
  buffer, in-place AEAD decrypt, a fixed session pool).
- `esp32/components/muse/muse_chat_session.cpp`: diagnostic logging only
  (event names and approval counts under the `DIAG` tag; no ids or text).
- `esp32/main/epaper_status.c`, `esp32/main/matrix_status.c`: no-op
  `led_status_set_alert_count()` counterparts so those backends link
  (the busy setter itself lives in `led_status.c`). Note: the overlay as
  a whole currently targets the `led_status.c` display backends —
  `approval_watch` also calls `led_status_set_agent_state()`, which the
  e-paper / matrix backends do not provide yet.
