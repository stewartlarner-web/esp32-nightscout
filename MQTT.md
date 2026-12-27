# MQTT status messages

The monitor can send its status to an MQTT broker such as Mosquitto or the one
in Home Assistant. It only sends. Nothing on the broker can mute it, change a
setting or silence an alarm.

## Set-up
1. Open the settings page and find **MQTT status messages**.
2. Tick *Send status to an MQTT broker* and enter the broker's address (its IP
   address is best) and port, usually 1883. Add a user name and password if
   your broker needs them.
3. Press **Save MQTT settings**. The monitor restarts, and the Status line in
   that section should say *connected*.

**Several monitors** can use the same broker. Leave the topic blank and each
one uses a name of its own.

**Encryption:** plain MQTT isn't encrypted, so use a broker on your home
network. If the monitor is somewhere else, turn on WireGuard
(`MIKROTIK-WIREGUARD.md`) and tick *Send only through the WireGuard VPN*. It
then waits for the VPN and never sends over plain Wi-Fi. MQTT over TLS
(port 8883) isn't supported.

## Topics
The settings page shows the exact topic. The automatic one looks like
`nightscout-monitor/a1b2c3`.

| Topic | Contents |
|---|---|
| `.../status` | `online` or `offline`. The broker sets `offline` within about a minute if the monitor loses power or Wi-Fi |
| `.../state` | The JSON below, every minute, and straight away when the sound, an alarm or the reading changes |

The broker keeps the last message on both topics. If `status` is `offline`,
the `state` message is old.

To watch it: `mosquitto_sub -h BROKER -u USER -P PASSWORD -t 'nightscout-monitor/#' -v`

## What's in the state message

| Field | Meaning |
|---|---|
| `muted` | `true` when the alarm sound is off |
| `uptime_s` | Seconds since it started |
| `last_restart` | `power on`, `restart`, `crash`, `watchdog`, `low voltage` or `other` |
| `version`, `board` | Firmware version and board |
| `alarm` | `none`, `URGENT LOW`, `LOW`, `HIGH`, `URGENT HIGH` or `NO DATA` |
| `alarm_snoozed`, `snooze_left_s` | Whether that alarm is snoozed, and for how much longer |
| `sound_fault` | Only there if the speaker output failed to start |
| `reading_age_min`, `reading_stale` | Age of the latest reading, and whether it's too old to trust |
| `glucose`, `unit`, `glucose_mgdl` | Latest reading in your units, and in mg/dL |
| `trend`, `delta`, `reading_time` | Direction, change over 5 minutes, and when it was taken (Unix time) |
| `iob`, `cob` | If your Nightscout provides them |
| `nightscout_ok`, `nightscout_code` | Whether the last fetch worked, and its result code |
| `wifi_ssid`, `wifi_rssi`, `ip` | Wi-Fi name, signal (dBm) and address |
| `vpn` | `off`, `connected` or `not connected` |
| `brightness`, `night_dimmed`, `view` | Screen brightness (0-255), night dimming, and which screen is showing |
| `free_heap`, `min_free_heap` | Free memory now, and the lowest since it started (bytes) |

Untick *Include glucose readings* to leave out `glucose` to `cob`. The alarm
state is always sent, and it does hint at the reading.

Don't use MQTT as your only alarm. The monitor's own alarms don't depend on it.
