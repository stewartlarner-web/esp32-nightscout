# Remote access to the monitor through your MikroTik (WireGuard)

The monitor connects *out* to your MikroTik over WireGuard, so nothing needs
setting up on the router where the monitor lives. Once connected, you can
open its settings page from your network (or your own VPN) at
**http://10.99.0.2**.

Nightscout readings and alarms do **not** go through the tunnel. They use the
monitor's normal Wi-Fi, so if the VPN is down the monitor still works.

Addresses used below (change them if 10.99.0.x clashes with anything):

| | |
|---|---|
| Tunnel subnet | 10.99.0.0/24 |
| MikroTik tunnel IP | 10.99.0.1 |
| Monitor tunnel IP | 10.99.0.2 |
| WireGuard port | UDP 13231 |

Needs RouterOS 7. Run these in the MikroTik terminal (Winbox → New Terminal).

## 1. Give the router a name you can reach from outside
Skip this if you already have a static IP or your own dynamic DNS.
```
/ip cloud set ddns-enabled=yes
/ip cloud print
```
Note the `dns-name` (something like `abc123def456.sn.mynetname.net`).

## 2. WireGuard interface and tunnel address
```
/interface wireguard add name=wg-monitor listen-port=13231 comment="Nightscout monitor"
/ip address add address=10.99.0.1/24 interface=wg-monitor comment="Nightscout monitor"
```

## 3. Add the monitor as a peer (router makes its keys)
Replace `YOUR-DNS-NAME` with the name from step 1 (host only, no port).
```
/interface wireguard peers add interface=wg-monitor name=nightscout-monitor \
    allowed-address=10.99.0.2/32 private-key=auto \
    client-address=10.99.0.2/32 client-endpoint=YOUR-DNS-NAME \
    comment="Nightscout monitor"
/interface wireguard peers show-client-config [find name=nightscout-monitor]
```
The last command prints a config starting `[Interface]`. Copy all of it.

**Older RouterOS 7 (no `private-key=auto` / `show-client-config`):** make a key pair on any PC with
`wg genkey | tee monitor.key | wg pubkey`, then add the peer with
`public-key="<the public key>"` instead of `private-key=auto ...client-...`, and
type the values into the boxes on the monitor's page by hand
(private key = monitor.key; router public key = `/interface wireguard print`).

## 4. Firewall
Let WireGuard in from the internet. Put this **above** your drop rules:
```
/ip firewall filter add chain=input action=accept protocol=udp dst-port=13231 \
    comment="WireGuard - Nightscout monitor" \
    place-before=[find comment="defconf: drop all not coming from LAN"]
```
If that says "no such item", your rules have different names: run it without
the `place-before=...` part, then drag the new rule above your drop rules in
Winbox (IP → Firewall → Filter Rules).

Make replies from the monitor come back through the tunnel (the monitor only
sends tunnel traffic for 10.99.0.x back over the VPN):
```
/ip firewall nat add chain=srcnat action=masquerade out-interface=wg-monitor \
    comment="Nightscout monitor - traffic to monitor appears from 10.99.0.1"
```
Usually not needed with MikroTik's default firewall, but if you've locked down
forwarding between internal interfaces, also allow access to `wg-monitor`:
```
/ip firewall filter add chain=forward action=accept out-interface=wg-monitor \
    comment="Nightscout monitor - allow access to monitor" \
    place-before=[find comment="defconf: drop all from WAN not DSTNATed"]
```

## 5. On the monitor
1. Open its settings page (http://nightscout.local while you're on the same Wi-Fi).
2. **Set a password first** (Settings page password section). User name is `admin`.
3. In **Remote access (WireGuard)**: tick *Use WireGuard VPN*, paste the config from
   step 3 into the box, and press **Save VPN settings**. It restarts.
4. The Info screen (tap twice) shows `VPN  on - 10.99.0.2` when it's running.

## 6. Check it
On the MikroTik:
```
/interface wireguard peers print detail where name=nightscout-monitor
```
`last-handshake` should be a few seconds/minutes ago. Then from a PC on your
network (or connected to your VPN): `ping 10.99.0.2` and open **http://10.99.0.2**.

## 7. Send MQTT through the VPN (optional)
Use this when the monitor isn't on the same network as your MQTT broker. If
they're on the same network, you don't need it.
1. Get the WireGuard connection working first (step 6).
2. On the settings page, under **MQTT status messages**, enter the broker's
   address on your home network (for example `192.168.88.10`) and tick *Send
   only through the WireGuard VPN*. Save.
3. The Status line there should say *connected through the VPN*.

The broker's machine must use the MikroTik as its gateway, so its replies find
their way back. MikroTik's default firewall allows this traffic. If you've
locked down forwarding between internal interfaces, allow it (change the
address to your broker's):
```
/ip firewall filter add chain=forward action=accept in-interface=wg-monitor \
    dst-address=192.168.88.10 protocol=tcp dst-port=1883 \
    comment="Nightscout monitor - MQTT" \
    place-before=[find comment="defconf: drop all from WAN not DSTNATed"]
```

## Troubleshooting
- **MQTT says "waiting for the VPN to connect":** the tunnel is down; see *No handshake* below.
- **MQTT says "no answer from ...":** check the broker's address and port, that the broker accepts
  connections from other machines, and the firewall rule in step 7.
- **No handshake:** check the DNS name / port, that UDP 13231 is allowed in the input chain,
  and that your MikroTik has a real public IP (not behind your ISP's CGNAT – if the WAN
  address starts 100.64–100.127 it is CGNAT and inbound VPN won't work).
- **Handshake but page won't open:** the masquerade rule (step 4) is missing, or forward
  rules block it.
- **Info screen says "can't find …":** the monitor can't look up the router's DNS name.
- The monitor sends a tiny packet through the tunnel every 25 s so its side stays reachable.
  If the home IP changes, it notices within 30 min and reconnects.
