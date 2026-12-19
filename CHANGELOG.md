# Changelog

The firmware version is `FW_VERSION` in `NightscoutMonitor/config.h`. It is
shown at start-up, on the Info screen (tap twice) and on the settings page.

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
