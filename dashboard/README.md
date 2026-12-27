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
- A web server at home with **PHP 7.4 or newer**. No extensions, database or
  other software. It must be able to reach the broker and the monitors, so a
  web hosting company won't do.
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

## Updating firmware
1. In Arduino IDE pick the board, then Sketch, **Export Compiled Binary**.
2. On the page, choose the `.ino.bin` file. It shows the version and only offers
   monitors with that kind of board.
3. Tick the monitors and press **Update**. Keep the page open until it finishes.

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
- **"Not connected to the MQTT broker":** the reason is in brackets. Correct
  the details in `config.php`.
- **A monitor is missing:** check that its settings page says MQTT is
  *connected*, and that the broker login in `config.php` may read every topic (`#`).
  One with a topic of its own can take a minute to appear.
- **"Can't reach ...":** the web server can't open that
  monitor's settings page. Check it's on the same network.
- **"... isn't ...: something else is using that address":** a monitor's address
  has changed. Clear the address in **Details**.

The passwords you enter are kept in `config.php` and the `data` folder on your server.
Opening those files in a browser shows nothing.
