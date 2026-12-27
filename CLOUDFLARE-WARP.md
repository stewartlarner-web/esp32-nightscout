# Using the monitor through Cloudflare WARP

**WARP can't run on the monitor itself.** Cloudflare's app is only for phones
and computers, and there's no version for an ESP32. Instead, WARP runs on your
phone or laptop, and a small always-on machine at home connects your network
to Cloudflare:

```
phone or laptop with WARP  ->  Cloudflare  ->  cloudflared at home  ->  monitor's settings page
                                                                    ->  MQTT broker
```

The monitor sends its MQTT messages to the broker at home. With WARP on, you
can open the settings page and read the broker from anywhere. Nothing is
opened to the public internet, no port forwarding is needed, and it works
behind CGNAT. Readings and alarms don't depend on any of it.

## You need
- A Cloudflare account with Zero Trust set up. The Free plan is enough.
- An always-on machine at home for `cloudflared`: a Raspberry Pi, NAS, home
  server or Home Assistant box. Some MikroTik routers (ARM, ARM64 or x86) can
  run it in a container, but a separate machine is simpler and MikroTik warns
  that containers can weaken the router's security.
- An MQTT broker at home. It can be on the same machine.

## 1. Prepare the monitor
1. **Set a settings page password first** (user name `admin`).
2. Give the monitor and the broker fixed IP addresses in your router
   (DHCP → Leases → Make Static on a MikroTik). The examples use
   `192.168.88.50` for the monitor and `192.168.88.10` for the broker.
3. Set up MQTT with the broker's address (`MQTT.md`).

## 2. Create the tunnel
1. In the Cloudflare dashboard go to **Networking → Tunnels** and create a tunnel.
2. Run the install command it shows on your always-on machine, and wait for
   the tunnel to show as healthy.
3. Go to **Networking → Routes → Create route → Tunnel CIDR**, pick the
   tunnel, and add `192.168.88.50/32`. Repeat for the broker,
   `192.168.88.10/32`. Adding only these two keeps the rest of your network private.

## 3. Set up WARP on your phone or laptop
1. In Zero Trust, add a device enrolment rule that allows only your own email address.
2. Install Cloudflare's WARP app (called *Cloudflare One Agent* in the phone app
   stores, *Cloudflare One Client* on computers) and sign in to your Zero Trust
   team. The ordinary free WARP mode, without a team, can't reach your home.
3. WARP skips home-style addresses by default, so change that: **Team &
   Resources → Devices → Device profiles → General profiles → Configure →
   Split Tunnels → Manage**. Delete the entry that covers your network
   (`192.168.0.0/16` here), then add back the parts you still want skipped.
   Cloudflare's Split Tunnels page has a calculator for this: enter
   `192.168.0.0/16` as the base and subtract your two addresses.

## 4. Check it
Turn off Wi-Fi on your phone, turn on WARP, and open `http://192.168.88.50`.
Use the IP address, because `nightscout.local` only works at home. Then point
an MQTT app at `192.168.88.10`.

## A monitor in someone else's house
That monitor can't join WARP either, but it can use its built-in WireGuard to
reach your MikroTik (`MIKROTIK-WIREGUARD.md`):
1. Set up WireGuard, then tick *Send only through the WireGuard VPN* in the
   monitor's MQTT section and use the broker's home address.
2. Add a Cloudflare route for the monitor's tunnel address (`10.99.0.2/32`),
   and take it out of the `10.0.0.0/8` split tunnel entry as in step 3.

This needs your home to have a real public IP address, unlike the rest of this guide.

## Cloudflare's own pages
- [Connect an IP/CIDR](https://developers.cloudflare.com/cloudflare-one/networks/connectors/cloudflare-tunnel/private-net/cloudflared/connect-cidr/)
- [Split Tunnels](https://developers.cloudflare.com/cloudflare-one/team-and-resources/devices/cloudflare-one-client/configure/route-traffic/split-tunnels/)
