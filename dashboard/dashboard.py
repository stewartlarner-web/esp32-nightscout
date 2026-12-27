#!/usr/bin/env python3
"""Nightscout Monitor dashboard: one web page for all your monitors.

It reads each monitor's state from the MQTT broker, and changes settings or
updates firmware through the monitor's own settings page. The monitors never
take orders from MQTT.

Needs Python 3.8 or newer and nothing else. See README.md.
"""
import argparse
import base64
import getpass
import hashlib
import hmac
import html
import http.client
import ipaddress
import json
import os
import re
import socket
import struct
import sys
import threading
import time
from html.parser import HTMLParser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlencode, urlsplit

HERE = os.path.dirname(os.path.abspath(__file__))
STALE_MINUTES = 15            # same as STALE_MINUTES in the sketch
QUIET_SECONDS = 180           # online monitors send every minute; flag one that has stopped
MAX_FIRMWARE = 0x1E0000       # app partition size with "Minimal SPIFFS"
RESTART_WAIT = 180            # how long to wait for a monitor to come back after an update
CHIPS = {0: "ESP32-32E", 9: "ESP32-S3-Touch-LCD-2.8"}   # chip id in the file -> "board" in the MQTT data
ALARMS = {"URGENT LOW": "Urgent low", "LOW": "Low", "HIGH": "High", "URGENT HIGH": "Urgent high", "NO DATA": "No data"}


class Problem(Exception):
    """Something to tell the user. kind="password" asks for the monitor's password."""
    def __init__(self, text, kind="error"):
        super().__init__(text)
        self.kind = kind


# ---------------------------------------------------------------------------
#  Saved configuration
# ---------------------------------------------------------------------------
class Config:
    def __init__(self, path):
        self.path = path
        self.lock = threading.RLock()
        self.data = {}
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                self.data = json.load(f)
        self.data.setdefault("monitors", {})

    def save(self):
        with self.lock:
            tmp = self.path + ".tmp"
            # it holds passwords, so only this user may read it
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                json.dump(self.data, f, indent=2)
            os.replace(tmp, self.path)

    def monitor(self, mid):
        with self.lock:
            return dict(self.data["monitors"].get(mid, {}))

    def set_monitor(self, mid, **values):
        with self.lock:
            m = self.data["monitors"].setdefault(mid, {})
            for k, v in values.items():
                if v:
                    m[k] = v
                else:
                    m.pop(k, None)
            if not m:
                del self.data["monitors"][mid]
            self.save()


def hash_password(password, salt):
    return hashlib.pbkdf2_hmac("sha256", password.encode(), bytes.fromhex(salt), 200000).hex()


def setup(cfg):
    def ask(text, default=""):
        got = input(f"{text}{f' [{default}]' if default != '' else ''}: ").strip()
        return got or str(default)

    def ask_port(text, default):
        while True:
            got = ask(text, default)
            if got.isdigit() and 0 < int(got) < 65536:
                return int(got)
            print("  A port is a number from 1 to 65535.")

    old = cfg.data
    print("\nMQTT broker (the same details you put in the monitors)")
    host = ""
    while not host:
        host = ask("  Broker address", old.get("mqtt_host", ""))
    port = ask_port("  Port", old.get("mqtt_port", 1883))
    user = ask("  User name (Enter for none)", old.get("mqtt_user", ""))
    password = ""
    if user:
        keep = old.get("mqtt_pass") and user == old.get("mqtt_user")
        password = getpass.getpass("  Password" + (" (Enter to keep the saved one)" if keep else "") + ": ")
        if keep and not password:
            password = old["mqtt_pass"]

    print("\nThis web page")
    web_port = ask_port("  Port", old.get("web_port", 8080))
    while True:
        first = getpass.getpass("  Choose a password for the page (8 characters or more)"
                                + (" (Enter to keep the saved one)" if old.get("web_hash") else "") + ": ")
        if not first and old.get("web_hash"):
            break
        if len(first) < 8:
            print("  Too short.")
        elif first != getpass.getpass("  Repeat it: "):
            print("  They didn't match.")
        else:
            old["web_salt"] = os.urandom(16).hex()
            old["web_hash"] = hash_password(first, old["web_salt"])
            break
    old.update(mqtt_host=host, mqtt_port=port, mqtt_user=user, mqtt_pass=password, web_port=web_port)
    cfg.save()
    print(f"\nSaved in {cfg.path}")


# ---------------------------------------------------------------------------
#  Small MQTT 3.1.1 client: subscribes to everything, reconnects by itself
# ---------------------------------------------------------------------------
class Mqtt(threading.Thread):
    KEEPALIVE = 30
    MAX_PACKET = 1 << 20

    def __init__(self, host, port, user, password, on_message):
        super().__init__(daemon=True, name="mqtt")
        self.addr = (host, port)
        self.user, self.password = user, password
        self.on_message = on_message
        self.connected = False
        self.text = "connecting"
        self.sock = None
        self.lock = threading.Lock()

    @staticmethod
    def _str(s):
        b = s.encode()
        return struct.pack(">H", len(b)) + b

    def _send(self, first, body=b""):
        n, length = len(body), b""
        while True:
            n, b = n >> 7, n & 0x7F
            length += bytes([b | (0x80 if n else 0)])
            if not n:
                break
        with self.lock:
            if not self.sock:
                raise OSError("not connected")
            self.sock.sendall(bytes([first]) + length + body)

    def publish(self, topic, payload, retain=False):
        self._send(0x31 if retain else 0x30, self._str(topic) + payload)

    def _exact(self, n):
        buf = b""
        while len(buf) < n:
            part = self.sock.recv(n - len(buf))
            if not part:
                raise OSError("connection lost")
            buf += part
        return buf

    def _packet(self):
        first = self._exact(1)[0]
        n = shift = 0
        while True:
            b = self._exact(1)[0]
            n |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                break
            if shift > 21:
                raise OSError("the server's reply isn't MQTT")
        if n > self.MAX_PACKET:                 # someone else's big message: read past it
            while n:
                n -= len(self._exact(min(n, 65536)))
            return 0, b""
        return first, self._exact(n)

    def _session(self):
        self.sock = socket.create_connection(self.addr, timeout=10)
        self.sock.settimeout(self.KEEPALIVE * 1.5)
        flags = 0x02 | (0x80 if self.user else 0) | (0x40 if self.user and self.password else 0)
        body = self._str("MQTT") + bytes([4, flags]) + struct.pack(">H", self.KEEPALIVE)
        body += self._str("nsdash-" + os.urandom(5).hex())
        if flags & 0x80:
            body += self._str(self.user)
        if flags & 0x40:
            body += self._str(self.password)
        self._send(0x10, body)
        first, ack = self._packet()
        if first != 0x20 or len(ack) != 2:
            raise OSError("the server's reply isn't MQTT")
        if ack[1] in (4, 5):
            raise OSError("the broker refused the user name or password")
        if ack[1]:
            raise OSError("the broker refused the connection")
        # "#" also finds monitors that have been given a topic of their own
        self._send(0x82, b"\x00\x01" + self._str("#") + b"\x00")

        stop = threading.Event()

        def ping():
            while not stop.wait(self.KEEPALIVE / 2):
                try:
                    self._send(0xC0)
                except OSError:
                    return
        threading.Thread(target=ping, daemon=True).start()
        try:
            while True:
                first, body = self._packet()
                if first >> 4 == 9:
                    if body[2:3] == b"\x80":
                        raise OSError("the broker doesn't let this user read the topics")
                    self.connected, self.text = True, "connected"
                elif first >> 4 == 3 and len(body) >= 2:
                    n = struct.unpack(">H", body[:2])[0]
                    at = 2 + n + (2 if first & 0x06 else 0)
                    try:
                        self.on_message(body[2:2 + n].decode("utf-8", "replace"), body[at:], bool(first & 1))
                    except Exception as e:                  # one odd message must not end the connection
                        print("Skipped a message:", repr(e), file=sys.stderr)
        finally:
            stop.set()

    def run(self):
        wait = 2
        while True:
            try:
                self._session()
            except socket.gaierror:
                why = "can't find " + self.addr[0]
            except (socket.timeout, ConnectionRefusedError):
                why = "no answer from %s:%d" % self.addr
            except OSError as e:
                why = str(e)
            if self.connected:
                wait = 2
            self.connected, self.text = False, why
            print("MQTT:", why, file=sys.stderr)
            with self.lock:
                if self.sock:
                    self.sock.close()
                self.sock = None
            time.sleep(wait)
            wait = min(30, wait * 2)


# ---------------------------------------------------------------------------
#  What the monitors have told us
# ---------------------------------------------------------------------------
def number(v):
    return v if isinstance(v, (int, float)) and not isinstance(v, bool) else None


def ago(seconds):
    m = int(seconds // 60)
    if m < 1:
        return "just now"
    if m < 60:
        return f"{m} min ago"
    if m < 48 * 60:
        return f"{m // 60} h {m % 60} min ago"
    return f"{m // 1440} days ago"


class Monitors:
    def __init__(self, cfg):
        self.cfg = cfg
        self.lock = threading.RLock()
        self.changed = threading.Condition(self.lock)
        self.states = {}      # topic -> {"state", "sent", "live"}
        self.status = {}      # topic -> "online" / "offline" (other devices use /status too)

    def on_message(self, topic, payload, retained):
        mid, _, leaf = topic.rpartition("/")
        if not mid or leaf not in ("state", "status"):
            return
        now = time.time()
        with self.changed:
            if leaf == "status":
                text = payload.decode("utf-8", "replace")
                if text in ("online", "offline") and (mid in self.status or len(self.status) < 5000):
                    self.status[mid] = text
                elif not payload:
                    self.status.pop(mid, None)
            elif not payload:
                self.states.pop(mid, None)
            else:
                try:
                    s = json.loads(payload, parse_constant=lambda c: None)
                except ValueError:
                    return
                # only this sketch sends all of these; skip anything else that ends in /state
                if (not isinstance(s, dict) or number(s.get("uptime_s")) is None or not isinstance(s.get("muted"), bool)
                        or not all(isinstance(s.get(k), str) for k in ("version", "board", "alarm"))):
                    return
                sent = now
                if retained:         # an old message the broker kept: work out when it was sent
                    start, up = number(s.get("started_at")), number(s["uptime_s"])
                    sent = min(now, start + up) if start and up is not None else None
                self.states[mid] = {"state": s, "sent": sent, "live": None if retained else now}
            self.changed.notify_all()

    def ids(self):
        with self.lock:
            return list(self.states)

    def get(self, mid):
        with self.lock:
            if mid not in self.states:
                raise Problem("That monitor isn't on the broker any more.")
            return self.states[mid]["state"]

    def name(self, mid):
        return self.cfg.monitor(mid).get("name") or mid.rpartition("/")[2]

    def address(self, mid):
        """Where the monitor's settings page is, or None."""
        own = self.cfg.monitor(mid).get("host")
        if own:
            return own
        with self.lock:
            ip = self.states.get(mid, {}).get("state", {}).get("ip")
        try:
            a = ipaddress.IPv4Address(str(ip))
        except ValueError:
            return None
        # the page's password goes to this address, so never one out on the internet
        return str(a) if a.is_private and not (a.is_loopback or a.is_unspecified or a.is_link_local) else None

    def view(self, mid, broker_ok):
        with self.lock:
            rec = self.states[mid]
            status = self.status.get(mid)
        s, now = rec["state"], time.time()
        silent = now - rec["sent"] if rec["sent"] else None
        if status == "offline":
            link = "offline"
        elif not broker_ok or status != "online" or silent is None or silent > QUIET_SECONDS:
            link = "quiet"
        else:
            link = "online"

        age = None
        if number(s.get("reading_time")):
            age = max(0, now - s["reading_time"])
        elif number(s.get("reading_age_min")) is not None and silent is not None:
            age = s["reading_age_min"] * 60 + silent
        stale = link != "online" or age is None or age >= STALE_MINUTES * 60 or bool(s.get("reading_stale"))

        issues = []

        def issue(level, text):
            issues.append({"level": level, "text": text})
        last = f" Last heard {ago(silent)}." if silent is not None else ""
        if link == "offline":
            issue("critical", "Offline: no power, no Wi-Fi or no VPN." + last)
        elif link == "quiet":
            issue("critical", "Not sending updates." + last)
        alarm = ALARMS.get(s["alarm"])
        if alarm and link == "online":
            text = alarm + " alarm"
            if s.get("alarm_snoozed"):
                text += f", snoozed for {max(1, round((number(s.get('snooze_left_s')) or 0) / 60))} more min"
            issue("warning" if s["alarm"] == "HIGH" else "critical", text)
        if s.get("sound_fault"):
            issue("critical", "The speaker isn't working")
        if s["muted"]:
            issue("critical", "Alarm sound is off")
        if link == "online":
            if s.get("nightscout_ok") is False:
                issue("warning", f"Can't get readings from Nightscout: {s.get('nightscout_error') or 'no reply'}")
            elif stale and s["alarm"] != "NO DATA":
                issue("warning", "Its latest reading is old")
            rssi = number(s.get("wifi_rssi"))
            if rssi is not None and rssi < -80:
                issue("warning", "Weak Wi-Fi signal")
            up = number(s["uptime_s"]) or 0
            if s.get("last_restart") in ("crash", "watchdog", "low voltage") and up < 86400:
                issue("warning", f"Restarted by itself {ago(up)} ({s['last_restart']})")
        own = self.cfg.monitor(mid)
        return {"id": mid, "name": self.name(mid), "link": link, "age_s": age, "stale": stale, "issues": issues,
                "address": self.address(mid), "own_address": own.get("host", ""),
                "has_password": bool(own.get("password")), "state": s}


# ---------------------------------------------------------------------------
#  Talking to a monitor's own settings page
# ---------------------------------------------------------------------------
class FormReader(HTMLParser):
    """Collects the boxes in the settings page's /save form."""
    def __init__(self):
        super().__init__()
        self.inside = False
        self.select = None
        self.fields = {}

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if tag == "form":
            self.inside = a.get("action") == "/save"
        elif not self.inside:
            return
        elif tag == "input" and a.get("name"):
            if a.get("type") == "checkbox":
                self.fields[a["name"]] = "checked" in a
            else:
                self.fields[a["name"]] = a.get("value") or ""
        elif tag == "select":
            self.select = a.get("name")
        elif tag == "option" and self.select and ("selected" in a or self.select not in self.fields):
            self.fields[self.select] = a.get("value") or ""

    def handle_endtag(self, tag):
        if tag == "form":
            self.inside = False
        elif tag == "select":
            self.select = None


TEXT_FIELDS = ("url", "secret", "units", "ulow", "low", "high", "uhigh", "nstart", "nend", "bday", "bnight")
TICK_FIELDS = ("sound", "flip", "invert")


class MonitorPage:
    def __init__(self, monitors, mid):
        self.mid = mid
        self.name = monitors.name(mid)
        self.host = monitors.address(mid)
        if not self.host:
            raise Problem(f"{self.name} hasn't said where its settings page is. Enter its address under Details.")
        self.password = monitors.cfg.monitor(mid).get("password", "")

    def request(self, method, path, body=None, content_type=None, timeout=20, progress=None):
        head = {}
        if self.password:
            head["Authorization"] = "Basic " + base64.b64encode(("admin:" + self.password).encode()).decode()
        if content_type:
            head["Content-Type"] = content_type
        conn = http.client.HTTPConnection(self.host, timeout=timeout)
        try:
            conn.putrequest(method, path)
            for k, v in head.items():
                conn.putheader(k, v)
            if body is not None:
                conn.putheader("Content-Length", str(len(body)))
            conn.endheaders()
            for at in range(0, len(body or b""), 8192):
                conn.send(body[at:at + 8192])
                if progress:
                    progress(min(100, (at + 8192) * 100 // len(body)))
            r = conn.getresponse()
            code, text = r.status, r.read(200000).decode("utf-8", "replace")
        except (OSError, http.client.HTTPException) as e:
            raise Problem(f"Can't reach {self.name} at {self.host}. Is it on, and can this computer reach it?") from e
        finally:
            conn.close()
        if code == 401:
            raise Problem(f"{self.name} needs its settings page password." if not self.password else
                          f"{self.name} didn't accept the saved password.", "password")
        if code != 200:
            raise Problem(f"{self.name} answered with error {code}.")
        return text

    def read(self):
        """Its settings, after checking the address really is this monitor."""
        page = self.request("GET", "/")
        if f"Sends to <b>{html.escape(self.mid, quote=False)}/state</b>" not in page.replace("&quot;", '"'):
            raise Problem(f"{self.host} isn't {self.name}: something else is using that address. Nothing was changed.")
        form = FormReader()
        form.feed(page)
        fields = {k: form.fields[k] for k in TEXT_FIELDS + TICK_FIELDS if k in form.fields}
        if not {"units", "sound", "flip", "invert"} <= fields.keys():
            raise Problem(f"{self.name}'s settings page isn't one this dashboard knows.")
        return {"fields": fields, "open": "<b>No password set.</b>" in page}

    @staticmethod
    def message(page):
        m = re.search(r"<div class=ok>(.*?)</div>", page, re.S)
        return html.unescape(m.group(1)) if m else ""

    def save(self, changes):
        now = self.read()["fields"]
        # Send what changed plus what the monitor can't do without: a tick box
        # that is left out means "off". Alarm levels left out stay exactly as they are.
        send = {"units": now["units"]}
        for k in TEXT_FIELDS:
            if k in changes and k in now and str(changes[k]).strip() != now[k]:
                send[k] = str(changes[k]).strip()
        for k in TICK_FIELDS:
            if (changes[k] is True) if k in changes else now[k]:
                send[k] = "on"
        reply = self.request("POST", "/save", urlencode(send).encode(), "application/x-www-form-urlencoded")
        after = self.read()
        after["message"] = self.message(reply) or "Saved."
        return after

    def test_sound(self):
        self.read()
        return self.message(self.request("POST", "/test", b"", "application/x-www-form-urlencoded"))

    def upload(self, data, progress):
        edge = "nsdash" + os.urandom(12).hex()
        body = (f'--{edge}\r\nContent-Disposition: form-data; name="fw"; filename="NightscoutMonitor.ino.bin"\r\n'
                "Content-Type: application/octet-stream\r\n\r\n").encode() + data + f"\r\n--{edge}--\r\n".encode()
        reply = self.request("POST", "/update", body, "multipart/form-data; boundary=" + edge, 60, progress)
        if "Firmware updated" not in reply:
            raise Problem(self.message(reply) or f"{self.name} didn't accept the file.")


# ---------------------------------------------------------------------------
#  Firmware
# ---------------------------------------------------------------------------
def check_firmware(data):
    if len(data) < 1000 or data[0] != 0xE9:
        raise Problem("That isn't a firmware file. Use the one ending .ino.bin from Export Compiled Binary.")
    chip = CHIPS.get(struct.unpack("<H", data[12:14])[0])
    version = re.search(rb"Running version <b>([0-9]+(?:\.[0-9]+)+)</b>", data)
    if not chip or not version:
        raise Problem("That isn't Nightscout Monitor firmware. Use the file ending .ino.bin, "
                      "not the bootloader, partitions or merged one.")
    if len(data) > MAX_FIRMWARE:
        raise Problem("That file is too big for the monitors.")
    return {"board": chip, "version": version.group(1).decode(), "size": len(data)}


class Updater:
    """Updates one monitor at a time and stops at the first problem."""
    def __init__(self, monitors):
        self.monitors = monitors
        self.lock = threading.Lock()
        self.info = self.data = None
        self.steps = []
        self.busy = False

    def load(self, data):
        info = check_firmware(data)
        with self.lock:
            if self.busy:
                raise Problem("Wait for the update that's running to finish.")
            self.info, self.data, self.steps = info, data, []

    def view(self):
        with self.lock:
            return {"file": self.info, "busy": self.busy, "steps": [dict(s) for s in self.steps]}

    def start(self, ids):
        with self.lock:
            if self.busy:
                raise Problem("An update is already running.")
            if not self.info:
                raise Problem("Choose a firmware file first.")
            for mid in ids:
                if self.monitors.get(mid)["board"] != self.info["board"]:
                    raise Problem(f"That file is for the other kind of board, not {self.monitors.name(mid)}.")
            if not ids:
                raise Problem("Choose at least one monitor.")
            self.busy = True
            self.steps = [{"id": m, "name": self.monitors.name(m), "result": "waiting", "text": "Waiting"} for m in ids]
        threading.Thread(target=self._run, args=(self.data, self.info["version"]), daemon=True).start()

    def _set(self, step, result, text):
        with self.lock:
            step.update(result=result, text=text)

    def _run(self, data, version):
        failed = False
        try:
            for step in self.steps:
                if failed:
                    self._set(step, "skipped", "Not started, because the one before had a problem")
                    continue
                try:
                    self._one(step, data, version)
                except Problem as e:
                    failed = True
                    self._set(step, "failed", str(e))
                except Exception as e:
                    failed = True
                    print("Update:", repr(e), file=sys.stderr)
                    self._set(step, "failed", "Something went wrong. Check the monitor's screen.")
        finally:
            with self.lock:
                self.busy = False

    def _one(self, step, data, version):
        mid = step["id"]
        self._set(step, "running", "Checking")
        if self.monitors.get(mid)["alarm"] in ("LOW", "URGENT LOW"):
            raise Problem("Not updated: it has a low alarm right now, and it can't sound alarms while updating.")
        page = MonitorPage(self.monitors, mid)
        page.read()                              # right monitor, right password
        page.upload(data, lambda pct: self._set(step, "running", f"Sending, {pct}%. Don't unplug it"))
        sent = time.time()
        self._set(step, "running", "Restarting")
        with self.monitors.changed:
            while True:
                rec = self.monitors.states.get(mid)
                if rec and rec["live"] and rec["live"] > sent and (number(rec["state"]["uptime_s"]) or 0) <= rec["live"] - sent + 5:
                    break
                left = sent + RESTART_WAIT - time.time()
                if left <= 0:
                    raise Problem("The file was accepted, but the monitor hasn't come back on MQTT. Check its screen.")
                self.monitors.changed.wait(left)
            running = rec["state"]["version"]
        if running != version:
            raise Problem(f"It restarted but is still on {running}.")
        self._set(step, "done", f"Now on {version}")


# ---------------------------------------------------------------------------
#  The web page
# ---------------------------------------------------------------------------
class App:
    def __init__(self, cfg):
        self.cfg = cfg
        d = cfg.data
        self.monitors = Monitors(cfg)
        self.updater = Updater(self.monitors)
        self.mqtt = Mqtt(d["mqtt_host"], d["mqtt_port"], d["mqtt_user"], d["mqtt_pass"], self.monitors.on_message)
        self.good_login = None
        self.login_lock = threading.Lock()

    def login_ok(self, header):
        if not header or not header.startswith("Basic "):
            return False
        try:
            password = base64.b64decode(header[6:]).decode().partition(":")[2]
        except ValueError:
            return False
        known = hashlib.sha256(password.encode()).digest()
        if self.good_login and hmac.compare_digest(known, self.good_login):
            return True
        with self.login_lock:                    # one guess at a time, and slowly
            if hmac.compare_digest(hash_password(password, self.cfg.data["web_salt"]), self.cfg.data["web_hash"]):
                self.good_login = known
                return True
            time.sleep(1)
        return False

    # ---- requests from the page ----
    def get_monitors(self, q):
        ok = self.mqtt.connected
        views = [self.monitors.view(m, ok) for m in self.monitors.ids()]
        views.sort(key=lambda v: (v["name"].lower(), v["id"]))
        return {"broker": {"ok": ok, "text": self.mqtt.text}, "monitors": views, "firmware": self.updater.view()}

    def get_settings(self, q):
        return self.page(q).read()

    def page(self, q):
        mid = q.get("id")
        self.monitors.get(mid)
        return MonitorPage(self.monitors, mid)

    def not_updating(self, q):
        u = self.updater.view()
        if u["busy"] and any(s["id"] == q.get("id") and s["result"] in ("waiting", "running") for s in u["steps"]):
            raise Problem("Wait for its firmware update to finish.")

    def post_settings(self, q):
        self.not_updating(q)
        return self.page(q).save(dict(q["changes"]))

    def post_test(self, q):
        self.not_updating(q)
        return {"message": self.page(q).test_sound()}

    def post_monitor(self, q):
        mid = q.get("id")
        self.monitors.get(mid)
        values = {}
        if "name" in q:
            values["name"] = str(q["name"]).strip()[:40]
        if "host" in q:
            host = re.sub(r"^https?://", "", str(q["host"]).strip()).rstrip("/")
            if host and not re.fullmatch(r"[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?(:[0-9]{1,5})?", host):
                raise Problem("That address doesn't look right. Use an IP address such as 192.168.88.20.")
            values["host"] = host
        if q.get("password") or q.get("forget_password"):
            values["password"] = "" if q.get("forget_password") else str(q["password"])
        self.cfg.set_monitor(mid, **values)
        return {}

    def post_remove(self, q):
        mid = q.get("id")
        self.monitors.get(mid)
        if self.monitors.status.get(mid) == "online" and self.monitors.view(mid, True)["link"] == "online":
            raise Problem("It's still online, so it would come straight back. Turn off MQTT on the monitor first.")
        try:
            for leaf in ("/state", "/status"):
                self.mqtt.publish(mid + leaf, b"", retain=True)       # empty = the broker forgets it
        except OSError:
            raise Problem("Not removed: the broker isn't connected.")
        with self.monitors.lock:
            self.monitors.states.pop(mid, None)
            self.monitors.status.pop(mid, None)
        self.cfg.set_monitor(mid, name="", host="", password="")
        return {}

    def post_update(self, q):
        self.updater.start(list(dict.fromkeys(q["ids"])))
        return {}


class Handler(BaseHTTPRequestHandler):
    app = None
    server_version = "NightscoutDashboard"
    sys_version = ""
    timeout = 60

    def log_message(self, *a):
        pass

    def reply(self, code, body, kind="application/json"):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Content-Security-Policy",
                         "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                         "connect-src 'self'; base-uri 'none'; form-action 'none'")
        if code == 401:
            self.send_header("WWW-Authenticate", 'Basic realm="Nightscout monitors"')
        self.end_headers()
        self.wfile.write(body)

    def handle_api(self, kind, arg):
        path = urlsplit(self.path).path
        fn = getattr(self.app, f"{kind}_{path[5:]}", None) if re.fullmatch(r"/api/[a-z]+", path) else None
        if not fn:
            return self.reply(404, {"error": "Not found"})
        try:
            self.reply(200, fn(arg()))
        except Problem as e:
            self.reply(400, {"error": str(e), "kind": e.kind})
        except (ValueError, KeyError, TypeError, AttributeError) as e:
            print("Request:", repr(e), file=sys.stderr)
            self.reply(400, {"error": "The dashboard didn't understand that."})

    def do_GET(self):
        if not self.app.login_ok(self.headers.get("Authorization")):
            return self.reply(401, b"Password needed.", "text/plain")
        url = urlsplit(self.path)
        if url.path == "/":
            with open(os.path.join(HERE, "page.html"), "rb") as f:
                return self.reply(200, f.read(), "text/html; charset=utf-8")
        self.handle_api("get", lambda: {k: v[0] for k, v in parse_qs(url.query).items()})

    def do_POST(self):
        self.close_connection = True             # the body may be left unread below
        if not self.app.login_ok(self.headers.get("Authorization")):
            return self.reply(401, b"Password needed.", "text/plain")
        # other web sites can't add this header, so they can't press our buttons
        if self.headers.get("X-Dashboard") != "1":
            return self.reply(403, {"error": "Refused: the request came from another web page."})
        size = self.headers.get("Content-Length", "")
        firmware = urlsplit(self.path).path == "/api/firmware"
        if not size.isdigit() or int(size) > (16 << 20 if firmware else 65536):
            return self.reply(400, {"error": "That file is too big."})
        body = self.rfile.read(int(size))
        if firmware:
            try:
                self.app.updater.load(body)
                return self.reply(200, {})
            except Problem as e:
                return self.reply(400, {"error": str(e), "kind": e.kind})
        self.handle_api("post", lambda: json.loads(body))


def main():
    p = argparse.ArgumentParser(description="One web page for all your Nightscout monitors.")
    p.add_argument("--setup", action="store_true", help="change the broker details or the page's password")
    p.add_argument("--config", default=os.path.join(HERE, "config.json"), help="where to keep the settings")
    args = p.parse_args()
    cfg = Config(args.config)
    if args.setup or not cfg.data.get("web_hash"):
        if not sys.stdin.isatty():
            sys.exit("Not set up yet. Run this once in a terminal: python3 dashboard.py --setup")
        setup(cfg)
        if args.setup:
            return
    Handler.app = App(cfg)
    try:
        server = ThreadingHTTPServer(("", cfg.data["web_port"]), Handler)
    except OSError as e:
        sys.exit(f"Can't use port {cfg.data['web_port']} ({e.strerror}). Choose another with --setup.")
    Handler.app.mqtt.start()
    print(f"Open http://<this computer's address>:{cfg.data['web_port']} (any user name, and the password you chose)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
