#pragma once
// ---------------------------------------------------------------------------
//  Remote control over MQTT: settings and firmware updates.
//  The message format is in MQTT-REMOTE.md. Requests and answers are encrypted
//  with a key of the monitor's own (AES-256-GCM), so a broker login alone
//  can't read or change anything.
//  Everything here runs in the MQTT task. It never touches the settings
//  itself: decrypted requests go to loop() through RemoteHost.
//  No Arduino code in here, so it can also be tested on a PC.
// ---------------------------------------------------------------------------
#include <string>
#include <deque>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <stdint.h>
#include <ArduinoJson.h>
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/base64.h"

#define REMOTE_CHUNK        2048      // most firmware bytes in one message
#define REMOTE_WINDOW       8         // pieces the sender may have on the way
#define REMOTE_MAX_REQUEST  4000
#define REMOTE_NONCE_MS     300000UL  // how long a hello lasts
#define REMOTE_RESEND_MS    3000UL
#define REMOTE_GIVE_UP_MS   120000UL

// What the rest of the monitor does for remote control. Functions that return
// text return NULL when all is well, or what went wrong.
class RemoteHost {
public:
  virtual ~RemoteHost() {}
  virtual void random(void* out, size_t len) = 0;
  // A decrypted settings request for loop(). The answer comes back later
  // through RemoteControl::answer(). False = can't take it now.
  virtual bool ask(const std::string& json) = 0;
  virtual const char* updateBegin(uint32_t size, const char* version, const char* board) = 0;
  virtual const char* updateWrite(const uint8_t* data, size_t len) = 0;
  virtual const char* updateInstall() = 0;          // the whole file has arrived and is right
  virtual void updateAbort() = 0;
};

class RemoteControl {
  struct Hello { std::string id, nonce; uint32_t at; };
  RemoteHost& host;
  std::string base;
  uint8_t key[32];
  bool haveKey = false;
  std::deque<Hello> hellos;               // answered, and waiting for the request
  std::deque<std::string> out;            // replies waiting to be sent
  std::string askId, askNonce;            // the request loop() is dealing with

  // firmware update
  bool updating = false, gapAsked = false;
  std::string upId;
  uint32_t upSize = 0, upNext = 0, upAt = 0, upSaid = 0;
  int upPieces = 0;                       // since the last "next"
  uint8_t upHash[32];
  mbedtls_md_context_t md;

  static const mbedtls_md_info_t* sha256() { return mbedtls_md_info_from_type(MBEDTLS_MD_SHA256); }

  static std::string hex(const uint8_t* d, size_t n) {
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; i++) { snprintf(b, sizeof(b), "%02x", d[i]); s += b; }
    return s;
  }
  static bool unhex(const char* s, uint8_t* d, size_t n) {
    if (!s || strlen(s) != n * 2) return false;
    for (size_t i = 0; i < n * 2; i++) {
      char c = s[i];
      int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (v < 0) return false;
      d[i / 2] = i & 1 ? d[i / 2] | v : v << 4;
    }
    return true;
  }
  static std::string b64(const std::string& d) {
    size_t n = 0;
    std::string o((d.size() + 2) / 3 * 4 + 1, 0);
    mbedtls_base64_encode((unsigned char*)&o[0], o.size(), &n, (const unsigned char*)d.data(), d.size());
    o.resize(n);
    return o;
  }
  static bool unb64(const char* s, std::string& d) {
    size_t len = s ? strlen(s) : 0, n = 0;
    if (!len) return false;
    d.assign(len / 4 * 3 + 3, 0);
    if (mbedtls_base64_decode((unsigned char*)&d[0], d.size(), &n, (const unsigned char*)s, len) != 0) return false;
    d.resize(n);
    return true;
  }
  std::string aad(const std::string& nonce, const std::string& id, const char* way) const {
    return "nsmon1|" + base + "|" + nonce + "|" + id + "|" + way;
  }

  void send(JsonDocument& j) {
    std::string s;
    serializeJson(j, s);
    out.push_back(s);
  }
  void sendError(const std::string& id, const char* error) {
    JsonDocument j;
    j["id"] = id; j["error"] = error;
    send(j);
  }
  void sendSecret(const std::string& id, const std::string& nonce, const std::string& text) {
    unsigned char iv[12], tag[16];
    host.random(iv, sizeof(iv));
    std::string a = aad(nonce, id, "out"), c(text.size(), 0);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int r = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (r == 0) r = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, text.size(), iv, sizeof(iv),
                      (const unsigned char*)a.data(), a.size(), (const unsigned char*)text.data(),
                      (unsigned char*)&c[0], sizeof(tag), tag);
    mbedtls_gcm_free(&g);
    if (r != 0) { sendError(id, "busy"); return; }
    c.append((const char*)tag, sizeof(tag));
    JsonDocument j;
    j["id"] = id;
    j["iv"] = b64(std::string((const char*)iv, sizeof(iv)));
    j["data"] = b64(c);
    send(j);
  }
  void sendNext(uint32_t now) {
    JsonDocument j;
    j["id"] = upId; j["next"] = upNext; j["size"] = upSize;
    send(j);
    upSaid = now; upPieces = 0;
  }

  bool decrypt(const Hello& h, const char* iv64, const char* data64, std::string& text) {
    std::string iv, d;
    if (!unb64(iv64, iv) || iv.size() != 12 || !unb64(data64, d) || d.size() < 17) return false;
    size_t n = d.size() - 16;
    std::string a = aad(h.nonce, h.id, "in");
    text.assign(n, 0);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int r = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (r == 0) r = mbedtls_gcm_auth_decrypt(&g, n, (const unsigned char*)iv.data(), iv.size(),
                      (const unsigned char*)a.data(), a.size(), (const unsigned char*)d.data() + n, 16,
                      (const unsigned char*)d.data(), (unsigned char*)&text[0]);
    mbedtls_gcm_free(&g);
    return r == 0;
  }

  void stopUpdate(const char* error) {
    if (!updating) return;
    updating = false;
    mbedtls_md_free(&md);
    if (error) { host.updateAbort(); sendError(upId, error); }
  }

  void startUpdate(const Hello& h, JsonDocument& q, uint32_t now) {
    const char* error = NULL;
    uint8_t want[32];
    uint32_t size = q["size"].is<uint32_t>() ? q["size"].as<uint32_t>() : 0;
    if (!size) error = "no size given";
    else if (!unhex(q["sha256"].as<const char*>(), want, 32)) error = "no sha256 given";
    else {
      stopUpdate("replaced by a newer update");       // the sender gave up on it
      const char* version = q["version"] | "";
      error = host.updateBegin(size, version, q["board"] | "");
    }
    if (!error) {
      mbedtls_md_init(&md);
      if (mbedtls_md_setup(&md, sha256(), 0) != 0 || mbedtls_md_starts(&md) != 0) {
        mbedtls_md_free(&md);
        host.updateAbort();
        error = "not enough free memory";
      }
    }
    JsonDocument j;
    j["ok"] = !error;
    if (error) j["error"] = error;
    else { j["chunk"] = REMOTE_CHUNK; j["window"] = REMOTE_WINDOW; }
    std::string s;
    serializeJson(j, s);
    sendSecret(h.id, h.nonce, s);
    if (error) return;
    updating = true; gapAsked = false;
    upId = h.id; upSize = size; upNext = 0; upAt = now;
    memcpy(upHash, want, sizeof(upHash));
    sendNext(now);
  }

public:
  explicit RemoteControl(RemoteHost& h) : host(h) {}
  ~RemoteControl() { stopUpdate(NULL); }

  // keyText is the key as shown on the settings page; "" turns this off.
  void setup(const std::string& baseTopic, const std::string& keyText) {
    stopUpdate("remote control was changed");
    base = baseTopic;
    hellos.clear(); askId.clear();
    haveKey = keyText.size() > 0;
    std::string t = "nsmon1" + keyText;
    if (haveKey && mbedtls_md(sha256(), (const unsigned char*)t.data(), t.size(), key) != 0) haveKey = false;
  }
  bool on() const { return haveKey; }
  bool busy() const { return updating || askId.size() || hellos.size(); }   // worth looking often
  bool isUpdating() const { return updating; }

  // One reply to publish on BASE/remote/reply. False = none waiting.
  bool nextReply(std::string& s) {
    if (out.empty()) return false;
    s = out.front(); out.pop_front();
    return true;
  }

  // A message on BASE/remote
  void request(const std::string& msg, uint32_t now) {
    if (!haveKey || msg.size() > REMOTE_MAX_REQUEST || out.size() > 8) return;
    JsonDocument j;
    if (deserializeJson(j, msg)) return;
    std::string id = j["id"] | "", op = j["op"] | "";
    if (id.empty() || id.size() > 16) return;
    for (char c : id) if (!isalnum((unsigned char)c)) return;

    if (op == "hello") {
      for (size_t i = 0; i < hellos.size(); i++)
        if (hellos[i].id == id) { hellos.erase(hellos.begin() + i); break; }
      if (hellos.size() >= 4) hellos.pop_front();
      uint8_t n[16];
      host.random(n, sizeof(n));
      Hello h = { id, hex(n, sizeof(n)), now };
      hellos.push_back(h);
      JsonDocument r;
      r["id"] = id; r["v"] = 1; r["nonce"] = h.nonce;
      send(r);
      return;
    }
    if (op != "run") { sendError(id, "bad request"); return; }

    std::string text;
    size_t at = 0;
    while (at < hellos.size() && hellos[at].id != id) at++;
    if (at == hellos.size() || (uint32_t)(now - hellos[at].at) > REMOTE_NONCE_MS ||
        !decrypt(hellos[at], j["iv"].as<const char*>(), j["data"].as<const char*>(), text)) {
      sendError(id, "wrong key or old request");
      return;
    }
    Hello h = hellos[at];
    hellos.erase(hellos.begin() + at);              // works once only
    JsonDocument q;
    if (deserializeJson(q, text) || !q["cmd"].is<const char*>()) { sendError(id, "bad request"); return; }
    if (q["cmd"] == "update") { startUpdate(h, q, now); return; }
    if (askId.size() || !host.ask(text)) { sendError(id, "busy"); return; }
    askId = h.id; askNonce = h.nonce;
  }

  // loop()'s answer to the last ask()
  void answer(const std::string& json) {
    if (askId.empty()) return;                      // the key was changed meanwhile
    sendSecret(askId, askNonce, json);
    askId.clear();
  }

  // A message on BASE/remote/data: 4 bytes of offset, then part of the file
  void data(const std::string& msg, uint32_t now) {
    if (!updating || msg.size() < 5 || msg.size() > REMOTE_CHUNK + 4) return;
    const uint8_t* d = (const uint8_t*)msg.data();
    uint32_t off = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
    size_t len = msg.size() - 4;
    if (off != upNext) {
      // One has gone missing: say so once, then every few seconds from loop()
      if (off > upNext && !gapAsked) { gapAsked = true; sendNext(now); }
      return;
    }
    if (len > upSize - upNext) { stopUpdate("more data than expected"); return; }
    const char* error = host.updateWrite(d + 4, len);
    if (error) { stopUpdate(error); return; }
    mbedtls_md_update(&md, d + 4, len);
    upNext += len; upAt = now; gapAsked = false;
    if (upNext < upSize) {
      if (++upPieces >= REMOTE_WINDOW / 2) sendNext(now);
      return;
    }
    uint8_t got[32];
    mbedtls_md_finish(&md, got);
    if (memcmp(got, upHash, sizeof(got)) != 0) { stopUpdate("the file was damaged on the way"); return; }
    error = host.updateInstall();
    if (error) { stopUpdate(error); return; }
    stopUpdate(NULL);
    JsonDocument j;
    j["id"] = upId; j["done"] = true;
    send(j);
  }

  // Call often
  void loop(uint32_t now) {
    while (hellos.size() && (uint32_t)(now - hellos.front().at) > REMOTE_NONCE_MS) hellos.pop_front();
    if (!updating) return;
    if ((uint32_t)(now - upAt) > REMOTE_GIVE_UP_MS) stopUpdate("gave up: no data for 2 minutes");
    else if ((uint32_t)(now - upAt) > REMOTE_RESEND_MS && (uint32_t)(now - upSaid) > REMOTE_RESEND_MS) sendNext(now);
  }
};
