# Dashboard: one web page for all your monitors

Shows every monitor that sends to your MQTT broker, and lets you change their
settings and update their firmware from one place. It works on a computer or a
phone.

- **State** comes from MQTT: online or not, latest reading, alarm, sound off,
  Wi-Fi, firmware version and everything else in `MQTT.md`.
- **Settings and firmware** go straight to each monitor's own settings page.
  Nothing sent over MQTT can change a monitor.

It's a hobby display. Don't rely on it for alarms.

## What you need
- A computer that's always on, such as the one running your broker, with
  **Python 3.8 or newer**. Nothing else to install. It must be able to reach
  the broker and the monitors.
- Monitors on firmware **1.0.7 or newer** with MQTT turned on.

## Set-up
1. Copy this `dashboard` folder to that computer.
2. In a terminal, go to the folder and run `python3 dashboard.py`
   (on Windows, `py dashboard.py`).
3. The first time, it asks for your broker's address and login, and for a
   password for the web page.
4. Open `http://COMPUTER-ADDRESS:8080` in a browser. Type any user name, and the
   password you chose.

Monitors appear by themselves. Press **Details** to give one a name. If a
monitor's settings page has a password, you're asked for it once.

To change the broker or the page's password, run `python3 dashboard.py --setup`
and then start it again.

## Start it automatically (Linux or Raspberry Pi)
Run it by hand once first. Then create `/etc/systemd/system/monitors.service`
(change the user and the folder):

```
[Unit]
Description=Nightscout monitor dashboard
After=network-online.target
Wants=network-online.target

[Service]
User=pi
ExecStart=/usr/bin/python3 /home/pi/dashboard/dashboard.py
Restart=always
RestartSec=10

[Install]
WantedBy=multi-user.target
```

Then run `sudo systemctl enable --now monitors`.

## Updating firmware
1. In Arduino IDE pick the board, then Sketch, **Export Compiled Binary**.
2. On the page, choose the `.ino.bin` file. It shows the version and only offers
   monitors with that kind of board.
3. Tick the monitors and press **Update**.

They're updated one at a time. The next one only starts when the one before is
back on MQTT with the new version, and it stops at the first problem. A monitor
can't sound alarms while it updates, so one with a low alarm is left alone.

## Away from home
Use your WireGuard VPN (`MIKROTIK-WIREGUARD.md`) and open the same address.
**Don't forward the port on your router:** the page isn't encrypted.

If a *monitor* is somewhere else and connects through the VPN, the address it
reports is on that other network. Put its tunnel address (such as `10.99.0.2`)
in **Details**.

## If something's wrong
- **"Not connected to the MQTT broker":** the reason is in brackets. Run
  `--setup` to correct the details.
- **A monitor is missing:** check that its settings page says MQTT is
  *connected*, and that the broker login you gave the dashboard may read every topic (`#`).
- **"Can't reach ...":** the computer running the dashboard can't open that
  monitor's settings page. Check it's on the same network.
- **"... isn't ...: something else is using that address":** a monitor's address
  has changed. Clear the address in **Details**.

The passwords you enter are kept in `config.json` in this folder. Keep that file private.
