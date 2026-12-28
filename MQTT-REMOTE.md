# Remote control over MQTT: the format (version 1)

For anyone writing software that controls a monitor over MQTT. To use it from
the web page you don't need any of this; see `MQTT.md`.

Firmware 1.0.12 or later. `BASE` is the monitor's topic, such as
`nightscout-monitor/a1b2c3`. Every message is QoS 0 and never retained; the
monitor ignores retained ones.

| Topic | Direction | Contents |
|---|---|---|
| `BASE/remote` | to the monitor | JSON requests |
| `BASE/remote/reply` | from the monitor | JSON replies |
| `BASE/remote/data` | to the monitor | pieces of a firmware file |

`commands` in `BASE/state` lists `settings` and `update` when the monitor is listening.

## Key
Turning on remote control on the settings page makes a random 32-character
key and shows it once. A broker login without the key can't read or change
anything. The AES key is the 32 raw bytes of `SHA-256("nsmon1" + key text)`.

To pair by program on the home network: `POST /remote` with `action=new`
(form post, same login as the settings page). The reply page contains
`Remote key: <b>KEY</b>`. `action=off` turns it off. Making a new key stops the old one.

## A request
1. Send `{"id":"ab12cd34","op":"hello"}`. `id` is 1-16 letters and digits, new for each request.
2. The reply is `{"id":"ab12cd34","v":1,"nonce":"<32 hex>"}`. A nonce works
   for one request and lasts 5 minutes.
3. Encrypt the request JSON with AES-256-GCM, using 12 random bytes as the IV,
   a 16-byte tag, and this as the additional data:
   `nsmon1|BASE|NONCE|ID|in`
4. Send `{"id":"ab12cd34","op":"run","iv":"<base64>","data":"<base64 of ciphertext + tag>"}`.
   At most 4000 bytes in all.
5. The answer is `{"id":"ab12cd34","iv":"...","data":"..."}`, encrypted the
   same way with `nsmon1|BASE|NONCE|ID|out`.

A plain `{"id":"...","error":"..."}` means it couldn't be read or can't be
done now: `wrong key or old request`, `busy` or `bad request`. Wait 15 seconds
for a reply before trying again with a new `hello`.

## Request JSON
**`{"cmd":"get"}`** answers `{"ok":true,"settings":{...}}`. Secrets are never
sent; `"has":{"secret":true,...}` says which are set.

**`{"cmd":"set","settings":{...}}`** changes only what's listed. Either all of
it is accepted, or nothing changes and the answer is `{"ok":false,"error":"..."}`.
Success is `{"ok":true,"restarting":false}`.

| Names | Values |
|---|---|
| `url`, `secret` | text; `secret` `""` removes it |
| `units` | `mmol` or `mgdl` |
| `ulow`, `low`, `high`, `uhigh` | number, mmol/L or mg/dL |
| `sound`, `flip`, `invert` | true or false |
| `nstart`, `nend` | hour, 0-23 |
| `bday`, `bnight` | 10-255, 1-255 |
| `webpass` | settings page password, at least 6 characters |
| `mqhost`, `mqport`, `mquser`, `mqpass`, `mqtopic`, `mqbg`, `mqcmd`, `mqvpn` | as on the settings page |
| `wgon`, `wgpriv`, `wgaddr`, `wggw`, `wgpub`, `wghost`, `wgport` | as on the settings page |
| `wifi_ssid`, `wifi_pass` | both together; `wifi_pass` `""` for an open network |

The last three rows are connection settings. If one changes, the answer has
`"restarting":true`. The monitor restarts and has 5 minutes to reach the broker
again. If it can't, it puts the old connection settings back and
restarts, and `last_command` in the state says `settings undone: ...`.

**`{"cmd":"test"}`** plays the test alarm sound and answers `{"ok":true}`.

**`{"cmd":"update","size":N,"sha256":"<64 hex>","version":"1.0.13","board":"ESP32-32E"}`**
starts a firmware update. `board` is the state message's `board`. The answer
is `{"ok":true,"chunk":2048,"window":8}` or `{"ok":false,"error":"..."}`.

## Sending the firmware
- The monitor sends plain `{"id":"...","next":OFFSET,"size":N}`: the offset it wants next.
- Send pieces to `BASE/remote/data`: the offset as 4 bytes, big-endian, then
  up to `chunk` bytes. Send in order, no further than `window` pieces past the last `next`.
- `next` comes about every 4 pieces, and is repeated every 3 seconds if
  nothing useful arrives. If it's behind where you are, go back to it.
- The end is `{"id":"...","done":true}` or `{"id":"...","error":"..."}`. After
  120 seconds without data the monitor gives up.
- The file is installed only if the whole of it matches `sha256`. The monitor
  restarts once no alarm is sounding.
- The new version must join Wi-Fi within 10 minutes, and reach the broker and
  Nightscout if the old one could, or the monitor goes back to the old one.
  `last_command` then says `update to 1.0.13 undone: ...`.
- The firmware itself isn't encrypted, but the request that names its
  `sha256` is, so nobody without the key can get a file installed.
  Wait for `version` in a live state message to know which one is running.
