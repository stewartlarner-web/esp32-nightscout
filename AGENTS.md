# AGENTS.md

Guidance for AI coding agents (and people) changing this sketch.

## What this is

A bedside Nightscout glucose monitor for the LCDwiki 2.8" ESP32-32E touchscreen
board (E32R28T / E32R28T-1). It shows the current reading, trend, a graph and
24-hour stats, and it sounds alarms through the board's speaker.

It is a hobby display, not a medical device. Someone may sleep next to it and
rely on it to wake them for a low. Treat every change with that in mind.

## Layout

| Path | What it is |
|---|---|
| `NightscoutMonitor/NightscoutMonitor.ino` | Empty on purpose; the Arduino IDE needs it to open the sketch |
| `NightscoutMonitor/NightscoutMonitor_main.cpp` | All of the code |
| `NightscoutMonitor/mqtt.h` | MQTT client, plain or over a secure WebSocket (no Arduino code in it, so it can be tested on a PC against mosquitto) |
| `NightscoutMonitor/mqtt_remote.h` | Settings and firmware over MQTT: encryption and message handling (no Arduino code either) |
| `NightscoutMonitor/config.h` | Pins, timings, defaults, compile-time switches |
| `TFT_eSPI_User_Setup/User_Setup.h` | Screen setup the user copies into the TFT_eSPI library |
| `README.md` | Install and use instructions for the user |
| `MIKROTIK-WIREGUARD.md` | Remote access setup on the user's MikroTik router |
| `MQTT.md` | MQTT set-up, topics and fields |
| `MQTT-REMOTE.md` | Message format for remote control, shared with the web page |
| `dashboard/` | Web page for all the monitors, run on a home web server (plain PHP 7.4+, no database, `openssl` for WSS and remote control; nothing runs between page requests, so state comes from the broker's kept messages) |

## Hardware (don't change without a reason)

- Board: ESP32-32E with a 2.8" 240x320 SPI panel and an XPT2046 resistive touch controller.
- Screen driver: `ILI9341_2_DRIVER` is the default and right for most of these
  boards. `ILI9341_DRIVER`, then `ST7789_DRIVER` (E32R28T-1), are fallbacks. Keep the
  "try them in this order" comments in `User_Setup.h`.
- Screen pins (HSPI): MISO 12, MOSI 13, SCLK 14, CS 15, DC 2, RST -1. SPI at 27 MHz.
- Touch (own SPI): SCK 25, MOSI 32, MISO 39, CS 33, IRQ 36.
- Backlight 21 (PWM, driven by the sketch), speaker DAC 26, amplifier enable 4
  (LOW = on), RGB LED 22/16/17 (common anode, LOW = on).
- The `#error` check near the top of the main file stops a build with the
  wrong TFT_eSPI setup. Keep it.

Second board (from 1.0.5): **Waveshare ESP32-S3-Touch-LCD-2.8**, chosen
automatically when the build target is ESP32-S3 (`BOARD_WAVESHARE_S3` in
`config.h`; `User_Setup.h` branches on `CONFIG_IDF_TARGET_ESP32S3` too).
- ST7789 IPS, 240x320: MOSI 45, SCLK 40, CS 42, DC 41, RST 39, backlight 5. Inverted by default.
- Capacitive touch on I2C (SDA 1, SCL 3, INT 4, RST 2): CST328 at 0x1A (V1)
  or CST3530 at 0x58 (V2), detected at start-up. Uses the same 3-point calibration.
- Sound: PCM5101 I2S DAC (BCLK 48, LRCK 38, DIN 47) fed by an audio task; no amp enable pin.
- Power hold 7 (HIGH = stay on from battery). No RGB LED.
- Board: ESP32S3 Dev Module, 16 MB flash, OPI PSRAM, USB CDC on boot enabled, same partition scheme.
- Keep both boards building. Put board-only code behind `#if BOARD_WAVESHARE_S3`.

## Build and delivery

- The user builds with the **Arduino IDE**, not PlatformIO. The deliverable is a
  zip of this folder. The older PlatformIO project is retired.
- Board: **ESP32 Dev Module**. esp32 core **2.0.17** is the known-good version
  (the WireGuard library and TFT_eSPI both work with it). Code that touches the
  core API must still compile on 3.x where there's already an
  `ESP_ARDUINO_VERSION_MAJOR` branch.
- Partition scheme: the code has firmware upload on the settings page, which
  needs **Minimal SPIFFS (1.9MB APP with OTA)**. With **Huge APP (3MB No OTA)**
  everything else works and the page reports that updates need the other scheme.
  Keep the binary under 1.9 MB.
- Libraries: TFT_eSPI (Bodmer), XPT2046_Touchscreen (Paul Stoffregen),
  ArduinoJson **7**, WiFiManager (tzapu), WireGuard-ESP32 (Kenta Ida, only when
  `ENABLE_WIREGUARD` is 1).
- Compile both boards before delivering. The Arduino download servers may be
  blocked in the agent workspace, but the esp32 core 2.0.17 zip, the
  esp-2021r2-patch5 compilers and the libraries all download from github.com.
  You still can't flash or run it: say plainly that a release is untested on
  hardware, and tell the user what to check after uploading.
- Every delivery: update `README.md` if setup steps change, rezip the whole
  folder with the same structure, and keep the `.ino` file name matching its folder.
- **Versioning:** every release bumps `FW_VERSION` in `config.h` by one patch
  number (1.0.1, 1.0.2, 1.0.3, ...), adds a dated entry to `CHANGELOG.md`, and
  the zip is named `NightscoutMonitor-X.Y.Z.zip`. Commit the release as
  "Release X.Y.Z". One version per release, not per commit.

## Features that must keep working

- **Settings page** (`http://nightscout.local` or the IP on the Info screen):
  Nightscout URL and token, units, alarm levels, sound on/off, night hours,
  brightness, screen flip, test sound, forget Wi-Fi, password, firmware update,
  WireGuard settings, MQTT settings. Settings persist in `Preferences` (NVS); don't rename
  existing keys or users lose their setup.
- **Setup flows**: WiFiManager hotspot `Nightscout-Monitor`, on-screen Wi-Fi
  chooser, touch calibration, 3-second hold for the setup menu.
- **Alarms**: urgent low, low, high, urgent high and no data (stale), with
  speaker, flashing border and LED. Tap to snooze; snoozing urgent also snoozes
  its non-urgent partner.
- **Speaker button** (from 1.0.9): one tap next to the clock, on every screen,
  turns the sound off or on. It must always show when the sound is off. A tap
  during an alarm snoozes, wherever it lands; it never turns the sound off.
- **MQTT** (from 1.0.7): all network work stays in `mqttTask`; `loop()` only
  builds the message. `reboot` on `<topic>/command` is off
  by default, needs a login, is never obeyed if retained, and is allowed during
  alarms because the user asked. With "only through the VPN" ticked it must never
  fall back to plain Wi-Fi. WSS
  checks the certificate, and gives its memory back if Nightscout is short of
  it. Don't rename the JSON fields listed in `MQTT.md`.
- **Remote control over MQTT** (from 1.0.12, asked for by the user so the VPN isn't
  needed): `MQTT-REMOTE.md` is the format; the web page depends on it, so don't
  change it without a new version number. It needs the monitor's own key, a settings page
  password and an MQTT login. Secrets are never sent back. `mqttTask` decrypts
  and writes firmware; only `loop()` touches `cfg`. Check a whole request before
  changing anything.
- **Undoing what doesn't work** (from 1.0.12): new firmware isn't accepted until
  `fwKeep()`, and new connection settings not until `trialClear()`. Restart with
  `restartNow()`, never `ESP.restart()`, or new firmware is thrown away. A
  new connection setting must go into all four of `getConnection`,
  `putConnection`, `copyConnection` and `sameConnection`.
- **Dashboard** (`dashboard/`): reads state from MQTT. Settings and firmware go
  over MQTT (class `Remote`, AES-256-GCM with a key per monitor) when a key is saved
  and the state message's `commands` list contains `settings` or `update`,
  otherwise over HTTP through the monitor's settings page. Keep both ways working.
  `reboot` goes to `<topic>/command`, only when `commands` contains it. Nothing it
  sends is retained. Keys and passwords never go to the browser. The broker address is
  read the same way in both places: a plain host, or `wss://host[:port][/path]`
  with 443 and `/mqtt` as defaults. It depends on the `/save` form's field names, the
  "Sends to <b>topic/state</b>" line (how it checks it has the right monitor),
  `class=ok` messages, and the "Running version <b>" text (how it reads a
  firmware file's version). Change those in both places.
- **Night mode**: dims between the configured hours; a tap wakes it for
  `WAKE_SECONDS`; an active alarm always turns the backlight and LED back on.

## Safety rules

- **Never weaken low alarms.** Don't lower their volume, lengthen their repeat
  or snooze times, raise the stale timeout, let night mode or "sound off"
  hide them visually, or make them easier to dismiss, unless the user asks for
  that specific change in their own words. When unsure, choose the louder,
  more frequent option.
- Alarms must not depend on the network beyond fetching readings. Stale data
  must raise the "no data" alarm, not show an old number as current.
- Nothing that blocks for long (HTTP, DNS, WireGuard, OTA) may stop the alarm
  loop. Keep timeouts short.
- **Any remote access needs a password.** The settings page and firmware upload
  must require the `admin` password before they're reachable from outside the
  home network (WireGuard or anything added later). Don't add a remote feature
  that works with a blank password, and don't log or show secrets (tokens, API
  secret, WireGuard keys, the MQTT password, the page password).
  The one exception is the remote control key, shown once when it is made.
- Escape user values put into HTML (`htmlEsc`).
- The Nightscout connection is TLS without certificate checks. Don't claim it's
  verified.

## Style

- Plain C++ in Arduino style, in the existing files. Don't split into many files
  or add libraries without a good reason; each one is a manual install for the user.
- Tunables go in `config.h` with a short comment.
- Messages shown to the user (screen, settings page, README) are short plain
  English for a non-programmer, UK spelling.
