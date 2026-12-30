# Dashboard: one web page for all your monitors

Shows every monitor that sends to your MQTT broker, and lets you change their
settings and update their firmware from one place. It works on a computer or a
phone.

- **State** comes from MQTT: online or not, latest reading, alarm, sound off,
  Wi-Fi, firmware version and everything else in `MQTT.md`.
- **Settings and firmware** go straight to each monitor's own settings page, or
  over MQTT once you turn on remote control (firmware 1.0.12 or newer).
- **Reboot** is sent over MQTT, to monitors on firmware 1.0.10 or newer
  with **Allow restart over MQTT** ticked on their own settings page. It's off
  until you tick it. The page warns you if the monitor has an alarm, because it
  can't sound alarms while it restarts. Firmware 1.0.10 refuses during an alarm;
  1.0.11 and newer allow it.

It's a hobby display. Don't rely on it for alarms.

## What you need
- A web server at home with **PHP 7.4 or newer**. No database or other
  software. WSS and remote control need PHP's `openssl` extension, which nearly
  all servers have. It must be able to reach the broker, and also the monitors
  unless you use remote control.
- Monitors on firmware **1.0.7 or newer** with MQTT turned on.

## Set-up
1. Copy this `dashboard` folder into your web server's folder, often
   `/var/www/html`.
2. Open `config.php` in a text editor. Choose a password for the page and enter
   your broker's address and login. Save it.
3. Let the web server save in the `data` folder. On Debian, Ubuntu or a
   Raspberry Pi: `sudo chown www-data /var/www/html/dashboard/data`
4. Open `http://SERVER-ADDRESS/dashboard/` in a browser and sign in.

If something is missing, the page says what.

Monitors appear by themselves. Press **Rename** to give
each one a name such as Bedroom, so you know which is which. The name is only
used on this page. If a
monitor's settings page has a password, you're asked for it once.

When you install a newer version of the dashboard, keep your `config.php` and
`data` folder.

## Remote control: settings and firmware without the VPN
With this on, the page sends settings and firmware over MQTT, so the web server
doesn't need to reach the monitor. It works the same over WSS.

1. Put firmware **1.0.12 or newer** on the monitor. That one update still goes
   the direct way or over USB.
2. Check the monitor's settings page has a password. Remote control needs one.
3. While the web server can still reach the monitor, open **Details** and press
   **Turn on**. If it can't, turn it on at the monitor's own settings page and
   paste the key it shows under **Enter a key**.

- Each monitor has its own key. Everything sent is encrypted with it, so nobody
  else on the broker can read your passwords or change a monitor.
- **Connection and password**, at the bottom of **Settings**, has its Wi-Fi,
  broker and VPN. The monitor restarts to use a change, and goes back to the old
  settings if it can't reach the broker within 5 minutes. Its MQTT topic can only
  be changed on its own page.
- A monitor without a key, or on older firmware, is still managed the direct way.

## Broker behind a Cloudflare Tunnel (WSS)
In `config.php`, write the broker's address in full:

```
'mqtt_host' => 'wss://mqtt.example.com',
```

- It uses port 443 and the path `/mqtt`. If yours are different, include them:
  `wss://mqtt.example.com:8443/other`. `mqtt_port` isn't used.
- The broker must have a user name and password. Use a long one: anyone who has
  it can read the monitors' messages, and reboot those that allow it.
- Mosquitto needs a WebSockets listener beside the normal one:

  ```
  listener 1883
  listener 9001
  protocol websockets
  allow_anonymous false
  password_file /etc/mosquitto/passwd
  ```

  To let only this page's login send commands, use the access rules in
  `MQTT.md`. Under `user webpage`, **Remove** and
  remote control also need:

  ```
  topic write nightscout-monitor/+/state
  topic write nightscout-monitor/+/status
  topic write nightscout-monitor/+/remote
  topic write nightscout-monitor/+/remote/data
  topic read nightscout-monitor/+/remote/reply
  ```

  The monitors' login needs the opposite for the last three: read `remote` and
  `remote/data`, write `remote/reply`.
- In Cloudflare, point the tunnel's public hostname at `http://localhost:9001`
  (if the tunnel runs on the same computer as Mosquitto), and check that
  WebSockets is turned on under your domain's Network settings. Don't put a Cloudflare
  Access sign-in on it, because the page and the monitors can't sign in there.

If this page and the broker are both on your home network, the plain address
(such as `192.168.88.10`) still works and is quicker, even if the monitors use WSS.

Without remote control, changing settings and updating firmware still need this
web server to reach the monitor itself, on the home network or the VPN.

## Updating firmware
1. In Arduino IDE pick the board, then Sketch, **Export Compiled Binary**.
2. On the page, choose the `.ino.bin` file. It shows the version and only offers
   monitors with that kind of board.
3. Tick the monitors and press **Update**. Keep the page open until it finishes.

They're updated one at a time. The next one only starts when the one before is
back on MQTT with the new version, and it stops at the first problem. A monitor
can't sound alarms while it updates, so one with a low alarm is left alone.

Over MQTT it takes a minute or more, and lost pieces are sent again. The monitor
checks the whole file before using it, and waits until no alarm is sounding
before it restarts.

## Away from home
Remote control replaces the VPN between the web server and the monitors. To open
this page yourself when you're out, use your WireGuard VPN (`MIKROTIK-WIREGUARD.md`) and open the same address.
**Don't forward the port on your router:** the page isn't encrypted.

If a *monitor* is somewhere else and connects through the VPN, the address it
reports is on that other network. Turn on remote control, or put its tunnel
address (such as `10.99.0.2`) in **Details**.

## If something's wrong
- **"Not connected to the MQTT broker":** the reason is in brackets. Correct
  the details in `config.php`.
- **A monitor is missing:** check that its settings page says MQTT is
  *connected*, and that the broker login in `config.php` may read every topic (`#`).
  One with a topic of its own can take a minute to appear.
- **"Can't reach ...":** the web server can't open that
  monitor's settings page. Check it's on the same network, or use remote control.
- **"... didn't answer over MQTT":** check it's online and that remote control is
  still on at its own page. If you use access rules on the broker, check the
  `remote` lines above.
- **"... isn't ...: something else is using that address":** a monitor's address
  has changed. Clear the address in **Details**.

The passwords and remote keys you enter are kept in `config.php` and the `data` folder on your server.
Opening those files in a browser shows nothing.
