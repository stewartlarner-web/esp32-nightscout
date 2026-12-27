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

To see and manage several monitors on one web page, see `dashboard/README.md`.

## The MQ icon
While MQTT is turned on, the top of the screen shows **MQ**: solid green when
connected to the broker, grey outline when not.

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
| `started_at` | When it started (Unix time) |
| `last_restart` | `power on`, `restart`, `crash`, `watchdog`, `low voltage` or `other` |
| `version`, `board` | Firmware version and board |
| `alarm` | `none`, `URGENT LOW`, `LOW`, `HIGH`, `URGENT HIGH` or `NO DATA` |
| `alarm_snoozed`, `snooze_left_s` | Whether that alarm is snoozed, and for how much longer |
| `alarm_count`, `last_alarm`, `last_alarm_time` | Alarms since it started, and which was the latest and when. The same alarm coming back after a snooze isn't counted again |
| `sound_fault` | Only there if the speaker output failed to start |
| `reading_age_min`, `reading_stale` | Age of the latest reading, and whether it's too old to trust |
| `glucose`, `unit`, `glucose_mgdl` | Latest reading in your units, and in mg/dL |
| `trend`, `delta`, `reading_time` | Direction, change over 5 minutes, and when it was taken (Unix time) |
| `iob`, `cob` | If your Nightscout provides them |
| `readings_24h`, `average_24h` | Number of readings in the last 24 hours, and their average in your units |
| `in_range_pct`, `low_pct`, `high_pct` | Share of the last 24 hours in range, low and high, as on the 24-hour screen |
| `nightscout_ok`, `nightscout_code`, `nightscout_error` | Whether the last fetch worked, its result code, and the reason if it failed |
| `last_fetch_s`, `nightscout_failures` | Seconds since the last good fetch, and failed fetches since it started |
| `wifi_ssid`, `wifi_rssi`, `wifi_channel`, `ip` | Wi-Fi name, signal (dBm), channel and address |
| `wifi_drops`, `mqtt_reconnects` | Times each connection was lost and, for MQTT, made again since it started |
| `vpn` | `off`, `connected` or `not connected` |
| `brightness`, `night_dimmed`, `view` | Screen brightness (0-255), night dimming, and which screen is showing |
| `chip_temp_c` | Temperature inside the main chip (°C), not the room. It normally runs warmer than the room. On the ESP32-32E it can be well off, so only use it to spot changes. `null` if the board can't read it |
| `free_heap`, `min_free_heap`, `largest_free_block` | Free memory now, the lowest since it started, and the biggest single piece (bytes) |
| `battery_v` | Waveshare board only: battery voltage. Only means something with a battery fitted |

Untick *Include glucose readings* to leave out the glucose, trend, IOB, COB and
24-hour fields. The alarm
state is always sent, and it does hint at the reading.

Don't use MQTT as your only alarm. The monitor's own alarms don't depend on it.
