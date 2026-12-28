#pragma once
// ---------------------------------------------------------------------------
//  Small MQTT 3.1.1 client.
//  It runs in its own task, so a slow or missing broker can never hold up the
//  alarms, screen or touch. It listens only to the topics allowed on the
//  settings page: the restart command, and remote control (mqtt_remote.h).
//  Two ways to reach the broker: plain MQTT, or MQTT over WSS (a secure
//  WebSocket), for a broker behind something like a Cloudflare Tunnel.
//  There's no Arduino code in here, so it can also be tested on a PC. The
//  encrypted connection itself is a MqttStream supplied by the main file.
// ---------------------------------------------------------------------------
#include <string>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netdb.h>
#ifdef ESP_PLATFORM
  #define MQTT_SEND_FLAGS 0
#else
  #include <net/if.h>
  #define MQTT_SEND_FLAGS MSG_NOSIGNAL
#endif

enum MqttState {
  MQ_OFF, MQ_NOT_SET_UP, MQ_NO_WIFI, MQ_VPN_OFF, MQ_NO_VPN, MQ_CONNECTING, MQ_CONNECTED,
  MQ_NO_HOST, MQ_NO_ANSWER, MQ_BAD_LOGIN, MQ_REFUSED, MQ_LOST, MQ_NO_MEMORY,
  MQ_LOW_MEMORY, MQ_BAD_CERT, MQ_NO_WEBSOCKET
};

struct MqttOptions {
  std::string host, user, pass, clientId, willTopic, willMessage;
  std::string iface;            // send only through this network interface ("" = normal routing)
  uint16_t port = 1883;
  bool     wss = false;         // MQTT inside a secure WebSocket
  std::string path = "/mqtt";   // WebSocket path
  uint16_t keepAliveS = 30;
  uint32_t timeoutMs = 8000;
  uint32_t (*random)() = NULL;  // needed for wss
};

// Reads the broker address box: "host", "host:port", "mqtt://host:port" or
// "wss://host[:port][/path]" (443 and /mqtt unless given; portBox is ignored).
// Returns NULL and fills in o, or says what's wrong.
inline const char* mqttParseAddress(const std::string& typed, long portBox, MqttOptions& o) {
  std::string a = typed;
  o.wss = false; o.path = "/mqtt";
  size_t p = a.find("://");
  if (p != std::string::npos) {
    std::string scheme = a.substr(0, p);
    a = a.substr(p + 3);
    if (!strcasecmp(scheme.c_str(), "wss")) o.wss = true;
    else if (strcasecmp(scheme.c_str(), "mqtt")) return "the address can start with mqtt:// or wss://, but nothing else";
  }
  long port = o.wss ? 443 : portBox;
  p = a.find('/');
  if (p != std::string::npos) {
    if (o.wss && a.size() > p + 1) o.path = a.substr(p);
    a = a.substr(0, p);
  }
  p = a.rfind(':');
  if (p != std::string::npos) {
    char* end;
    port = strtol(a.c_str() + p + 1, &end, 10);
    if (*end) port = 0;
    a = a.substr(0, p);
  }
  if (a.empty()) return "enter the broker's address";
  if (port < 1 || port > 65535) return "the broker's port must be 1 to 65535";
  for (size_t i = 0; i < a.size(); i++)
    if (!isalnum((unsigned char)a[i]) && !strchr(".-_", a[i])) return "the broker's address has a character in it that isn't allowed";
  for (size_t i = 0; i < o.path.size(); i++)
    if (o.path[i] <= ' ' || o.path[i] > '~') return "the broker's path has a character in it that isn't allowed";
  o.host = a; o.port = (uint16_t)port;
  return NULL;
}

// A connection that never blocks for longer than it's told to.
class MqttStream {
public:
  virtual ~MqttStream() {}
  virtual MqttState open(const MqttOptions& o) = 0;       // MQ_CONNECTED, or why not
  virtual int  read(void* buf, size_t len) = 0;           // bytes, 0 = nothing yet, -1 = closed
  virtual int  write(const void* buf, size_t len) = 0;    // bytes, 0 = try again, -1 = closed
  virtual bool wait(bool forWrite, uint32_t ms) = 0;      // true when it's worth trying
  virtual void close() = 0;
};

inline bool mqttWaitFd(int fd, bool forWrite, uint32_t ms) {
  fd_set s; FD_ZERO(&s); FD_SET(fd, &s);
  struct timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
  return select(fd + 1, forWrite ? NULL : &s, forWrite ? &s : NULL, NULL, &tv) > 0;
}

// Plain, unencrypted connection
class MqttPlainStream : public MqttStream {
  int fd = -1;
  MqttState fail(MqttState s) { close(); return s; }
public:
  ~MqttPlainStream() { close(); }
  void close() { if (fd >= 0) { ::close(fd); fd = -1; } }
  bool wait(bool forWrite, uint32_t ms) { return fd >= 0 && mqttWaitFd(fd, forWrite, ms); }
  int read(void* buf, size_t len) {
    int n = recv(fd, buf, len, 0);
    if (n > 0) return n;
    return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
  }
  int write(const void* buf, size_t len) {
    int n = send(fd, buf, len, MQTT_SEND_FLAGS);
    if (n > 0) return n;
    return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
  }
  MqttState open(const MqttOptions& o) {
    close();
    struct addrinfo hint, *res = NULL;
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = AF_INET; hint.ai_socktype = SOCK_STREAM;
    char port[8]; snprintf(port, sizeof(port), "%u", (unsigned)o.port);
    if (getaddrinfo(o.host.c_str(), port, &hint, &res) != 0 || !res) return MQ_NO_HOST;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { freeaddrinfo(res); return MQ_NO_ANSWER; }
    if (o.iface.size()) {
      // tie the connection to the VPN, so it can never go out over plain Wi-Fi
      struct ifreq ifr; memset(&ifr, 0, sizeof(ifr));
      strncpy(ifr.ifr_name, o.iface.c_str(), sizeof(ifr.ifr_name) - 1);
      if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof(ifr)) != 0) {
        freeaddrinfo(res); return fail(MQ_NO_VPN);
      }
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int r = ::connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (r != 0) {
      int err = 0; socklen_t len = sizeof(err);
      if (errno != EINPROGRESS || !wait(true, o.timeoutMs) ||
          getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) return fail(MQ_NO_ANSWER);
    }
    return MQ_CONNECTED;
  }
};

class MqttLink {
  MqttStream* io;
  bool isUp = false, ws = false;
  uint8_t subs = 0;             // one bit for each topic the broker has agreed to
  uint32_t (*rnd)() = NULL;
  uint32_t lastRx = 0, lastPing = 0, keepMs = 30000;
  std::string raw;              // received, still inside WebSocket frames
  uint64_t frameLeft = 0;       // rest of the WebSocket frame being read
  std::string in;               // received MQTT bytes
  static const size_t MAX_IN = 4400;   // longest message taken (remote control sends up to 4000 bytes)

  static void addStr(std::string& o, const std::string& s) {
    o += (char)(s.size() >> 8); o += (char)(s.size() & 0xFF); o += s;
  }
  static void addLen(std::string& o, size_t n) {
    do { uint8_t b = n % 128; n /= 128; if (n) b |= 0x80; o += (char)b; } while (n);
  }
  bool sendRaw(const std::string& d, uint32_t ms) {
    size_t at = 0;
    while (at < d.size()) {
      if (!io->wait(true, ms)) return false;
      int n = io->write(d.data() + at, d.size() - at);
      if (n < 0) return false;
      at += n;
    }
    return true;
  }
  // One whole WebSocket message, scrambled with a random mask as the standard asks
  bool sendFrame(uint8_t opcode, const std::string& d, uint32_t ms) {
    std::string f(1, (char)(0x80 | opcode));
    if (d.size() < 126) f += (char)(0x80 | d.size());
    else { f += (char)(0x80 | 126); f += (char)(d.size() >> 8); f += (char)(d.size() & 0xFF); }
    uint32_t r = rnd();
    char mask[4]; memcpy(mask, &r, 4);
    f.append(mask, 4);
    size_t at = f.size();
    f += d;
    for (size_t i = 0; i < d.size(); i++) f[at + i] ^= mask[i & 3];
    return sendRaw(f, ms);
  }
  bool sendAll(const std::string& d, uint32_t ms) { return ws ? sendFrame(0x2, d, ms) : sendRaw(d, ms); }

  // Takes the contents of WebSocket frames out of raw. A frame can hold part of
  // an MQTT packet or several of them. False = closed or nonsense.
  bool unwrap() {
    for (;;) {
      if (frameLeft) {
        size_t n = raw.size() < frameLeft ? raw.size() : (size_t)frameLeft;
        in.append(raw, 0, n);
        raw.erase(0, n);
        frameLeft -= n;
        if (frameLeft) return true;
      }
      if (raw.size() < 2) return true;
      const uint8_t* b = (const uint8_t*)raw.data();
      uint8_t op = b[0] & 0x0F;
      uint64_t len = b[1] & 0x7F;
      size_t head = 2;
      if (b[1] & 0x80) return false;                        // servers never mask
      if (len >= 126) {
        head = len == 126 ? 4 : 10;
        if (raw.size() < head) return true;
        len = 0;
        for (size_t i = 2; i < head; i++) len = (len << 8) | b[i];
      }
      if (op == 0x0 || op == 0x2) { raw.erase(0, head); frameLeft = len; continue; }
      if (len > 125 || (op != 0x9 && op != 0xA)) return false;   // 8 = closing; text isn't MQTT
      if (raw.size() < head + len) return true;
      std::string d = raw.substr(head, (size_t)len);
      raw.erase(0, head + (size_t)len);
      if (op == 0x9 && !sendFrame(0xA, d, 3000)) return false;
    }
  }
  // Reads some of what has arrived, and says how much. False = connection gone.
  bool receive(uint32_t waitMs, int* got = NULL) {
    if (got) *got = 0;
    if (!io->wait(false, waitMs)) return true;
    char buf[1024];
    int n = io->read(buf, sizeof(buf));
    if (n < 0) return false;
    if (n == 0) return true;
    if (got) *got = n;
    (ws ? raw : in).append(buf, n);
    return !ws || unwrap();
  }

  MqttState openWebSocket(const MqttOptions& o) {
    if (!rnd) return MQ_NO_WEBSOCKET;
    static const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string key;                                        // 16 random bytes in base64
    for (int i = 0; i < 21; i++) key += B64[rnd() & 63];
    key += B64[rnd() & 0x30]; key += "==";
    std::string host = o.host;
    if (o.port != 443) { char p[8]; snprintf(p, sizeof(p), ":%u", (unsigned)o.port); host += p; }
    std::string q = "GET " + o.path + " HTTP/1.1\r\nHost: " + host +
      "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " + key +
      "\r\nSec-WebSocket-Protocol: mqtt\r\nUser-Agent: NightscoutMonitor\r\n\r\n";
    if (!sendRaw(q, o.timeoutMs)) return MQ_NO_ANSWER;
    std::string r;
    size_t end;
    while ((end = r.find("\r\n\r\n")) == std::string::npos) {
      char buf[256];
      if (r.size() > MAX_IN || !io->wait(false, o.timeoutMs)) return MQ_NO_ANSWER;
      int n = io->read(buf, sizeof(buf));
      if (n < 0) return MQ_NO_ANSWER;
      r.append(buf, n);
    }
    httpCode = r.compare(0, 7, "HTTP/1.") == 0 && r.size() > 12 ? atoi(r.c_str() + 9) : 0;
    if (httpCode != 101) return MQ_NO_WEBSOCKET;
    raw = r.substr(end + 4);
    return MQ_CONNECTED;
  }

  // Takes whole MQTT packets out of in. False = nonsense.
  bool packets(uint32_t now) {
    for (;;) {
      size_t len = 0, at = 1; int shift = 0;
      for (;;) {                                            // packet length, 7 bits a byte
        if (at >= in.size()) return true;
        uint8_t b = in[at++];
        len |= (size_t)(b & 0x7F) << shift; shift += 7;
        if (!(b & 0x80)) break;
        if (shift > 21) return false;
      }
      if (len > MAX_IN) return false;
      if (in.size() < at + len) return true;
      uint8_t head = in[0];
      std::string d = in.substr(at, len);
      in.erase(0, at + len);
      lastRx = now;
      if ((head & 0xF0) == 0x90) {                          // answer to subscribe()
        if (d.size() == 3 && (uint8_t)d[2] <= 2 && (uint8_t)d[1] < 8) subs |= 1 << d[1];   // 0x80 = not allowed
      }
      else if ((head & 0xF0) == 0x30) {
        if (d.size() < 2) return false;
        size_t tl = ((uint8_t)d[0] << 8) | (uint8_t)d[1], skip = 2 + tl + ((head & 0x06) ? 2 : 0);
        if (d.size() < skip) return false;
        if (onMessage) onMessage(d.substr(2, tl), d.substr(skip), head & 0x01);
      }
    }
  }

  MqttState fail(MqttState s) { close(); return s; }

public:
  void (*onMessage)(const std::string& topic, const std::string& msg, bool retained) = NULL;
  int httpCode = 0;             // the web server's answer, after MQ_NO_WEBSOCKET

  explicit MqttLink(MqttStream& s) : io(&s) {}
  bool up() const { return isUp; }
  void close() { io->close(); isUp = false; subs = 0; frameLeft = 0; raw.clear(); in.clear(); }
  bool subscribed(uint8_t id) const { return isUp && (subs & (1 << id)); }   // the broker has agreed

  // Returns MQ_CONNECTED, or the reason it couldn't connect.
  MqttState connect(const MqttOptions& o, uint32_t (*clock)()) {
    close();
    ws = false; rnd = o.random; httpCode = 0;
    MqttState s = io->open(o);
    if (s != MQ_CONNECTED) return fail(s);
    if (o.wss) {
      s = openWebSocket(o);
      if (s != MQ_CONNECTED) return fail(s);
      ws = true;
      if (!unwrap()) return fail(MQ_REFUSED);
    }

    uint8_t flags = 0x02;                                   // clean session
    if (o.willTopic.size()) flags |= 0x04 | 0x20;           // last message, kept by the broker
    if (o.user.size()) flags |= 0x80;
    if (o.user.size() && o.pass.size()) flags |= 0x40;
    std::string b;
    addStr(b, "MQTT"); b += (char)4; b += (char)flags;
    b += (char)(o.keepAliveS >> 8); b += (char)(o.keepAliveS & 0xFF);
    addStr(b, o.clientId);
    if (o.willTopic.size()) { addStr(b, o.willTopic); addStr(b, o.willMessage); }
    if (flags & 0x80) addStr(b, o.user);
    if (flags & 0x40) addStr(b, o.pass);
    std::string p(1, (char)0x10); addLen(p, b.size()); p += b;
    if (!sendAll(p, o.timeoutMs)) return fail(MQ_NO_ANSWER);

    uint32_t start = clock();
    while (in.size() < 4) {
      uint32_t used = clock() - start;
      if (used >= o.timeoutMs) return fail(MQ_NO_ANSWER);
      if (!receive(o.timeoutMs - used)) return fail(MQ_REFUSED);
    }
    if (in[0] != 0x20 || in[1] != 2) return fail(MQ_REFUSED);
    if (in[3] == 4 || in[3] == 5) return fail(MQ_BAD_LOGIN);
    if (in[3] != 0) return fail(MQ_REFUSED);
    in.erase(0, 4);
    keepMs = o.keepAliveS * 1000UL;
    lastRx = lastPing = clock();
    isUp = true;
    return MQ_CONNECTED;
  }

  bool publish(const std::string& topic, const std::string& msg, bool retain, uint32_t timeoutMs = 8000) {
    if (!isUp) return false;
    std::string p(1, (char)(0x30 | (retain ? 1 : 0)));
    addLen(p, 2 + topic.size() + msg.size());
    addStr(p, topic); p += msg;
    if (!sendAll(p, timeoutMs)) { close(); return false; }
    return true;
  }

  // id: 1-7, a different one for each topic
  bool subscribe(const std::string& topic, uint8_t id) {
    if (!isUp) return false;
    std::string p(1, (char)0x82);
    addLen(p, 5 + topic.size());
    p += (char)0; p += (char)id; addStr(p, topic); p += (char)0;
    if (!sendAll(p, 8000)) { close(); return false; }
    return true;
  }

  // Call often. Waits up to waitMs for something to arrive, then deals with
  // it. Sends pings and notices a dead connection; false = lost.
  bool loop(uint32_t now, uint32_t waitMs = 0) {
    if (!isUp) return false;
    for (int i = 0, got = 1; i < 16 && got; i++) {
      if (!receive(i ? 0 : waitMs, &got) || !packets(now)) { close(); return false; }
    }
    if ((uint32_t)(now - lastRx) > keepMs + keepMs / 2) { close(); return false; }
    if ((uint32_t)(now - lastPing) > keepMs / 2) {
      lastPing = now;
      if (!sendAll(std::string("\xC0\x00", 2), 3000)) { close(); return false; }
    }
    return true;
  }
};
