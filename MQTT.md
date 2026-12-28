# MQTT status messages

The monitor can send its status to an MQTT broker such as Mosquitto or the one
in Home Assistant. If you allow it, it also accepts one command: restart.
Nothing on the broker can mute it, change a setting or snooze an alarm.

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
then waits for the VPN and never sends over plain Wi-Fi. For a broker behind a
Cloudflare Tunnel, see below. MQTT over TLS (port 8883) isn't supported.

## Broker behind a Cloudflare Tunnel (WSS)
Cloudflare Tunnel doesn't carry plain MQTT to the monitor, but it does carry
MQTT inside a secure WebSocket (WSS).

**On Mosquitto**, add a WebSocket listener beside the normal one, and require a login:
```
allow_anonymous false
password_file /etc/mosquitto/passwd

listener 1883

listener 9001
protocol websockets
```
Create the logins with `sudo mosquitto_passwd -c /etc/mosquitto/passwd monitor`
(leave out `-c` for each one after the first), then restart Mosquitto. The
broker can now be reached from the internet, so use long, random passwords.

**On Cloudflare:**
1. Go to **Networking → Tunnels**, select your tunnel, then **Add route →
   Published application**.
2. Pick a hostname, such as `mqtt.example.com`, and set the Service URL to
   `http://localhost:9001` (or the broker's own address if `cloudflared` runs
   on a different machine).
3. Check that WebSockets is turned on for your domain, on its **Network** page.
4. Don't put a Cloudflare Access login on that hostname. The monitor can't get past it.

**On the monitor**, enter `wss://mqtt.example.com` as the broker address, with
the user name and password. The port box is ignored: WSS uses 443. The path is
`/mqtt`, which suits Mosquitto. If you need others, put them in the address,
like `wss://mqtt.example.com:8443/other`. The Status line should say
*connected securely (WSS)*. The monitor checks the server's certificate and
host name before it sends anything.

A monitor on the same network as the broker can keep using plain MQTT.

| Status line says | Look at |
|---|---|
| the web server didn't pass it on (code 502) | Is Mosquitto running, and is the Service URL right? |
| ... (code 530) | Is the tunnel running? |
| ... (code 403 or 302) | A Cloudflare Access or security rule is blocking it |
| couldn't trust the certificate | Is the host name spelled right? |
| paused - not enough free memory | WSS needs about 45 KB. It gives way so readings and alarms keep working, and tries again by itself |

## Restart over MQTT
Tick *Allow restart over MQTT* on the settings page. It's off to begin with,
and needs a user name and password. Then send `reboot` to `.../command`:
```
mosquitto_pub -h BROKER -u USER -P PASSWORD -t nightscout-monitor/a1b2c3/command -m reboot
```
Never send it with the retain option (`-r`). The monitor ignores retained
commands, because they would come back after every restart.

It works during alarms too, and is only refused in the first minute after
starting. The monitor can't sound alarms while it restarts. Snoozes are
forgotten, so if glucose is still low or high, the alarm starts again as soon
as the monitor has fetched a reading. If the sound was off, it stays off.

**Who can send it:** anyone who can log in to the broker, unless you limit
them. To let only the web page's login send commands, save this as
`/etc/mosquitto/acl` and add `acl_file /etc/mosquitto/acl` to the Mosquitto settings:
```
user monitor
topic write nightscout-monitor/+/state
topic write nightscout-monitor/+/status
topic read nightscout-monitor/+/command

user webpage
topic read nightscout-monitor/#
topic write nightscout-monitor/+/command
```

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
| `.../command` | Send `reboot` here, if you've allowed it (see above) |

The broker keeps the last message on `status` and `state`. If `status` is `offline`,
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
| `commands` | What `.../command` accepts now: `["reboot"]`, or empty if it isn't allowed |
| `last_command` | What came of the last command, such as `reboot accepted` or `reboot refused: just started` |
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
