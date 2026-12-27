#pragma once
// ---------------------------------------------------------------------------
//  Small send-only MQTT 3.1.1 client.
//  It runs in its own task, so a slow or missing broker can never hold up the
//  alarms, screen or touch. It never subscribes to anything, so nothing sent
//  to the broker can change the monitor.
//  MqttLink has no Arduino code in it, so it can also be tested on a PC.
// ---------------------------------------------------------------------------
#include <string>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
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
  MQ_NO_HOST, MQ_NO_ANSWER, MQ_BAD_LOGIN, MQ_REFUSED, MQ_LOST, MQ_NO_MEMORY
};

struct MqttOptions {
  std::string host, user, pass, clientId, willTopic, willMessage;
  std::string iface;            // send only through this network interface ("" = normal routing)
  uint16_t port = 1883;
  uint16_t keepAliveS = 30;
  uint32_t timeoutMs = 8000;
};

class MqttLink {
  int fd = -1;
  uint32_t lastRx = 0, lastPing = 0, keepMs = 30000;

  static void addStr(std::string& o, const std::string& s) {
    o += (char)(s.size() >> 8); o += (char)(s.size() & 0xFF); o += s;
  }
  static void addLen(std::string& o, size_t n) {
    do { uint8_t b = n % 128; n /= 128; if (n) b |= 0x80; o += (char)b; } while (n);
  }
  bool wait(bool forWrite, uint32_t ms) {
    fd_set s; FD_ZERO(&s); FD_SET(fd, &s);
    struct timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
    return select(fd + 1, forWrite ? NULL : &s, forWrite ? &s : NULL, NULL, &tv) > 0;
  }
  bool sendAll(const std::string& d, uint32_t ms) {
    size_t at = 0;
    while (at < d.size()) {
      if (!wait(true, ms)) return false;
      int n = send(fd, d.data() + at, d.size() - at, MQTT_SEND_FLAGS);
      if (n > 0) at += n;
      else if (!(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) return false;
    }
    return true;
  }
  MqttState fail(MqttState s) { close(); return s; }

public:
  bool up() const { return fd >= 0; }
  void close() { if (fd >= 0) { ::close(fd); fd = -1; } }

  // Returns MQ_CONNECTED, or the reason it couldn't connect.
  MqttState connect(const MqttOptions& o, uint32_t now) {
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

    uint8_t ack[4]; size_t got = 0;
    while (got < sizeof(ack)) {
      if (!wait(false, o.timeoutMs)) return fail(MQ_NO_ANSWER);
      int n = recv(fd, ack + got, sizeof(ack) - got, 0);
      if (n <= 0) return fail(MQ_REFUSED);
      got += n;
    }
    if (ack[0] != 0x20 || ack[1] != 2) return fail(MQ_REFUSED);
    if (ack[3] == 4 || ack[3] == 5) return fail(MQ_BAD_LOGIN);
    if (ack[3] != 0) return fail(MQ_REFUSED);
    keepMs = o.keepAliveS * 1000UL;
    lastRx = lastPing = now;
    return MQ_CONNECTED;
  }

  bool publish(const std::string& topic, const std::string& msg, bool retain, uint32_t timeoutMs = 8000) {
    if (fd < 0) return false;
    std::string p(1, (char)(0x30 | (retain ? 1 : 0)));
    addLen(p, 2 + topic.size() + msg.size());
    addStr(p, topic); p += msg;
    if (!sendAll(p, timeoutMs)) { close(); return false; }
    return true;
  }

  // Call often. Sends pings and notices a dead connection; false = lost.
  bool loop(uint32_t now) {
    if (fd < 0) return false;
    while (wait(false, 0)) {                                // only ping replies ever arrive
      uint8_t buf[32];
      int n = recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) { close(); return false; }
      lastRx = now;
    }
    if ((uint32_t)(now - lastRx) > keepMs + keepMs / 2) { close(); return false; }
    if ((uint32_t)(now - lastPing) > keepMs / 2) {
      lastPing = now;
      if (!sendAll(std::string("\xC0\x00", 2), 3000)) { close(); return false; }
    }
    return true;
  }
};
