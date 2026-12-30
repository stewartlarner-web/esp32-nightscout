# Changelog

The firmware version is `FW_VERSION` in `NightscoutMonitor/config.h`. It is
shown at start-up, on the Info screen (tap twice) and on the settings page.

## 1.0.13 - 2026-12-30
- New built-in alarm levels, in mmol/L: urgent low 3.1, low 4.3, high 16.0 and
  urgent high 16.9 (they were 3.0, 3.9, 10.0 and 13.9). A new or wiped monitor
  starts with these. They can still be changed on the settings page.
- A monitor that is already set up keeps the levels saved on it.
- Compiled for both boards; untested on hardware.

## 1.0.12 - 2026-12-28
- New *Remote control over MQTT* on the settings page, off to begin with. The
  web page can then change every setting, play the test sound and install new
  firmware through the broker, without the VPN. Everything is encrypted with a
  key that each monitor makes for itself. See `MQTT.md`.
- A Wi-Fi, broker or VPN change made this way is undone by itself if the
  monitor can't reach the broker again within 5 minutes.
- New firmware, however it's installed, has to work before it's kept. If it
  can't join Wi-Fi, or can't reach the broker or Nightscout when the old
  version could, the monitor goes back to the old version.
- The VPN is still there and works as before.
- Compiled for both boards; untested on hardware.

## 1.0.11 - 2026-12-28
- Restart over MQTT now works during an alarm or a low too. If the alarm still
  applies, it sounds again once the monitor has restarted and fetched a
  reading, even if it had been snoozed.
- Compiled for both boards; untested on hardware.

## 1.0.10 - 2026-12-28
- MQTT can now reach a broker behind a Cloudflare Tunnel: enter an address like
  `wss://mqtt.example.com`. The connection is encrypted, and the certificate
  is checked. Plain MQTT works as before.
- WSS needs about 45 KB of memory. It pauses if that would leave too little
  for fetching readings.
- New *Allow restart over MQTT* setting, off to begin with. The monitor then
  restarts when `reboot` is sent to its command topic, but not during an alarm
  or a low. See `MQTT.md`.
- Compiled for both boards; untested on hardware.

## 1.0.9 - 2026-12-27
- New speaker button next to the clock on every screen: one tap turns the
  alarm sound off, another turns it back on. It's red with a cross while the
  sound is off, and a message confirms each change.
- While an alarm is going, a tap anywhere still just snoozes it, and at night
  the first tap still only wakes the screen.
- If the touch screen was never calibrated, the first tap asks for it (three
  crosses, once), so the button knows where you tapped.
- Compiled for both boards; untested on hardware.

## 1.0.8 - 2026-12-27
- MQTT messages now include `chip_temp_c`, the temperature inside the main
  chip. It isn't room temperature; see `MQTT.md`.
- Also new in the messages: 24-hour average and time in range, start time,
  alarm count and last alarm, Wi-Fi drops and channel, Nightscout failures and
  reason, time since the last good fetch, largest free memory block, and
  battery voltage on the Waveshare board.
- An **MQ** icon at the top of the screen shows the MQTT connection: green when
  connected, grey outline when not. IOB and COB lose their labels when the
  icons leave too little room.
- Compiled for both boards; untested on hardware.

## 1.0.7 - 2026-12-27
- New: MQTT status messages, set up on the settings page. Sends the sound
  mute state, uptime, alarm, latest reading, Wi-Fi, VPN, memory and firmware
  version every minute, and straight away when the sound, an alarm or the
  reading changes. See `MQTT.md`. Off until you turn it on.
- MQTT runs separately from the alarms, so a slow or missing broker can't
  delay them, and it only sends: nothing on the broker can change the monitor.
- MQTT can be sent only through the WireGuard VPN, never over plain Wi-Fi.
- `MIKROTIK-WIREGUARD.md` now covers sending MQTT through the MikroTik.
- Compiled for both boards; untested on hardware.

## 1.0.6 - 2026-12-26
- Fixes the Waveshare ESP32-S3 board restarting over and over as soon as
  the first readings arrived. The graph and reading are drawn off-screen
  first, and TFT_eSPI left the font setting of those off-screen images
  unset, so drawing the graph's labels crashed. The old board didn't
  happen to crash, but now gets the same fix.

## 1.0.5 - 2026-12-20
- Adds the Waveshare ESP32-S3-Touch-LCD-2.8 (IPS screen, capacitive touch).
  The sketch picks the board from Tools > Board, so the same download builds
  for either. The ESP32-32E board works as before.
- On the Waveshare board: sound goes through its audio chip, touch works with
  both the CST328 (V1) and CST3530 (V2) touch chips, and the board stays on if
  USB power drops while a battery is fitted. It has no RGB LED, so alarms use
  the screen and speaker only.
- The supplied TFT_eSPI `User_Setup.h` now covers both boards.
- Firmware upload on the settings page refuses a file built for the other
  board instead of installing it.
- New case for the Waveshare board in `case/waveshare-s3/`.
- Untested on hardware.

## 1.0.4 - 2026-12-19
- New readings no longer clear the screen. Only the reading, arrow, status
  line and graph change, and they're drawn off-screen first and copied over
  in one go, so there's no blank flash. The 24-hour and Info screens also
  update in place. A full redraw now only happens when you change screens,
  an alarm starts or stops, or settings are saved.

## 1.0.3 - 2026-12-19
- Fixes the whole screen flickering. It was being cleared and redrawn after
  every Nightscout check (twice since 1.0.1) and every 20 seconds on the
  24-hour and Info screens. It now redraws only when a new reading, IOB/COB or
  a connection error changes what's shown; the clock and "min ago" update in
  place.

## 1.0.2 - 2026-12-19
- The start-up screens show "Designed by 1550 Networks" and the firmware
  version at the bottom.

## 1.0.1 - 2026-12-19
First numbered release.
- Fetches Nightscout one request at a time, so alarms, sound and touch keep
  working during the 24-hour refresh; network timeouts cut to 6 seconds.
- NO DATA alarm also sounds when no reading has ever arrived (15 minutes after
  start-up or after changing the site address), or when the clock isn't set
  and readings stop.
- Alarm levels that don't make sense (outside 2.0-25.0 mmol/L or 36-450 mg/dL)
  are ignored and the settings page says so.
- Settings page refuses forms sent from other websites, and warns while no
  password is set.
- Fixes: 24-hour screen before the clock is set, partial refresh reported as
  OK, VPN router key/address wiped when left blank, a long press counting as a
  tap in the setup menu, screen overwritten after a firmware update.
