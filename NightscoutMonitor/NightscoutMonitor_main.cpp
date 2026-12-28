// ===========================================================================
//  Nightscout glucose monitor for the 2.8" ESP32-32E touchscreen
//  (LCDwiki / Elecrow / Hosyond "E32R28T" and "E32R28T-1") and the
//  Waveshare ESP32-S3-Touch-LCD-2.8 (picked from Tools > Board, see config.h)
//
//  - First boot: join the "Nightscout-Monitor" Wi-Fi from your phone and fill
//    in your Wi-Fi, Nightscout URL, token, units and alarm levels.
//  - Tap the screen: switch view (Now / 24 hours / Info), or snooze an alarm.
//  - Tap the speaker button at the top: alarm sound off / on.
//  - Hold the screen for 3 seconds: open the setup page again.
// ===========================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <SPI.h>
#include "config.h"
#include "mqtt.h"
#include "mqtt_remote.h"
#if BOARD_WAVESHARE_S3
  #include <Wire.h>
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    #include "driver/i2s_std.h"
  #else
    #include "driver/i2s.h"
  #endif
#else
  #include <XPT2046_Touchscreen.h>
#endif
#include <time.h>
#include <math.h>
#include <vector>
#include <algorithm>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <WiFiUdp.h>
#include "lwip/netif.h"
#include "esp_tls.h"
#include "esp_crt_bundle.h"
#include "esp_ota_ops.h"
#include "mbedtls/sha1.h"
#include "mbedtls/version.h"
#if ENABLE_WIREGUARD
  #include <WireGuard-ESP32.h>
#endif

// Stop with a clear message if TFT_eSPI is still set up for a different screen
// (wrong setup = gap at the edge of the screen and white lines / garbage).
// (The screen size is set below when the display is created, so the size in
//  TFT_eSPI's User_Setup.h doesn't matter.)
#if BOARD_WAVESHARE_S3
  #if !defined(TFT_CS) || (TFT_CS != 42) || (TFT_DC != 41) || (TFT_SCLK != 40) || (TFT_MOSI != 45) || !defined(ST7789_DRIVER)
    #error "TFT_eSPI isn't set up for the Waveshare ESP32-S3 board. Copy the supplied User_Setup.h into Documents/Arduino/libraries/TFT_eSPI/ (see README)."
  #endif
#else
  #if !defined(TFT_CS) || (TFT_CS != 15) || (TFT_DC != 2) || (TFT_SCLK != 14) || (TFT_MOSI != 13)
    #error "TFT_eSPI pins don't match this board. Copy the supplied User_Setup.h into Documents/Arduino/libraries/TFT_eSPI/ (see README)."
  #endif
#endif

// ---------------------------------------------------------------------------
//  Globals
// ---------------------------------------------------------------------------
TFT_eSPI tft(240, 320);      // force the correct panel size whatever User_Setup.h says
#if !BOARD_WAVESHARE_S3
SPIClass touchSPI(VSPI);
XPT2046_Touchscreen touch(TOUCH_CS_PIN, TOUCH_IRQ_PIN);
#endif
Preferences prefs;
WiFiManager wm;

static const float MMOL = 18.0182f;
static const int SCREEN_W = 320, SCREEN_H = 240;

// Colours
#define C_BG        TFT_BLACK
#define C_TEXT      TFT_WHITE
#define C_DIM       0x8410   // grey
#define C_DARK      0x2104   // very dark grey
#define C_GREEN     0x07E0
#define C_AMBER     0xFD20
#define C_RED       0xF800
#define C_BAND      0x0120   // dark green target band
#define C_ACCENT    0x05FF   // light blue
#define C_GRID      0x3186   // dotted graph grid lines
#define C_BTN       0x2967   // dark slate button
#define C_BTN2      0x4A69   // lighter button (special keys)

// ---- Settings --------------------------------------------------------------
struct Settings {
  String url;        // https://example.herokuapp.com
  String secret;     // access token or API secret
  bool   mmol;
  int    urgentLow, low, high, urgentHigh;   // mg/dL
  bool   sound;
  int    nightStart, nightEnd;               // hours, equal = no night mode
  int    briDay, briNight;                   // 0-255
  bool   flip;                               // rotate screen 180°
  bool   invert;                             // panel shows colours inverted (white background)
  String webPass;                            // settings page password (user "admin"), blank = none
  bool   wgOn;                               // WireGuard VPN
  String wgPriv, wgAddr, wgGw, wgPeerPub, wgHost;
  int    wgPort;
  bool   mqOn;                               // MQTT status messages
  String mqHost, mqUser, mqPass, mqTopic;    // topic blank = automatic
  int    mqPort;
  bool   mqVpn;                              // send only through the WireGuard tunnel
  bool   mqBg;                               // include glucose readings
  bool   mqCmd;                              // allow the restart command
  String mqKey;                              // remote control key, blank = not allowed
} cfg;

WebServer server(80);
bool webRunning = false;

// WireGuard state (see the WireGuard section)
bool      wgUp = false;
String    wgStatus = "off";
uint32_t  wgLastTry = 0, wgLastPing = 0, wgLastDns = 0;
IPAddress wgEndpointIp;
WiFiUDP   wgUdp;
uint32_t  restartAt = 0;          // deferred restart after saving some settings
void useWifiForInternet();
void setupMenu();
extern bool firstRunHint;
bool wgConnected();
String wgStatusText();
String mqttStatusText();
bool mqttConnected();
String mqttBase();
void trialClear();
void restartNow();

// ---- Readings ---------------------------------------------------------------
enum Dir : uint8_t { D_NONE, D_DOUBLEUP, D_UP, D_45UP, D_FLAT, D_45DOWN, D_DOWN, D_DOUBLEDOWN };
struct Reading { uint32_t t; uint16_t sgv; uint8_t dir; };
static const int MAX_READINGS = 320;
Reading hist[MAX_READINGS];
int histCount = 0;

float iob = NAN, cob = NAN;

// ---- Status -----------------------------------------------------------------
int      lastHttpCode = 0;
uint32_t lastPollMs = 0, lastFullMs = 0, lastOkMs = 0;
uint32_t nsFailCount = 0, wifiDropCount = 0;  // since start-up, for MQTT
bool     everPolled = false;
uint32_t lastNewReadingMs = 0;   // millis() when the newest reading last changed
uint32_t dataWaitStartMs = 0;    // millis() when we started waiting for a first reading
bool     needRedraw = true;       // redraw the whole screen
bool     dataChanged = false;     // new data: update the changing parts in place
uint32_t lastDrawMs = 0;
int      screen = 0;           // 0 = now, 1 = 24h, 2 = info
const int NUM_SCREENS = 3;

// ---- Alarms -------------------------------------------------------------------
enum AlarmLvl { AL_NONE, AL_HIGH, AL_LOW, AL_URGENT_HIGH, AL_STALE, AL_URGENT_LOW, AL_COUNT };
const char* ALARM_NAMES[AL_COUNT] = { "", "HIGH", "LOW", "URGENT HIGH", "NO DATA", "URGENT LOW" };
uint32_t snoozeUntil[AL_COUNT] = {0};
uint32_t lastAlarmSound[AL_COUNT] = {0};
bool     alarmSoundedOnce[AL_COUNT] = {false};
AlarmLvl alarmLevel = AL_NONE;
bool     alarmActive = false;      // level set and not snoozed
bool     flashOn = false;
uint32_t alarmCount = 0, lastAlarmTime = 0;   // since start-up, for MQTT
AlarmLvl lastAlarm = AL_NONE;
uint32_t lastFlashMs = 0;

// ---- Backlight --------------------------------------------------------------
uint32_t wakeUntilMs = 0;
int      currentBrightness = -1;
bool     isDimmed = false;

// ---------------------------------------------------------------------------
//  Small helpers
// ---------------------------------------------------------------------------
static bool timeValid() { return time(nullptr) > 1700000000; }
static uint32_t nowEpoch() { return (uint32_t)time(nullptr); }
static bool elapsed(uint32_t since, uint32_t ms) { return (uint32_t)(millis() - since) >= ms; }
static bool before(uint32_t deadline) { return (int32_t)(deadline - millis()) > 0; }

String fmtBg(int mgdl) {
  if (cfg.mmol) return String(mgdl / MMOL, 1);
  return String(mgdl);
}

String fmtDelta(int d) {
  String s;
  if (cfg.mmol) {
    float v = d / MMOL;
    if (fabsf(v) < 0.05f) v = 0;
    s = String(v, 1);
    if (v >= 0) s = "+" + s;
  } else {
    s = String(d);
    if (d >= 0) s = "+" + s;
  }
  return s;
}

const char* unitName() { return cfg.mmol ? "mmol/L" : "mg/dL"; }

// Reads an alarm level typed as mmol/L (2.0-25.0) or mg/dL (36-450); the two
// ranges don't overlap, so this also copes with a units change on the same form.
// Anything else (e.g. "30", "0.5", "600") is ignored and the old level kept, so
// a typo can't switch an alarm off or make it fire on every reading.
bool bgRejected = false;
int parseBg(const String& s, int def) {
  String t = s; t.trim();
  if (t.isEmpty()) return def;
  float v = t.toFloat();
  if (v >= 2.0f && v <= 25.0f) return (int)lroundf(v * MMOL);
  if (v >= 36 && v <= 450)     return (int)lroundf(v);
  bgRejected = true;
  return def;
}

uint16_t colourFor(int sgv) {
  if (sgv <= cfg.urgentLow || sgv >= cfg.urgentHigh) return C_RED;
  if (sgv < cfg.low || sgv > cfg.high) return C_AMBER;
  return C_GREEN;
}

uint8_t parseDir(const char* d) {
  if (!d) return D_NONE;
  if (!strcmp(d, "DoubleUp"))      return D_DOUBLEUP;
  if (!strcmp(d, "SingleUp"))      return D_UP;
  if (!strcmp(d, "FortyFiveUp"))   return D_45UP;
  if (!strcmp(d, "Flat"))          return D_FLAT;
  if (!strcmp(d, "FortyFiveDown")) return D_45DOWN;
  if (!strcmp(d, "SingleDown"))    return D_DOWN;
  if (!strcmp(d, "DoubleDown"))    return D_DOUBLEDOWN;
  return D_NONE;
}

// Nightscout tokens look like "name-0123456789abcdef"; anything else is
// treated as the API_SECRET and sent as a SHA-1 hash header.
bool secretIsToken(const String& s) {
  int dash = s.lastIndexOf('-');
  if (dash < 1 || s.length() - dash - 1 != 16) return false;
  for (unsigned i = dash + 1; i < s.length(); i++) if (!isxdigit(s[i])) return false;
  return true;
}

String sha1Hex(const String& in) {
  unsigned char out[20];
#if MBEDTLS_VERSION_MAJOR >= 3
  mbedtls_sha1((const unsigned char*)in.c_str(), in.length(), out);
#else
  mbedtls_sha1_ret((const unsigned char*)in.c_str(), in.length(), out);
#endif
  char hex[41];
  for (int i = 0; i < 20; i++) sprintf(hex + i * 2, "%02x", out[i]);
  return String(hex);
}

String normaliseUrl(String u) {
  u.trim();
  if (u.length() && !u.startsWith("http://") && !u.startsWith("https://")) u = "https://" + u;
  while (u.endsWith("/")) u.remove(u.length() - 1);
  return u;
}

String urlHost() {
  String h = cfg.url;
  int p = h.indexOf("://");
  if (p >= 0) h = h.substring(p + 3);
  return h;
}

// ---------------------------------------------------------------------------
//  Hardware: backlight, LED, sound
// ---------------------------------------------------------------------------
#define BL_CHANNEL 4

void backlightInit() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(BACKLIGHT_PIN, 5000, 8);
#else
  ledcSetup(BL_CHANNEL, 5000, 8);
  ledcAttachPin(BACKLIGHT_PIN, BL_CHANNEL);
#endif
}

void setBacklight(int v) {
  if (v == currentBrightness) return;
  currentBrightness = v;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(BACKLIGHT_PIN, v);
#else
  ledcWrite(BL_CHANNEL, v);
#endif
}

void setLed(bool r, bool g, bool b) {
#if LED_ENABLED
  digitalWrite(LED_R_PIN, r ? LOW : HIGH);   // common anode: LOW = on
  digitalWrite(LED_G_PIN, g ? LOW : HIGH);
  digitalWrite(LED_B_PIN, b ? LOW : HIGH);
#endif
}

// ---- Non-blocking beep sequencer ---------------------------------------------
struct Note { uint16_t f; uint16_t ms; };
const Note PAT_URGENT_LOW[] = {
  {2400,150},{0,70},{2400,150},{0,70},{2400,150},{0,350},
  {2400,150},{0,70},{2400,150},{0,70},{2400,150},{0,0} };
const Note PAT_LOW[]   = { {1800,200},{0,120},{1800,200},{0,0} };
const Note PAT_HIGH[]  = { {900,400},{0,100},{700,400},{0,0} };
const Note PAT_STALE[] = { {1200,120},{0,0} };
const Note PAT_CLICK[] = { {3000,15},{0,0} };
const Note PAT_SOUND_ON[] = { {1000,120},{0,40},{1500,160},{0,0} };   // the speaker button turned sound on

const Note* curPat = nullptr;
int      curNote = 0;
uint32_t noteStart = 0;

#if BOARD_WAVESHARE_S3
// No DAC pin on the S3: a small task streams a square wave to the PCM5101
// over I2S. It runs on its own, so a slow network request in loop() can't
// stretch or cut a note; loop() only changes the pitch.
volatile uint16_t i2sFreq = 0;
bool soundFault = false;                     // shown on the Info screen
#if ESP_ARDUINO_VERSION_MAJOR >= 3
i2s_chan_handle_t i2sTx = nullptr;
#endif

void audioTask(void*) {
  static int16_t buf[256 * 2];               // 256 stereo frames, ~6 ms
  uint32_t phase = 0;                        // one cycle = 65536
  for (;;) {
    uint32_t step = (uint32_t)(((uint64_t)i2sFreq << 16) / I2S_SAMPLE_RATE);
    if (!step) phase = 0;
    for (int i = 0; i < 256; i++) {
      int16_t v = step ? ((phase & 0x8000) ? -I2S_VOLUME : I2S_VOLUME) : 0;
      buf[2 * i] = v; buf[2 * i + 1] = v;
      phase = (phase + step) & 0xFFFF;
    }
    size_t w;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    i2s_channel_write(i2sTx, buf, sizeof(buf), &w, portMAX_DELAY);
#else
    i2s_write(I2S_NUM_0, buf, sizeof(buf), &w, portMAX_DELAY);
#endif
  }
}

void soundInit() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  cc.auto_clear = true;
  if (i2s_new_channel(&cc, &i2sTx, nullptr) != ESP_OK) { Serial.println("I2S: no channel"); soundFault = true; return; }
  i2s_std_config_t sc = {
    .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(I2S_SAMPLE_RATE),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = (gpio_num_t)I2S_BCLK_PIN,
      .ws   = (gpio_num_t)I2S_LRCK_PIN,
      .dout = (gpio_num_t)I2S_DOUT_PIN,
      .din  = I2S_GPIO_UNUSED,
      .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    },
  };
  if (i2s_channel_init_std_mode(i2sTx, &sc) != ESP_OK || i2s_channel_enable(i2sTx) != ESP_OK) {
    Serial.println("I2S: setup failed"); soundFault = true; return;
  }
#else
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  c.sample_rate = I2S_SAMPLE_RATE;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  c.dma_buf_count = 4;
  c.dma_buf_len = 256;
  c.tx_desc_auto_clear = true;
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = I2S_BCLK_PIN;
  pins.ws_io_num = I2S_LRCK_PIN;
  pins.data_out_num = I2S_DOUT_PIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) != ESP_OK || i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK) {
    Serial.println("I2S: setup failed"); soundFault = true; return;
  }
#endif
  xTaskCreatePinnedToCore(audioTask, "audio", 3072, nullptr, 3, nullptr, 1);
}

void toneOut(uint16_t f) { i2sFreq = f; }
void ampOn(bool) {}
#else
const bool soundFault = false;
void soundInit() {
  pinMode(AUDIO_EN_PIN, OUTPUT); digitalWrite(AUDIO_EN_PIN, HIGH);   // amp off
}
void toneOut(uint16_t f) { if (f) tone(SPEAKER_PIN, f); else noTone(SPEAKER_PIN); }
void ampOn(bool on) { digitalWrite(AUDIO_EN_PIN, on ? LOW : HIGH); }   // off = no hiss
#endif

void playPattern(const Note* p) {
  if (!cfg.sound && p != PAT_CLICK) return;
  curPat = p; curNote = 0; noteStart = millis();
  ampOn(true);
  toneOut(p[0].f);
}

void stopSound() {
  curPat = nullptr;
  toneOut(0);
  ampOn(false);
}

void soundUpdate() {
  if (!curPat) return;
  if (!elapsed(noteStart, curPat[curNote].ms)) return;
  curNote++;
  if (curPat[curNote].ms == 0) { stopSound(); return; }
  noteStart = millis();
  toneOut(curPat[curNote].f);
}

// ---------------------------------------------------------------------------
//  Settings storage
// ---------------------------------------------------------------------------
// The settings that decide whether this monitor can be reached. They're kept
// together so a remote change that cuts it off can be undone (see "Trying out
// new connection settings").
void getConnection(Preferences& p, Settings& c) {
  c.wgOn      = p.getBool("wgon", false);
  c.wgPriv    = p.getString("wgpriv", "");
  c.wgAddr    = p.getString("wgaddr", "10.99.0.2");
  c.wgGw      = p.getString("wggw", "10.99.0.1");
  c.wgPeerPub = p.getString("wgpub", "");
  c.wgHost    = p.getString("wghost", "");
  c.wgPort    = p.getInt("wgport", 13231);
  c.mqOn      = p.getBool("mqon", false);
  c.mqHost    = p.getString("mqhost", "");
  c.mqPort    = p.getInt("mqport", 1883);
  c.mqUser    = p.getString("mquser", "");
  c.mqPass    = p.getString("mqpass", "");
  c.mqTopic   = p.getString("mqtopic", "");
  c.mqVpn     = p.getBool("mqvpn", false);
  c.mqBg      = p.getBool("mqbg", true);
  c.mqCmd     = p.getBool("mqcmd", false);
}

void putConnection(Preferences& p, const Settings& c) {
  p.putBool("wgon", c.wgOn);
  p.putString("wgpriv", c.wgPriv);
  p.putString("wgaddr", c.wgAddr);
  p.putString("wggw", c.wgGw);
  p.putString("wgpub", c.wgPeerPub);
  p.putString("wghost", c.wgHost);
  p.putInt("wgport", c.wgPort);
  p.putBool("mqon", c.mqOn);
  p.putString("mqhost", c.mqHost);
  p.putInt("mqport", c.mqPort);
  p.putString("mquser", c.mqUser);
  p.putString("mqpass", c.mqPass);
  p.putString("mqtopic", c.mqTopic);
  p.putBool("mqvpn", c.mqVpn);
  p.putBool("mqbg", c.mqBg);
  p.putBool("mqcmd", c.mqCmd);
}

void copyConnection(Settings& to, const Settings& c) {
  to.wgOn = c.wgOn; to.wgPriv = c.wgPriv; to.wgAddr = c.wgAddr; to.wgGw = c.wgGw;
  to.wgPeerPub = c.wgPeerPub; to.wgHost = c.wgHost; to.wgPort = c.wgPort;
  to.mqOn = c.mqOn; to.mqHost = c.mqHost; to.mqPort = c.mqPort; to.mqUser = c.mqUser;
  to.mqPass = c.mqPass; to.mqTopic = c.mqTopic; to.mqVpn = c.mqVpn; to.mqBg = c.mqBg; to.mqCmd = c.mqCmd;
}

bool sameConnection(const Settings& a, const Settings& b) {
  return a.wgOn == b.wgOn && a.wgPriv == b.wgPriv && a.wgAddr == b.wgAddr && a.wgGw == b.wgGw &&
         a.wgPeerPub == b.wgPeerPub && a.wgHost == b.wgHost && a.wgPort == b.wgPort &&
         a.mqOn == b.mqOn && a.mqHost == b.mqHost && a.mqPort == b.mqPort && a.mqUser == b.mqUser &&
         a.mqPass == b.mqPass && a.mqTopic == b.mqTopic && a.mqVpn == b.mqVpn && a.mqBg == b.mqBg && a.mqCmd == b.mqCmd;
}

void loadSettings() {
  prefs.begin("ns", true);
  cfg.url        = prefs.getString("url", "");
  cfg.secret     = prefs.getString("secret", "");
  cfg.mmol       = prefs.getBool("mmol", DEFAULT_MMOL);
  cfg.urgentLow  = prefs.getInt("ulow", DEFAULT_URGENT_LOW);
  cfg.low        = prefs.getInt("low", DEFAULT_LOW);
  cfg.high       = prefs.getInt("high", DEFAULT_HIGH);
  cfg.urgentHigh = prefs.getInt("uhigh", DEFAULT_URGENT_HIGH);
  cfg.sound      = prefs.getBool("sound", true);
  cfg.nightStart = prefs.getInt("nstart", NIGHT_START_HOUR);
  cfg.nightEnd   = prefs.getInt("nend", NIGHT_END_HOUR);
  cfg.briDay     = prefs.getInt("bday", BRIGHTNESS_DAY);
  cfg.briNight   = prefs.getInt("bnight", BRIGHTNESS_NIGHT);
  cfg.flip       = prefs.getBool("flip", SCREEN_ROTATION == 3);
#if defined(ILI9341_2_DRIVER) || BOARD_WAVESHARE_S3
  cfg.invert     = prefs.getBool("invert", true);    // these panels show inverted colours otherwise
#else
  cfg.invert     = prefs.getBool("invert", false);
#endif
  cfg.webPass    = prefs.getString("webpass", "");
  getConnection(prefs, cfg);
  cfg.mqKey      = prefs.getString("mqkey", "");
  prefs.end();
}

void saveSettings() {
  prefs.begin("ns", false);
  prefs.putString("url", cfg.url);
  prefs.putString("secret", cfg.secret);
  prefs.putBool("mmol", cfg.mmol);
  prefs.putInt("ulow", cfg.urgentLow);
  prefs.putInt("low", cfg.low);
  prefs.putInt("high", cfg.high);
  prefs.putInt("uhigh", cfg.urgentHigh);
  prefs.putBool("sound", cfg.sound);
  prefs.putInt("nstart", cfg.nightStart);
  prefs.putInt("nend", cfg.nightEnd);
  prefs.putInt("bday", cfg.briDay);
  prefs.putInt("bnight", cfg.briNight);
  prefs.putBool("flip", cfg.flip);
  prefs.putBool("invert", cfg.invert);
  prefs.putString("webpass", cfg.webPass);
  putConnection(prefs, cfg);
  prefs.putString("mqkey", cfg.mqKey);
  prefs.end();
}

// ---------------------------------------------------------------------------
//  Setup portal (WiFiManager)
// ---------------------------------------------------------------------------
WiFiManagerParameter *pUrl, *pSecret, *pUnits, *pUL, *pL, *pH, *pUH, *pSound;
bool paramsSaved = false;

String bgForForm(int mgdl) { return cfg.mmol ? String(mgdl / MMOL, 1) : String(mgdl); }

void buildParams() {
  static String sUrl, sSec, sUnits, sUL, sL, sH, sUH, sSound;
  sUrl = cfg.url; sSec = cfg.secret;
  sUnits = cfg.mmol ? "mmol" : "mgdl";
  sUL = bgForForm(cfg.urgentLow); sL = bgForForm(cfg.low);
  sH = bgForForm(cfg.high); sUH = bgForForm(cfg.urgentHigh);
  sSound = cfg.sound ? "on" : "off";

  pUrl    = new WiFiManagerParameter("nsurl", "Nightscout URL (e.g. https://mysite.herokuapp.com)", sUrl.c_str(), 128);
  pSecret = new WiFiManagerParameter("nssec", "Access token (readable role) or API secret", sSec.c_str(), 64);
  pUnits  = new WiFiManagerParameter("units", "Units: mmol or mgdl", sUnits.c_str(), 6);
  pUL     = new WiFiManagerParameter("ulow", "Urgent low alarm", sUL.c_str(), 6);
  pL      = new WiFiManagerParameter("low", "Low alarm", sL.c_str(), 6);
  pH      = new WiFiManagerParameter("high", "High alarm", sH.c_str(), 6);
  pUH     = new WiFiManagerParameter("uhigh", "Urgent high alarm", sUH.c_str(), 6);
  pSound  = new WiFiManagerParameter("sound", "Alarm sound: on or off", sSound.c_str(), 4);

  wm.addParameter(pUrl);  wm.addParameter(pSecret); wm.addParameter(pUnits);
  wm.addParameter(pUL);   wm.addParameter(pL);      wm.addParameter(pH);
  wm.addParameter(pUH);   wm.addParameter(pSound);
}

void readParams() {
  String u = normaliseUrl(pUrl->getValue());
  String s = String(pSecret->getValue()); s.trim();
  String units = String(pUnits->getValue()); units.toLowerCase();
  String snd = String(pSound->getValue()); snd.toLowerCase();

  if (u != cfg.url) dataWaitStartMs = millis();
  cfg.url = u;
  cfg.secret = s;
  cfg.mmol = !units.startsWith("mg");
  cfg.urgentLow  = parseBg(pUL->getValue(), cfg.urgentLow);
  cfg.low        = parseBg(pL->getValue(), cfg.low);
  cfg.high       = parseBg(pH->getValue(), cfg.high);
  cfg.urgentHigh = parseBg(pUH->getValue(), cfg.urgentHigh);
  cfg.sound = !(snd.startsWith("off") || snd.startsWith("n") || snd == "0");

  // keep thresholds in a sensible order
  if (cfg.low <= cfg.urgentLow) cfg.low = cfg.urgentLow + 10;
  if (cfg.high <= cfg.low) cfg.high = cfg.low + 40;
  if (cfg.urgentHigh <= cfg.high) cfg.urgentHigh = cfg.high + 20;

  saveSettings();
  paramsSaved = true;
  histCount = 0;            // reload history with the new site / settings
  lastPollMs = 0;
}

void onSaveParams() { trialClear(); readParams(); }

void drawPortalScreen(WiFiManager*) {
  setBacklight(255);
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_ACCENT, C_BG);
  tft.drawString("Setup mode", 12, 10, 4);
  tft.setTextColor(C_TEXT, C_BG);
  int y = 50;
  tft.drawString("1. On your phone, join Wi-Fi:", 12, y, 2); y += 22;
  tft.setTextColor(C_GREEN, C_BG);
  tft.drawString(PORTAL_AP_NAME, 28, y, 4); y += 34;
  tft.setTextColor(C_TEXT, C_BG);
  tft.drawString("2. The setup page should open.", 12, y, 2); y += 20;
  tft.drawString("   If not, browse to:", 12, y, 2); y += 22;
  tft.setTextColor(C_GREEN, C_BG);
  tft.drawString("192.168.4.1", 28, y, 4); y += 34;
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString("3. Enter Wi-Fi + Nightscout details, Save.", 12, y, 2);
  if (firstRunHint) {
    tft.setTextColor(C_ACCENT, C_BG);
    tft.drawString("Or tap the screen to pick Wi-Fi here", 12, y + 24, 2);
  }
}

void drawMessage(const char* title, const char* line) {
  tft.fillScreen(C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_ACCENT, C_BG);
  tft.drawString(title, SCREEN_W / 2, SCREEN_H / 2 - 18, 4);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString(line, SCREEN_W / 2, SCREEN_H / 2 + 16, 2);
  tft.setTextDatum(TL_DATUM);
}

// Start-up screens: the message plus credit and firmware version at the bottom.
void drawBootMessage(const char* line) {
  drawMessage("Nightscout Monitor", line);
  tft.setTextDatum(BC_DATUM);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString("Designed by 1550 Networks", SCREEN_W / 2, SCREEN_H - 26, 2);
  tft.drawString("Firmware " FW_VERSION, SCREEN_W / 2, SCREEN_H - 8, 2);
  tft.setTextDatum(TL_DATUM);
}

// Put the current settings into the setup-portal fields, so saving Wi-Fi there
// doesn't overwrite changes made on the web settings page.
void refreshParams() {
  pUrl->setValue(cfg.url.c_str(), 128);
  pSecret->setValue(cfg.secret.c_str(), 64);
  pUnits->setValue(cfg.mmol ? "mmol" : "mgdl", 6);
  pUL->setValue(bgForForm(cfg.urgentLow).c_str(), 6);
  pL->setValue(bgForForm(cfg.low).c_str(), 6);
  pH->setValue(bgForForm(cfg.high).c_str(), 6);
  pUH->setValue(bgForForm(cfg.urgentHigh).c_str(), 6);
  pSound->setValue(cfg.sound ? "on" : "off", 4);
}

void startWebUi();

void runPortalOnDemand() {
  stopSound();
  if (webRunning) { server.stop(); webRunning = false; }   // portal needs port 80
  refreshParams();
  paramsSaved = false;
  wm.setConfigPortalTimeout(300);           // give up after 5 min, keep monitoring
  wm.startConfigPortal(PORTAL_AP_NAME, strlen(PORTAL_AP_PASSWORD) ? PORTAL_AP_PASSWORD : nullptr);
  if (paramsSaved) readParams();            // harmless repeat, makes sure values stick
  WiFi.mode(WIFI_STA);
  drawMessage("Reconnecting...", WiFi.SSID().c_str());
  for (int i = 0; i < 100 && WiFi.status() != WL_CONNECTED; i++) delay(100);
  if (wgUp) useWifiForInternet();
  startWebUi();
  needRedraw = true;
  lastPollMs = 0;
}

// ---------------------------------------------------------------------------
//  Nightscout API
// ---------------------------------------------------------------------------
// Error codes of our own (HTTP library errors are -1 ... -11)
#define NSERR_BEGIN  -100
#define NSERR_EMPTY  -101
#define NSERR_HTML   -102
#define NSERR_JSON   -103
#define NSERR_NOURL  -104

String lastError = "";        // plain-English reason for the last failure

String describeError(int code) {
  switch (code) {
    case 200: return "OK";
    case 401: return "No access - check the token / API secret";
    case 403: return "Forbidden - token needs the 'readable' role";
    case 404: return "Not found - check the site address";
    case NSERR_BEGIN: return "Bad site address";
    case NSERR_EMPTY: return "Site sent an empty reply";
    case NSERR_HTML:  return "Site sent a web page, not data - check the address";
    case NSERR_NOURL: return "No site address set";
  }
  if (code < 0 && code > -20) return "Connection problem: " + HTTPClient::errorToString(code);
  if (code >= 500) return "Nightscout server error " + String(code);
  return "HTTP " + String(code);
}

int nsGet(String path, JsonDocument& doc, JsonDocument& filter) {
  if (cfg.url.isEmpty()) return NSERR_NOURL;
  bool useToken = cfg.secret.length() && secretIsToken(cfg.secret);
  if (useToken) path += (path.indexOf('?') >= 0 ? "&token=" : "?token=") + cfg.secret;
  String url = cfg.url + path;

  WiFiClientSecure secure;
  WiFiClient plain;
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  secure.setHandshakeTimeout(HTTP_TIMEOUT_MS / 1000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  bool ok;
  if (url.startsWith("https://")) { secure.setInsecure(); ok = http.begin(secure, url); }
  else ok = http.begin(plain, url);
  if (!ok) return NSERR_BEGIN;

  http.addHeader("Accept", "application/json");
  http.addHeader("Accept-Encoding", "identity");
  if (cfg.secret.length() && !useToken) http.addHeader("api-secret", sha1Hex(cfg.secret));

  int code = http.GET();
  if (code == 200) {
    String body = http.getString();             // reads the whole reply (handles chunked replies)
    body.trim();
    if (body.isEmpty()) code = NSERR_EMPTY;
    else if (body[0] == '<') {
      code = NSERR_HTML;
      Serial.println("Reply was HTML:\n" + body.substring(0, 300));
    } else {
      DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
      if (err) {
        Serial.printf("JSON error: %s (%u bytes), starts: %s\n", err.c_str(), body.length(), body.substring(0, 120).c_str());
        lastError = String("Unreadable data (") + err.c_str() + ", " + String(body.length()) + " bytes)";
        code = NSERR_JSON;
      }
    }
  }
  http.end();
  if (code != NSERR_JSON) lastError = describeError(code);
  return code;
}

void addReading(uint32_t t, uint16_t sgv, uint8_t dir) {
  // ignore duplicates (same reading within 60 s)
  for (int i = histCount - 1; i >= 0 && i >= histCount - 30; i--)
    if ((int32_t)(hist[i].t - t) < 60 && (int32_t)(t - hist[i].t) < 60) return;

  if (histCount == MAX_READINGS) {           // drop oldest
    memmove(hist, hist + 1, sizeof(Reading) * (MAX_READINGS - 1));
    histCount--;
  }
  int pos = histCount;                        // insert sorted by time
  while (pos > 0 && hist[pos - 1].t > t) pos--;
  memmove(hist + pos + 1, hist + pos, sizeof(Reading) * (histCount - pos));
  hist[pos] = { t, sgv, dir };
  histCount++;
}

void pruneOld() {
  if (!timeValid()) return;
  uint32_t cutoff = nowEpoch() - 25 * 3600;
  int drop = 0;
  while (drop < histCount && hist[drop].t < cutoff) drop++;
  if (drop) { memmove(hist, hist + drop, sizeof(Reading) * (histCount - drop)); histCount -= drop; }
}

// One request for up to `count` readings, newer than `after` and/or older than `olderThan` (epoch s, 0 = none).
// Returns readings received, or -1 on error.
int fetchPage(int count, uint32_t after, uint32_t olderThan, uint32_t& oldest) {
  String path = "/api/v1/entries/sgv.json?count=" + String(count);
  char buf[24];
  if (after)  { snprintf(buf, sizeof(buf), "%llu", (unsigned long long)after * 1000ULL);  path += "&find%5Bdate%5D%5B%24gt%5D="; path += buf; }
  if (olderThan) { snprintf(buf, sizeof(buf), "%llu", (unsigned long long)olderThan * 1000ULL); path += "&find%5Bdate%5D%5B%24lt%5D="; path += buf; }

  JsonDocument filter;
  filter[0]["sgv"] = true;
  filter[0]["date"] = true;
  filter[0]["direction"] = true;
  JsonDocument doc;

  int code = nsGet(path, doc, filter);
  lastHttpCode = code;
  Serial.printf("GET %s -> %d %s\n", path.c_str(), code, code == 200 ? "" : lastError.c_str());
  if (code != 200) return -1;

  int n = 0;
  oldest = 0xFFFFFFFF;
  for (JsonObject e : doc.as<JsonArray>()) {
    n++;
    int sgv = e["sgv"] | 0;
    double date = e["date"] | 0.0;
    if (date < 1e12) continue;
    uint32_t t = (uint32_t)(date / 1000.0);
    if (t < oldest) oldest = t;
    if (sgv < 20) continue;
    addReading(t, sgv, parseDir(e["direction"].as<const char*>()));
  }
  return n;
}

void fetchIobCob();

// ---- Fetching runs one request per loop() pass, so touch, sound and alarms
//      keep running between requests during the 24-hour refresh.
struct FetchJob {
  bool     running = false;
  bool     full = false;
  bool     entriesDone = false;
  bool     anyOk = false, allOk = true;
  int      page = 0;
  uint32_t newestBefore = 0;
  uint32_t cursor = 0, cutoff = 0;
  // what was on screen before, so we only redraw when something changed
  int      countBefore = 0, codeBefore = 0;
  float    iobBefore = NAN, cobBefore = NAN;
} job;

static bool sameFloat(float a, float b) { return (isnan(a) && isnan(b)) || a == b; }

void startFetch(bool full) {
  job = FetchJob();
  job.running = true;
  job.full = full || histCount == 0;
  job.newestBefore = histCount ? hist[histCount - 1].t : 0;
  job.countBefore = histCount;
  job.codeBefore = lastHttpCode;
  job.iobBefore = iob; job.cobBefore = cob;
  job.cutoff = timeValid() ? nowEpoch() - 24 * 3600 : 0;
}

void finishEntries() {
  if (!job.anyOk) return;                     // nothing arrived: lastHttpCode/lastError hold the failure
  pruneOld();
  lastOkMs = millis();
  uint32_t newest = histCount ? hist[histCount - 1].t : 0;
  if (newest != job.newestBefore) lastNewReadingMs = millis();
  if (job.allOk) {
    lastError = "OK";
    if (job.full) lastFullMs = millis();
  }
  // If only some pages arrived, lastHttpCode keeps the failing code so the
  // error shows, and the full refresh is tried again at the next poll.
}

// Does one request. Returns true when the whole job is finished.
bool fetchStep() {
  if (!job.entriesDone) {
    uint32_t oldest;
    if (!job.full && histCount) {
      // just the new readings since the last one we have
      int n = fetchPage(30, hist[histCount - 1].t, 0, oldest);
      if (n < 0) job.allOk = false; else job.anyOk = true;
      job.entriesDone = true;
    } else {
      // last 24 hours, in small pages of 6 hours so the replies stay small
      const int PAGE = 72;
      int n = fetchPage(PAGE, 0, job.cursor, oldest);
      if (n < 0) {
        job.allOk = false;
        job.entriesDone = true;
      } else {
        job.anyOk = true;
        if (n < PAGE || oldest == 0xFFFFFFFF || oldest <= job.cutoff || ++job.page >= 5) job.entriesDone = true;
        else job.cursor = oldest;
      }
    }
    if (job.entriesDone) finishEntries();
    return false;
  }
  if (job.anyOk) fetchIobCob();               // skip the optional extra request if the site is failing
  job.running = false;
  // A full redraw clears the whole screen, which shows as a flicker, so only
  // do it when something on screen has changed. The clock and "min ago" are
  // updated separately without clearing the screen.
  uint32_t newest = histCount ? hist[histCount - 1].t : 0;
  if (!everPolled || newest != job.newestBefore || histCount != job.countBefore ||
      lastHttpCode != job.codeBefore || !sameFloat(iob, job.iobBefore) || !sameFloat(cob, job.cobBefore))
    dataChanged = true;
  return true;
}

void fetchIobCob() {
  JsonDocument filter;
  filter["iob"]["iob"] = true;
  filter["cob"]["cob"] = true;
  JsonDocument doc;
  String keep = lastError;                    // IOB/COB is optional - don't report its errors
  int code = nsGet("/api/v2/properties/iob,cob", doc, filter);
  lastError = keep;
  if (code == 200) {
    iob = doc["iob"]["iob"].is<float>() ? doc["iob"]["iob"].as<float>() : NAN;
    cob = doc["cob"]["cob"].is<float>() ? doc["cob"]["cob"].as<float>() : NAN;
  } else {
    iob = cob = NAN;
  }
}

// ---------------------------------------------------------------------------
//  Derived values
// ---------------------------------------------------------------------------
const Reading* latest() { return histCount ? &hist[histCount - 1] : nullptr; }

int ageMinutes() {
  const Reading* r = latest();
  if (!r || !timeValid()) return -1;
  int32_t a = (int32_t)(nowEpoch() - r->t);
  return a < 0 ? 0 : a / 60;
}

bool deltaValue(int& out) {
  if (histCount < 2) return false;
  const Reading& a = hist[histCount - 1];
  for (int i = histCount - 2; i >= 0; i--) {
    uint32_t gap = a.t - hist[i].t;
    if (gap < 150) continue;                  // too close (duplicate source)
    if (gap > 600) return false;              // > 10 min: no valid delta
    out = (int)a.sgv - (int)hist[i].sgv;
    if (gap > 420) out = (int)lroundf(out * 300.0f / gap);   // normalise to 5 min
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
//  Drawing
// ---------------------------------------------------------------------------
void drawArrowShape(TFT_eSPI& g, int cx, int cy, float angleDeg, int len, uint16_t col) {
  float a = angleDeg * DEG_TO_RAD;
  float dx = cosf(a), dy = sinf(a);
  float px = -dy, py = dx;                    // perpendicular
  float tipx = cx + dx * len / 2, tipy = cy + dy * len / 2;
  float tailx = cx - dx * len / 2, taily = cy - dy * len / 2;
  float head = len * 0.45f, half = len * 0.32f;
  float bx = tipx - dx * head, by = tipy - dy * head;
  g.drawWideLine(tailx, taily, bx + dx * 2, by + dy * 2, len * 0.18f, col, C_BG);
  g.fillTriangle(tipx, tipy, bx + px * half, by + py * half, bx - px * half, by - py * half, col);
}

void drawTrend(TFT_eSPI& g, uint8_t dir, int cx, int cy, uint16_t col) {
  switch (dir) {
    case D_DOUBLEUP:   drawArrowShape(g, cx - 14, cy, -90, 50, col); drawArrowShape(g, cx + 14, cy, -90, 50, col); break;
    case D_UP:         drawArrowShape(g, cx, cy, -90, 56, col); break;
    case D_45UP:       drawArrowShape(g, cx, cy, -45, 56, col); break;
    case D_FLAT:       drawArrowShape(g, cx, cy,   0, 56, col); break;
    case D_45DOWN:     drawArrowShape(g, cx, cy,  45, 56, col); break;
    case D_DOWN:       drawArrowShape(g, cx, cy,  90, 56, col); break;
    case D_DOUBLEDOWN: drawArrowShape(g, cx - 14, cy, 90, 50, col); drawArrowShape(g, cx + 14, cy, 90, 50, col); break;
    default: break;
  }
}

void drawGraphTo(TFT_eSPI& g, int gx, int gy, int gw, int gh, int hours, int dotR) {
  g.fillRect(gx, gy, gw, gh, C_BG);
  uint32_t tNow = timeValid() ? nowEpoch() : (histCount ? hist[histCount - 1].t : 0);
  if (!tNow) return;
  uint32_t tStart = tNow - hours * 3600;

  int maxV = max(300, cfg.urgentHigh + 30);
  for (int i = 0; i < histCount; i++) if (hist[i].t >= tStart && hist[i].sgv + 20 > maxV) maxV = hist[i].sgv + 20;
  if (maxV > 420) maxV = 420;
  const int minV = 40;
  const int labelH = 12;
  int plotH = gh - labelH;

  auto yOf = [&](int v) { v = constrain(v, minV, maxV); return gy + plotH - 1 - (long)(v - minV) * (plotH - 1) / (maxV - minV); };
  auto xOf = [&](uint32_t t) { return gx + (long)(t - tStart) * (gw - 1) / (hours * 3600L); };

  // target band + lines
  int yH = yOf(cfg.high), yL = yOf(cfg.low);
  g.fillRect(gx, yH, gw, yL - yH, C_BAND);
  for (int x = gx; x < gx + gw; x += 6) {
    g.drawFastHLine(x, yOf(cfg.urgentLow), 3, 0x7800);
    g.drawFastHLine(x, yOf(cfg.urgentHigh), 3, 0x7800);
  }

  // hour gridlines + labels
  g.setTextColor(C_DIM, C_BG);
  g.setTextDatum(TC_DATUM);
  int step = hours > 6 ? 3 : 1;
  for (uint32_t t = (tStart / 3600 + 1) * 3600; t <= tNow; t += 3600) {
    time_t tt = t;
    struct tm lt; localtime_r(&tt, &lt);
    if (lt.tm_hour % step) continue;
    int x = xOf(t);
    for (int y = gy; y < gy + plotH; y += 4) g.drawPixel(x, y, C_GRID);
    char lbl[4]; snprintf(lbl, sizeof(lbl), "%02d", lt.tm_hour);
    g.drawString(lbl, x, gy + plotH + 2, 1);
  }
  g.setTextDatum(TL_DATUM);

  // y-axis labels for target range
  g.setTextColor(C_DIM);
  g.drawString(fmtBg(cfg.high), gx + 2, yH - 9, 1);
  g.drawString(fmtBg(cfg.low), gx + 2, yL + 2, 1);

  // readings
  for (int i = 0; i < histCount; i++) {
    if (hist[i].t < tStart) continue;
    int x = xOf(hist[i].t), y = yOf(hist[i].sgv);
    if (dotR <= 1) g.fillRect(x, y - 1, 2, 2, colourFor(hist[i].sgv));
    else g.fillCircle(x, y, dotR, colourFor(hist[i].sgv));
  }
}

// Draws the graph off-screen first (when there's memory for it) and copies it
// over in one go, so the graph updates without blanking.
void drawGraph(int gx, int gy, int gw, int gh, int hours, int dotR) {
  TFT_eSprite spr(&tft);
  spr.setTextFont(1);   // TFT_eSPI leaves a new sprite's font pointer unset; on the S3 that crashed the first draw
  spr.setColorDepth(8);
  if (ESP.getMaxAllocHeap() > (uint32_t)(gw * gh + 40000) && spr.createSprite(gw, gh)) {
    drawGraphTo(spr, 0, 0, gw, gh, hours, dotR);
    spr.pushSprite(gx, gy);
    spr.deleteSprite();
  } else {
    drawGraphTo(tft, gx, gy, gw, gh, hours, dotR);
  }
}

// Speaker button, always next to the clock: slate = sound on, red with a cross = off
const int SPK_X = 80, SPK_Y = 4, SPK_W = 38, SPK_H = 21;
void drawSpeakerButton() {
  uint16_t bg = cfg.sound ? C_BTN : C_RED;
  tft.fillRoundRect(SPK_X, SPK_Y, SPK_W, SPK_H, 5, bg);
  int x = SPK_X + 7, y = SPK_Y + SPK_H / 2;
  tft.fillRect(x, y - 3, 5, 7, C_TEXT);
  tft.fillTriangle(x + 3, y, x + 11, y - 8, x + 11, y + 8, C_TEXT);
  for (int i = 0; i < 2; i++) {               // two lines thick
    if (cfg.sound) {                          // sound waves
      tft.drawLine(x + 15 + i, y - 3, x + 15 + i, y + 3, C_TEXT);
      tft.drawLine(x + 20 + i, y - 6, x + 20 + i, y + 6, C_TEXT);
    } else {
      tft.drawLine(x + 15 + i, y - 4, x + 23 + i, y + 4, C_TEXT);
      tft.drawLine(x + 15 + i, y + 4, x + 23 + i, y - 4, C_TEXT);
    }
  }
}

void drawHeader() {
  tft.fillRect(0, 0, SCREEN_W, 26, C_BG);
  tft.setTextDatum(TL_DATUM);

  // clock
  tft.setTextColor(C_TEXT, C_BG);
  if (timeValid()) {
    time_t t = time(nullptr); struct tm lt; localtime_r(&t, &lt);
    char buf[8]; strftime(buf, sizeof(buf), "%H:%M", &lt);
    tft.drawString(buf, 8, 3, 4);
  } else {
    tft.drawString("--:--", 8, 3, 4);
  }

  drawSpeakerButton();

  // connection status
  tft.setTextDatum(TR_DATUM);
  int iconRight = SCREEN_W - 36;              // where the VPN badge ends (left of the Wi-Fi bars)
  if (WiFi.status() != WL_CONNECTED) {
    tft.setTextColor(C_RED, C_BG);
    tft.drawString("No WiFi", SCREEN_W - 6, 7, 2);
    iconRight = SCREEN_W - 6 - tft.textWidth("No WiFi", 2) - 6;
  } else if (everPolled && lastHttpCode != 200) {
    tft.setTextColor(C_RED, C_BG);
    String e = lastHttpCode == 401 ? "NS: no access"
             : cfg.wgOn && cfg.mqOn ? "NS error" : "NS error - see Info";   // short when both badges need room
    tft.drawString(e, SCREEN_W - 6, 7, 2);
    iconRight = SCREEN_W - 6 - tft.textWidth(e, 2) - 6;
  } else {
    int rssi = WiFi.RSSI();
    int bars = rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) {
      int h = 4 + i * 4;
      int x = SCREEN_W - 30 + i * 6;
      if (i < bars) tft.fillRect(x, 20 - h, 4, h, C_TEXT);
      else tft.drawRect(x, 20 - h, 4, h, C_DIM);
    }
  }

  // VPN badge: solid green = tunnel connected, grey outline = turned on but not connected
  if (cfg.wgOn) {
    const int bw = 34, bh = 18, by = 4;
    int bx = iconRight - bw;
    tft.setTextDatum(MC_DATUM);
    if (wgConnected()) {
      tft.fillRoundRect(bx, by, bw, bh, 4, C_GREEN);
      tft.setTextColor(C_BG, C_GREEN);
    } else {
      tft.drawRoundRect(bx, by, bw, bh, 4, C_DIM);
      tft.setTextColor(C_DIM, C_BG);
    }
    tft.drawString("VPN", bx + bw / 2, by + bh / 2 + 1, 2);
    iconRight = bx - 6;
  }

  // MQTT badge, same colours as the VPN one
  if (cfg.mqOn) {
    const int bw = 26, bh = 18, by = 4;
    int bx = iconRight - bw;
    tft.setTextDatum(MC_DATUM);
    if (mqttConnected()) {
      tft.fillRoundRect(bx, by, bw, bh, 4, C_GREEN);
      tft.setTextColor(C_BG, C_GREEN);
    } else {
      tft.drawRoundRect(bx, by, bw, bh, 4, C_DIM);
      tft.setTextColor(C_DIM, C_BG);
    }
    tft.drawString("MQ", bx + bw / 2, by + bh / 2 + 1, 2);
    iconRight = bx - 6;
  }

  // IOB / COB in the space left between the speaker button and the icons, shortened if it's tight
  bool problem = WiFi.status() != WL_CONNECTED || (everPolled && lastHttpCode != 200);
  if (!problem && (!isnan(iob) || !isnan(cob))) {
    int left = SPK_X + SPK_W + 6, room = iconRight - left;
    String i = isnan(iob) ? String("") : String(iob, 2) + "u", c = isnan(cob) ? String("") : String((int)lroundf(cob)) + "g";
    String mid = (i.length() ? "IOB " + i : String("")) + (i.length() && c.length() ? "   " : "") + (c.length() ? "COB " + c : String(""));
    if (tft.textWidth(mid, 2) > room) mid = i + (i.length() && c.length() ? "  " : "") + c;
    if (tft.textWidth(mid, 2) <= room) {
      tft.setTextColor(C_ACCENT, C_BG);
      tft.setTextDatum(TC_DATUM);
      tft.drawString(mid, left + room / 2, 7, 2);
    }
  }
  tft.setTextDatum(TL_DATUM);
  tft.drawFastHLine(0, 27, SCREEN_W, C_DARK);
}

void drawStatusLine() {
  const int y = 112;
  tft.fillRect(0, y, SCREEN_W, 26, C_BG);
  const Reading* r = latest();

  if (alarmActive) {
    uint16_t col = (alarmLevel == AL_URGENT_LOW || alarmLevel == AL_URGENT_HIGH) ? C_RED : C_AMBER;
    if (alarmLevel == AL_STALE) col = C_DIM;
    tft.fillRoundRect(6, y, SCREEN_W - 12, 26, 6, col);
    tft.setTextColor(C_BG, col);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(String(ALARM_NAMES[alarmLevel]) + (cfg.sound ? "  -  tap to snooze" : "  (sound off)  -  tap to snooze"), SCREEN_W / 2, y + 13, 2);
    tft.setTextDatum(TL_DATUM);
    return;
  }

  if (!r) return;
  int d;
  tft.setTextColor(C_TEXT, C_BG);
  if (deltaValue(d)) tft.drawString(fmtDelta(d) + " " + unitName(), 10, y, 4);
  else tft.drawString(String("-- ") + unitName(), 10, y, 4);

  int age = ageMinutes();
  String a = age < 0 ? "" : age == 0 ? "now" : String(age) + " min ago";
  tft.setTextColor(age >= STALE_MINUTES ? C_AMBER : C_DIM, C_BG);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(a, SCREEN_W - 10, y, 4);
  tft.setTextDatum(TL_DATUM);
}

// The big reading, its arrow and HIGH/LOW, all in one colour. dy shifts it up
// when drawing into the off-screen copy of that strip.
const int READ_Y = 28, READ_H = 84;           // the strip between the header and the status line
void drawReadingTo(TFT_eSPI& g, int dy, const Reading* r, uint16_t col, bool stale) {
  String v = fmtBg(r->sgv);
  if (r->sgv >= 400) v = cfg.mmol ? "22.2" : "400";
  int w = tft.textWidth(v, 8);
  int x = max(6, (236 - w) / 2);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(col, C_BG);
  g.drawString(v, x, 32 - dy, 8);
  if (stale) g.fillRect(x - 4, 68 - dy, w + 8, 4, col);
  if (r->sgv >= 400 || r->sgv <= 39) g.drawString(r->sgv >= 400 ? "HIGH" : "LOW", x + w + 2, 34 - dy, 2);
  if (!stale) drawTrend(g, r->dir, 278, 70 - dy, col);
}

void drawReading(const Reading* r, uint16_t col, bool stale) {
  // one-colour strip: 1 bit per pixel is only ~3.4 KB
  TFT_eSprite spr(&tft);
  spr.setTextFont(1);   // TFT_eSPI leaves a new sprite's font pointer unset; on the S3 that crashed the first draw
  spr.setColorDepth(1);
  if (spr.createSprite(SCREEN_W, READ_H)) {
    spr.fillSprite(0);
    drawReadingTo(spr, READ_Y, r, TFT_WHITE, stale);   // any set bit; real colour applied on push
    spr.setBitmapColor(col, C_BG);
    spr.pushSprite(0, READ_Y);
    spr.deleteSprite();
  } else {
    tft.fillRect(0, READ_Y, SCREEN_W, READ_H, C_BG);
    drawReadingTo(tft, 0, r, col, stale);
  }
}

int nowLayout = 0;                            // what the main screen is showing: 1 not set up, 2 no readings, 3 reading

// clear=false: just update the parts that change (used when new data arrives)
void drawNowScreen(bool clear = true) {
  const Reading* r = latest();
  int layout = cfg.url.isEmpty() ? 1 : !r ? 2 : 3;
  if (layout != nowLayout || layout != 3) clear = true;
  nowLayout = layout;
  if (clear) tft.fillScreen(C_BG);
  drawHeader();

  if (cfg.url.isEmpty()) {
    String l = WiFi.status() == WL_CONNECTED ? "Open http://" + WiFi.localIP().toString() + " to set up"
                                             : String("Hold the screen for 3 seconds to open setup");
    drawMessage("Not set up yet", l.c_str());
    return;
  }
  if (!r) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString(everPolled ? "No readings yet" : "Connecting to Nightscout...", SCREEN_W / 2, 80, 4);
    tft.drawString(urlHost(), SCREEN_W / 2, 112, 2);
    if (everPolled && lastHttpCode != 200) {
      tft.setTextColor(C_RED, C_BG);
      tft.drawString(lastError, SCREEN_W / 2, 140, 2);
      tft.setTextColor(C_DIM, C_BG);
      tft.drawString("(code " + String(lastHttpCode) + ")", SCREEN_W / 2, 160, 2);
    }
    tft.setTextDatum(TL_DATUM);
    if (alarmActive) drawStatusLine();          // "NO DATA - tap to snooze"
    return;
  }

  int age = ageMinutes();
  bool stale = age >= STALE_MINUTES;
  uint16_t col = stale ? C_DIM : colourFor(r->sgv);
  drawReading(r, col, stale);

  drawStatusLine();
  drawGraph(0, 142, SCREEN_W, 98, GRAPH_HOURS, 2);
}

struct DayStats { int n = 0, inRange = 0, low = 0, high = 0; long sum = 0; };
DayStats dayStats() {
  DayStats d;
  uint32_t tStart = timeValid() ? nowEpoch() - 24 * 3600 : 0;
  for (int i = 0; i < histCount; i++) {
    if (hist[i].t < tStart) continue;
    int s = hist[i].sgv; d.n++; d.sum += s;
    if (s < cfg.low) d.low++; else if (s > cfg.high) d.high++; else d.inRange++;
  }
  return d;
}

void draw24hScreen(bool clear = true) {
  if (clear) tft.fillScreen(C_BG);
  else tft.fillRect(0, 28, SCREEN_W, 82, C_BG);  // just the stats; the graph replaces itself
  drawHeader();

  // stats over last 24h
  DayStats d = dayStats();
  int n = d.n, inR = d.inRange, lo = d.low, hi = d.high; long sum = d.sum;

  tft.setTextColor(C_TEXT, C_BG);
  tft.drawString("Last 24 hours", 10, 32, 2);
  if (n) {
    int y = 52;
    auto stat = [&](int x, const char* label, String val, uint16_t c) {
      tft.setTextColor(C_DIM, C_BG);  tft.drawString(label, x, y, 2);
      tft.setTextColor(c, C_BG);      tft.drawString(val, x, y + 14, 4);
    };
    stat(10,  "In range", String(inR * 100 / n) + "%", C_GREEN);
    stat(92,  "Low",      String(lo * 100 / n) + "%", lo ? C_RED : C_DIM);
    stat(156, "High",     String(hi * 100 / n) + "%", hi ? C_AMBER : C_DIM);
    stat(226, "Average",  fmtBg(sum / n), C_TEXT);
    // range bar
    int bx = 10, bw = SCREEN_W - 20, by = 96;
    int wl = bw * lo / n, wh = bw * hi / n;
    tft.fillRect(bx, by, wl, 6, C_RED);
    tft.fillRect(bx + wl, by, bw - wl - wh, 6, C_GREEN);
    tft.fillRect(bx + bw - wh, by, wh, 6, C_AMBER);
  } else {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("No data", 10, 56, 4);
  }
  drawGraph(0, 110, SCREEN_W, 130, 24, 1);
}

// clear=false updates the values in place (no flicker) for the periodic refresh
void drawInfoScreen(bool clear = true) {
  if (clear) tft.fillScreen(C_BG);
  drawHeader();
  int y = 34;
  auto row = [&](const char* k, String v, uint16_t c = C_TEXT) {
    tft.setTextColor(C_DIM, C_BG); tft.drawString(k, 10, y, 2);
    tft.setTextColor(c, C_BG);
    tft.setTextPadding(SCREEN_W - 100 - 4);     // blank out the rest of the old value
    tft.drawString(v, 100, y, 2);
    tft.setTextPadding(0);
    y += 18;
  };
  row("Nightscout", cfg.url.length() ? urlHost() : String("(not set)"));
  row("Auth", cfg.secret.isEmpty() ? "none" : secretIsToken(cfg.secret) ? "access token" : "API secret");
  String st = !everPolled ? String("waiting") : lastHttpCode == 200 ? String("OK") : lastError;
  if (st.length() > 34) st = st.substring(0, 33) + "~";
  if (lastOkMs && lastHttpCode == 200) st += "  (" + String((millis() - lastOkMs) / 1000) + "s ago)";
  row("Last fetch", st, lastHttpCode == 200 ? C_GREEN : C_AMBER);
  row("Readings", String(histCount));
  row("Wi-Fi", WiFi.status() == WL_CONNECTED ? WiFi.SSID() + "  " + String(WiFi.RSSI()) + " dBm" : String("disconnected"));
  row("Settings", WiFi.status() == WL_CONNECTED ? "http://" + WiFi.localIP().toString() : String("-"), C_ACCENT);
  row("VPN", wgStatusText(), wgConnected() ? C_GREEN : (cfg.wgOn ? C_AMBER : C_DIM));
  row("Alarms", "U.low " + fmtBg(cfg.urgentLow) + "  low " + fmtBg(cfg.low) +
                "  high " + fmtBg(cfg.high) + "  U.high " + fmtBg(cfg.urgentHigh));
  if (soundFault) row("Sound", "FAULT - no speaker output", C_RED);
  else row("Sound", String(cfg.sound ? "on" : "off") + "        Firmware " FW_VERSION);
#if defined(ST7789_DRIVER)
  row("Screen", "ST7789 driver  " + String(tft.width()) + "x" + String(tft.height()));
#elif defined(ILI9341_2_DRIVER)
  row("Screen", "ILI9341_2 driver  " + String(tft.width()) + "x" + String(tft.height()));
#elif defined(ILI9341_DRIVER)
  row("Screen", "ILI9341 driver  " + String(tft.width()) + "x" + String(tft.height()));
#else
  row("Screen", "other driver (wrong!)", C_RED);
#endif
  y += 4;
  tft.setTextColor(C_ACCENT, C_BG);
  tft.drawString("nightscout.local  -  hold 3 s for Wi-Fi setup", 10, y, 2);
}

void drawScreen() {
  switch (screen) {
    case 0: drawNowScreen(); break;
    case 1: draw24hScreen(); break;
    default: drawInfoScreen(); break;
  }
  lastDrawMs = millis();
  needRedraw = false;
  dataChanged = false;
}

void drawAlarmBorder(bool on);

// Big message for a moment after the speaker button is tapped. loop() puts the
// normal screen back, straight away if an alarm starts.
uint32_t noticeUntil = 0;                     // 0 = not showing
void showSoundNotice() {
  tft.fillRect(0, 28, SCREEN_W, SCREEN_H - 28, C_BG);
  drawHeader();
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(cfg.sound ? C_GREEN : C_RED, C_BG);
  tft.drawString(cfg.sound ? "Alarm sound is ON" : "Alarm sound is OFF", SCREEN_W / 2, 100, 4);
  tft.setTextColor(C_TEXT, C_BG);
  tft.drawString(cfg.sound ? "Tap the speaker to turn it off" : "Alarms will only show on the screen", SCREEN_W / 2, 134, 2);
  if (!cfg.sound) tft.drawString("Tap the speaker to turn it back on", SCREEN_W / 2, 154, 2);
  tft.setTextDatum(TL_DATUM);
  noticeUntil = millis() + SOUND_NOTICE_MS;
  if (!noticeUntil) noticeUntil = 1;
}

// New data arrived: update what changed without clearing the screen.
void drawScreenPartial() {
  switch (screen) {
    case 0: drawNowScreen(false); if (alarmActive) drawAlarmBorder(flashOn); break;
    case 1: draw24hScreen(false); break;
    default: drawInfoScreen(false); break;
  }
  lastDrawMs = millis();
  dataChanged = false;
}

void drawAlarmBorder(bool on) {
  uint16_t col = on ? ((alarmLevel == AL_URGENT_LOW || alarmLevel == AL_URGENT_HIGH) ? C_RED :
                       alarmLevel == AL_STALE ? C_DIM : C_AMBER) : C_BG;
  for (int i = 0; i < 4; i++) tft.drawRect(i, i, SCREEN_W - 2 * i, SCREEN_H - 2 * i, col);
}

// ---------------------------------------------------------------------------
//  Alarms
// ---------------------------------------------------------------------------
AlarmLvl computeLevel() {
  const Reading* r = latest();
  if (cfg.url.isEmpty()) return AL_NONE;
  const uint32_t staleMs = STALE_MINUTES * 60000UL;
  // never had a reading (wrong address, bad token, site down): same as stale data
  if (!r) return elapsed(dataWaitStartMs, staleMs) ? AL_STALE : AL_NONE;
  int age = ageMinutes();
  if (age >= STALE_MINUTES) return AL_STALE;
  // no clock yet: judge staleness by how long since the newest reading changed
  if (age < 0 && elapsed(lastNewReadingMs, staleMs)) return AL_STALE;
  if (r->sgv <= cfg.urgentLow)  return AL_URGENT_LOW;
  if (r->sgv >= cfg.urgentHigh) return AL_URGENT_HIGH;
  if (r->sgv < cfg.low)         return AL_LOW;
  if (r->sgv > cfg.high)        return AL_HIGH;
  return AL_NONE;
}

uint32_t repeatMs(AlarmLvl l) {
  switch (l) {
    case AL_URGENT_LOW:  return REPEAT_URGENT_LOW * 1000UL;
    case AL_LOW:         return REPEAT_LOW * 1000UL;
    case AL_URGENT_HIGH: return REPEAT_URGENT_HIGH * 1000UL;
    case AL_HIGH:        return REPEAT_HIGH * 1000UL;
    default:             return REPEAT_STALE * 1000UL;
  }
}

uint32_t snoozeMs(AlarmLvl l) {
  switch (l) {
    case AL_URGENT_LOW:  return SNOOZE_URGENT_LOW * 60000UL;
    case AL_LOW:         return SNOOZE_LOW * 60000UL;
    case AL_URGENT_HIGH: return SNOOZE_URGENT_HIGH * 60000UL;
    case AL_HIGH:        return SNOOZE_HIGH * 60000UL;
    default:             return SNOOZE_STALE * 60000UL;
  }
}

const Note* patternFor(AlarmLvl l) {
  switch (l) {
    case AL_URGENT_LOW:  return PAT_URGENT_LOW;
    case AL_LOW:         return PAT_LOW;
    case AL_URGENT_HIGH:
    case AL_HIGH:        return PAT_HIGH;
    default:             return PAT_STALE;
  }
}

void updateAlarm() {
  AlarmLvl lvl = computeLevel();
  bool active = lvl != AL_NONE && !before(snoozeUntil[lvl]);

  if (active && lvl != alarmLevel) {            // the same alarm coming back after a snooze isn't counted again
    alarmCount++;
    lastAlarm = lvl;
    lastAlarmTime = timeValid() ? nowEpoch() : 0;
  }
  if (lvl != alarmLevel || active != alarmActive) {
    if (active && (!alarmActive || lvl != alarmLevel)) {
      screen = 0;                               // jump to the main view
      wakeUntilMs = millis() + WAKE_SECONDS * 1000UL;
      alarmSoundedOnce[lvl] = false;
    }
    if (!active) stopSound();
    alarmLevel = lvl;
    alarmActive = active;
    needRedraw = true;
  }

  if (alarmActive) {
    if (!alarmSoundedOnce[lvl] || elapsed(lastAlarmSound[lvl], repeatMs(lvl))) {
      playPattern(patternFor(lvl));
      lastAlarmSound[lvl] = millis();
      alarmSoundedOnce[lvl] = true;
    }
    if (elapsed(lastFlashMs, 600)) {
      flashOn = !flashOn;
      lastFlashMs = millis();
      if (screen == 0) drawAlarmBorder(flashOn);
    }
  }
}

void snoozeAlarm() {
  if (alarmLevel == AL_NONE) return;
  snoozeUntil[alarmLevel] = millis() + snoozeMs(alarmLevel);
  // snoozing urgent also quietens the matching non-urgent alarm
  if (alarmLevel == AL_URGENT_LOW)  snoozeUntil[AL_LOW]  = snoozeUntil[alarmLevel];
  if (alarmLevel == AL_URGENT_HIGH) snoozeUntil[AL_HIGH] = snoozeUntil[alarmLevel];
  stopSound();
  alarmActive = false;
  needRedraw = true;
}

// ---------------------------------------------------------------------------
//  Backlight + LED
// ---------------------------------------------------------------------------
bool isNight() {
  if (cfg.nightStart == cfg.nightEnd || !timeValid()) return false;
  time_t t = time(nullptr); struct tm lt; localtime_r(&t, &lt);
  int h = lt.tm_hour;
  if (cfg.nightStart > cfg.nightEnd) return h >= cfg.nightStart || h < cfg.nightEnd;
  return h >= cfg.nightStart && h < cfg.nightEnd;
}

void updateBacklight() {
  bool dim = isNight() && !alarmActive && !before(wakeUntilMs);
  isDimmed = dim;
  setBacklight(dim ? cfg.briNight : cfg.briDay);
}

void updateLed() {
  if (WiFi.status() != WL_CONNECTED || (everPolled && lastHttpCode != 200)) { setLed(false, false, true); return; }
  const Reading* r = latest();
  if (!r) { setLed(false, false, false); return; }
  if (isDimmed && !alarmActive) { setLed(false, false, false); return; }
  if (alarmActive && !flashOn) { setLed(false, false, false); return; }
  if (ageMinutes() >= STALE_MINUTES) { setLed(false, false, true); return; }
  uint16_t c = colourFor(r->sgv);
  if (c == C_RED) setLed(true, false, false);
  else if (c == C_AMBER) setLed(true, true, false);
  else setLed(false, true, false);
}

// ---------------------------------------------------------------------------
//  Touch
// ---------------------------------------------------------------------------
#if BOARD_WAVESHARE_S3
// Capacitive touch: CST328 on V1 boards, CST3530 on V2 boards. Same pins,
// different I2C address and register layout; found at start-up.
#define CST328_ADDR  0x1A
#define CST3530_ADDR 0x58
uint8_t  capChip = 0;                        // 0 none, 1 CST328, 2 CST3530
int      capX = 0, capY = 0;
bool     capHeld = false;
uint32_t capLastSeen = 0, capLastPoll = 0;

bool capRead(uint8_t addr, uint32_t reg, uint8_t regLen, uint8_t* data, uint8_t len) {
  Wire.beginTransmission(addr);
  for (int i = regLen - 1; i >= 0; i--) Wire.write((uint8_t)(reg >> (8 * i)));
  if (Wire.endTransmission(regLen == 2)) return false;   // CST3530 wants a repeated start
  if (Wire.requestFrom(addr, len) != len) return false;
  for (int i = 0; i < len; i++) data[i] = Wire.read();
  return true;
}

bool capWrite(uint8_t addr, uint32_t reg, uint8_t regLen, const uint8_t* data = nullptr, uint8_t len = 0) {
  Wire.beginTransmission(addr);
  for (int i = regLen - 1; i >= 0; i--) Wire.write((uint8_t)(reg >> (8 * i)));
  for (int i = 0; i < len; i++) Wire.write(data[i]);
  return Wire.endTransmission(true) == 0;
}

void touchInit() {
  Wire.begin(TOUCH_SDA, TOUCH_SCL, 400000);
  Wire.setTimeOut(20);
  pinMode(TOUCH_INT_PIN, INPUT);
  pinMode(TOUCH_RST_PIN, OUTPUT);
  // CST328: reset, then check its signature (0xCACA) and switch to normal mode
  digitalWrite(TOUCH_RST_PIN, HIGH); delay(50);
  digitalWrite(TOUCH_RST_PIN, LOW);  delay(5);
  digitalWrite(TOUCH_RST_PIN, HIGH); delay(50);
  uint8_t b[4] = {0};
  if (capWrite(CST328_ADDR, 0xD101, 2) && capRead(CST328_ADDR, 0xD1FC, 2, b, 4) &&
      ((b[3] << 8) | b[2]) == 0xCACA) {
    capWrite(CST328_ADDR, 0xD109, 2);
    capChip = 1;
    Serial.println("Touch: CST328");
    return;
  }
  // CST3530 (V2 boards)
  digitalWrite(TOUCH_RST_PIN, LOW);  delay(100);
  digitalWrite(TOUCH_RST_PIN, HIGH); delay(500);
  Wire.beginTransmission(CST3530_ADDR);
  if (Wire.endTransmission(true) == 0) { capChip = 2; Serial.println("Touch: CST3530"); return; }
  Serial.println("Touch: no controller found");
}

// One reading straight from the controller (panel units, portrait 240x320)
bool capPoll(int& x, int& y) {
  uint8_t d[9] = {0}, zero = 0;
  if (capChip == 1) {
    if (!capRead(CST328_ADDR, 0xD005, 2, d, 1)) return false;
    uint8_t n = d[0] & 0x0F;
    bool ok = n > 0 && n <= 5 && capRead(CST328_ADDR, 0xD000, 2, d, 5);
    capWrite(CST328_ADDR, 0xD005, 2, &zero, 1);           // clear for the next report
    if (!ok) return false;
    x = (d[1] << 4) | (d[3] >> 4);
    y = (d[2] << 4) | (d[3] & 0x0F);
    return true;
  }
  if (capChip == 2) {
    if (!capRead(CST3530_ADDR, 0xD0070000, 4, d, 9)) return false;
    capWrite(CST3530_ADDR, 0xD00002AB, 4);                // end of read
    uint8_t n = d[3] & 0x0F;
    if (n == 0 || n > 5 || (d[8] & 0xF0) == 0) return false;
    x = ((d[7] & 0x0F) << 8) | d[4];
    y = ((d[7] & 0xF0) << 4) | d[5];
    return true;
  }
  return false;
}

// Counts as held while a touch was reported in the last 80 ms, so gaps
// between the controller's reports don't look like the finger lifting.
bool capTouch(int& x, int& y) {
  if (!capLastPoll || elapsed(capLastPoll, 10)) {
    capLastPoll = millis();
    int px, py;
    if (capPoll(px, py)) { capX = px; capY = py; capLastSeen = millis(); capHeld = true; }
  }
  if (capHeld && elapsed(capLastSeen, 80)) capHeld = false;
  x = capX; y = capY;
  return capHeld;
}

bool touchPressed() { int x, y; return capTouch(x, y); }
#else
void touchInit() {
  touchSPI.begin(TOUCH_SCK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS_PIN);
  touch.begin(touchSPI);
}
bool touchPressed() { return touch.touched(); }
#endif

bool     touchDown = false;
uint32_t touchStart = 0, touchUpAt = 0;
bool     longFired = false;
bool     tapSeen = false;                     // where the current press landed is known
int      tapRawX = 0, tapRawY = 0;

// in the on-screen setup section
bool rawTouch(int& rx, int& ry);
void mapTouch(int rx, int ry, int& x, int& y);
bool touchCalibrated();
bool calibrateTouch();

void toggleSound() {
  cfg.sound = !cfg.sound;
  saveSettings();
  if (cfg.sound) playPattern(PAT_SOUND_ON); else stopSound();
  showSoundNotice();
}

// The speaker button, with a wide margin so it's easy to hit.
bool tapOnSpeaker() {
  if (!tapSeen || !touchCalibrated()) return false;
  int x, y;
  mapTouch(tapRawX, tapRawY, x, y);
  return x >= SPK_X - 22 && x < SPK_X + SPK_W + 22 && y < SPK_Y + SPK_H + 25;
}

void handleTouch() {
  bool pressed = touchPressed();
  if (pressed && !touchDown && elapsed(touchUpAt, 120)) {
    touchDown = true; touchStart = millis(); longFired = false; tapSeen = false;
  } else if (pressed && touchDown) {
    if (!tapSeen && elapsed(touchStart, 15)) tapSeen = rawTouch(tapRawX, tapRawY);   // once the press has settled
    if (!longFired && elapsed(touchStart, LONG_PRESS_MS)) {
      longFired = true;
      playPattern(PAT_CLICK);
      setupMenu();
    }
  } else if (!pressed && touchDown) {
    touchDown = false; touchUpAt = millis();
    if (longFired) return;
    if (!elapsed(touchStart, 30)) return;     // glitch
    // a tap
    bool wasDim = isDimmed;
    wakeUntilMs = millis() + WAKE_SECONDS * 1000UL;
    if (alarmActive) { snoozeAlarm(); updateBacklight(); return; }
    if (wasDim) { updateBacklight(); return; } // first tap at night only wakes the screen
    if (!touchCalibrated()) {                  // the speaker button needs to know where taps land
      static bool asked = false;
      if (!asked) { asked = true; calibrateTouch(); needRedraw = true; return; }
    }
    if (tapOnSpeaker()) { toggleSound(); return; }
    if (noticeUntil) { noticeUntil = 0; needRedraw = true; return; }   // just closes the message
    playPattern(PAT_CLICK);
    screen = (screen + 1) % NUM_SCREENS;
    needRedraw = true;
  }
}

// ---- MQTT state, shared with the sections below ----
volatile MqttState mqttState = MQ_OFF;
volatile uint32_t  mqttConnects = 0;      // goes up on each new connection
bool               mqttViaVpn = false;    // these three are fixed at start-up
bool               mqttWss = false;
String             mqttWhere;             // "host:port"
volatile int       mqttHttpCode = 0;      // the web server's answer when WSS was refused
volatile bool      mqttListening = false; // the broker accepted our request for commands
volatile bool      mqttRemoteOn = false;  // ... and for remote control
volatile bool      mqttRebootAsked = false;
String             mqttLastCommand;       // what came of the last command
bool               mqttCommandDone = false;   // it's new: send the state straight away
QueueHandle_t      mqttQueue = nullptr;   // one waiting message (char*, freed by the task)

extern bool fwOnTrial;

// ---------------------------------------------------------------------------
//  WireGuard remote access
//  The tunnel is only used to reach this monitor from your router's side.
//  Nightscout traffic still goes straight out over Wi-Fi, so a VPN outage
//  can never stop readings or alarms.
// ---------------------------------------------------------------------------
#if ENABLE_WIREGUARD
WireGuard wg;
#endif

bool wgConfigured(const Settings& c) {
  return c.wgPriv.length() >= 40 && c.wgPeerPub.length() >= 40 && c.wgHost.length() && c.wgPort > 0;
}

// The WireGuard library makes the tunnel the default route; put it back on
// Wi-Fi so only traffic for the tunnel subnet uses the VPN.
void useWifiForInternet() {
  uint32_t ip = (uint32_t)WiFi.localIP();
  for (struct netif* n = netif_list; n; n = n->next) {
    if (ip4_addr_get_u32(netif_ip4_addr(n)) == ip) { netif_set_default(n); return; }
  }
}

void wgStart() {
#if ENABLE_WIREGUARD
  if (wgUp || !cfg.wgOn) return;
  if (!wgConfigured(cfg)) { wgStatus = "not fully set up"; return; }
  if (WiFi.status() != WL_CONNECTED || !timeValid()) return;   // WireGuard needs the correct time
  if (wgLastTry && !elapsed(wgLastTry, 60000)) return;
  wgLastTry = millis();

  IPAddress local, gw, mask;
  if (!local.fromString(cfg.wgAddr) || !gw.fromString(cfg.wgGw) || !mask.fromString(WG_TUNNEL_MASK)) {
    wgStatus = "tunnel address not valid"; return;
  }
  WiFi.hostByName(cfg.wgHost.c_str(), wgEndpointIp);
  Serial.printf("Starting WireGuard to %s:%d as %s\n", cfg.wgHost.c_str(), cfg.wgPort, cfg.wgAddr.c_str());
  // 5-argument begin() exists in every version of the library; it sets the tunnel
  // up as a /32, so set the real subnet + router IP on the interface afterwards.
  if (wg.begin(local, cfg.wgPriv.c_str(), cfg.wgHost.c_str(), cfg.wgPeerPub.c_str(), (uint16_t)cfg.wgPort)) {
    for (struct netif* n = netif_list; n; n = n->next) {
      if (n->name[0] == 'w' && n->name[1] == 'g') {
        ip4_addr_t m, g;
        m.addr = (uint32_t)mask;
        g.addr = (uint32_t)gw;
        netif_set_netmask(n, &m);
        netif_set_gw(n, &g);
      }
    }
    useWifiForInternet();
    wgUp = true;
    wgStatus = "on - " + cfg.wgAddr;
    wgLastDns = millis();
    wgLastPing = 0;
  } else {
    wgStatus = "can't find " + cfg.wgHost;
  }
#else
  wgStatus = "not built in";
#endif
}

void wgLoop() {
#if ENABLE_WIREGUARD
  if (!cfg.wgOn) return;
  if (!wgUp) { wgStart(); return; }
  if (WiFi.status() != WL_CONNECTED) return;

  // small packet to the router through the tunnel keeps it open through NAT
  if (wgLastPing == 0 || elapsed(wgLastPing, WG_KEEPALIVE_SECONDS * 1000UL)) {
    wgLastPing = millis();
    IPAddress gw;
    if (gw.fromString(cfg.wgGw)) { wgUdp.beginPacket(gw, 9); wgUdp.write((uint8_t)0); wgUdp.endPacket(); }
  }
  // home IP changed (dynamic DNS)? the library only looks it up once, so restart
  if (elapsed(wgLastDns, 30UL * 60000UL)) {
    wgLastDns = millis();
    IPAddress nowIp;
    if (WiFi.hostByName(cfg.wgHost.c_str(), nowIp) == 1 && !(nowIp == wgEndpointIp) && !alarmActive && !fwOnTrial && !restartAt) {
      Serial.println("VPN router address changed - restarting");
      delay(200);
      restartNow();
    }
  }
#endif
}

// True once the router has answered (the library marks the tunnel's link up
// after a good handshake, and down again when the session lapses).
bool wgConnected() {
  if (!wgUp) return false;
  for (struct netif* n = netif_list; n; n = n->next)
    if (n->name[0] == 'w' && n->name[1] == 'g') return netif_is_link_up(n);
  return false;
}

String wgStatusText() {
  if (!cfg.wgOn) return "off";
  if (!wgUp) return wgStatus;
  return wgConnected() ? "connected - " + cfg.wgAddr : String("waiting for router");
}

// Reads a standard WireGuard client config, e.g. from MikroTik's
// "/interface wireguard peers show-client-config".
void parseWgConfig(const String& txt) {
  String section;
  int start = 0;
  while (start < (int)txt.length()) {
    int end = txt.indexOf('\n', start);
    if (end < 0) end = txt.length();
    String line = txt.substring(start, end); line.trim();
    start = end + 1;
    if (line.startsWith("[")) { section = line; section.toLowerCase(); continue; }
    int eq = line.indexOf('=');               // first '=' separates key/value (keys end in '=')
    if (eq < 0) continue;
    String k = line.substring(0, eq); k.trim(); k.toLowerCase();
    String v = line.substring(eq + 1); v.trim();
    if (section == "[interface]") {
      if (k == "privatekey") cfg.wgPriv = v;
      else if (k == "address") {
        int c = v.indexOf(','); if (c > 0) v = v.substring(0, c);
        int sl = v.indexOf('/'); if (sl > 0) v = v.substring(0, sl);
        cfg.wgAddr = v;
      }
    } else if (section == "[peer]") {
      if (k == "publickey") cfg.wgPeerPub = v;
      else if (k == "endpoint") {
        int c = v.lastIndexOf(':');
        if (c > 0) { cfg.wgHost = v.substring(0, c); cfg.wgPort = v.substring(c + 1).toInt(); }
        else cfg.wgHost = v;
      }
    }
  }
  // router tunnel IP: same /24 as ours, .1 (unless already set in that subnet)
  int d1 = cfg.wgAddr.lastIndexOf('.'), d2 = cfg.wgGw.lastIndexOf('.');
  if (d1 > 0 && (d2 < 0 || cfg.wgGw.substring(0, d2) != cfg.wgAddr.substring(0, d1)))
    cfg.wgGw = cfg.wgAddr.substring(0, d1) + ".1";
}

// ---------------------------------------------------------------------------
//  Trying out new firmware and new connection settings
//  Both can cut a monitor off when nobody is near it, so both are undone if
//  they don't work. What's needed for that is kept in "nsback" in flash.
// ---------------------------------------------------------------------------
bool     fwOnTrial = false;          // new firmware, not yet known to work
bool     fwNeedsMqtt = false, fwNeedsReadings = false;   // worked before the update, so must work now
bool     trialOn = false;            // new connection settings, not yet known to work
bool     trialWifi = false;          // ... and they're for a different Wi-Fi network
Settings nextCfg;                    // connection settings to change to at the restart
String   nextSsid, nextWifiPass;     // blank = same Wi-Fi
bool     haveNext = false;

// Tells the esp32 core not to accept new firmware just because it started.
// Until fwKeep() is called, any restart goes back to the version before.
extern "C" bool verifyRollbackLater() { return true; }

void fwKeep() {
  if (!fwOnTrial) return;
  fwOnTrial = false;
  esp_ota_mark_app_valid_cancel_rollback();
  Preferences p;
  p.begin("nsback", false);
  p.remove("fwtry");
  p.end();
  Serial.println("Firmware " FW_VERSION " works - keeping it");
}

// Called once new firmware is in place, before restarting into it
void fwInstalled(const String& version) {
  Preferences p;
  p.begin("nsback", false);
  p.putString("fwtry", version.length() ? version : String("the new version"));
  p.putBool("fwmqtt", mqttConnected());
  p.putBool("fwns", lastHttpCode == 200);
  p.end();
}

void trialClear() {
  if (!trialOn) return;
  trialOn = false;
  Preferences p;
  p.begin("nsback", false);
  p.putBool("trial", false);
  p.end();
}

void saveNote(const String& note) {
  Preferences p;
  p.begin("nsback", false);
  p.putString("note", note);
  p.end();
}

void saveWifi(const String& ssid, const String& pass) {     // for the next start; doesn't connect
  WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : nullptr, 0, nullptr, false);
  delay(100);
}

String savedSsid() {                          // the network it's set to, even if not connected just now
  wifi_config_t c;
  if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return WiFi.SSID();
  char s[33];
  memcpy(s, c.sta.ssid, 32); s[32] = 0;
  return s;
}

// The way to restart on purpose. A plain ESP.restart() would undo new firmware.
void restartNow() {
  fwKeep();
  if (haveNext) {
    if (!trialOn) {                           // keep the settings that are known to work
      Preferences p;
      p.begin("nsback", false);
      putConnection(p, cfg);
      p.putString("ssid", savedSsid());
      p.putString("psk", WiFi.psk());
      p.putBool("wifi", nextSsid.length() > 0);
      p.putBool("trial", true);               // last, so a power cut can't leave half a copy in use
      p.end();
    }
    copyConnection(cfg, nextCfg);
    saveSettings();
    if (nextSsid.length()) saveWifi(nextSsid, nextWifiPass);
  }
  ESP.restart();
}

void trialUndo() {
  Preferences p;
  p.begin("nsback", true);
  getConnection(p, cfg);
  String ssid = p.getString("ssid", ""), psk = p.getString("psk", "");
  p.end();
  saveSettings();
  if (trialWifi && ssid.length()) saveWifi(ssid, psk);
  trialClear();
  saveNote(trialWifi && WiFi.status() != WL_CONNECTED ? "settings undone: couldn't join the new Wi-Fi"
                                                      : "settings undone: couldn't reach the broker with them");
  Serial.println("New connection settings didn't work - going back to the old ones");
  restartNow();
}

// Early in setup()
void trialBegin() {
  esp_ota_img_states_t st;
  const esp_partition_t* here = esp_ota_get_running_partition();
  fwOnTrial = here && esp_ota_get_state_partition(here, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;

  Preferences p;
  p.begin("nsback", false);
  fwNeedsMqtt = p.getBool("fwmqtt", false);
  fwNeedsReadings = p.getBool("fwns", false);
  if (p.isKey("note")) { mqttLastCommand = p.getString("note"); p.remove("note"); }
  if (p.isKey("fwtry") && !fwOnTrial) {       // tried, never accepted: this is the old version again
    if (p.getString("fwtry") != FW_VERSION) mqttLastCommand = "update to " + p.getString("fwtry") + " undone: it didn't work properly";
    p.remove("fwtry");
  }
  trialOn = p.getBool("trial", false);
  trialWifi = trialOn && p.getBool("wifi", false);
  p.end();
}

void trialLoop() {
  if (restartAt) return;
  static uint32_t upSince = 0;                // connected without a break since
  bool up = mqttRemoteOn;
  if (!up) upSince = 0;
  else if (!upSince) upSince = max((uint32_t)1, (uint32_t)millis());
  if (trialOn) {
    if (upSince && elapsed(upSince, 10000)) {
      trialClear();
      mqttLastCommand = "settings changed";
      mqttCommandDone = true;
    } else if (!upSince && millis() > SETTINGS_TRIAL_MS) trialUndo();
  }
  if (fwOnTrial && millis() > 60000) {
    bool good = WiFi.status() == WL_CONNECTED && (!fwNeedsMqtt || mqttConnected()) &&
                (!fwNeedsReadings || (everPolled && lastHttpCode == 200));
    if (good) fwKeep();
    else if (millis() > FIRMWARE_TRIAL_MS) {
      Serial.println("New firmware didn't work - going back to the old version");
      esp_ota_mark_app_invalid_rollback_and_reboot();
      fwKeep();                               // only gets here if there's nothing to go back to
    }
  }
}

// ---------------------------------------------------------------------------
//  MQTT status messages
//  <topic>/status  "online", or "offline" (sent by the broker if we vanish)
//  <topic>/state   everything else, as JSON
//  <topic>/command listened to only if allowed in settings; "reboot" restarts
//  <topic>/remote  settings and firmware, only with this monitor's own key
//  loop() only builds the message; mqttTask does all the network work.
// ---------------------------------------------------------------------------
// Blank = a name of its own for each monitor, so several can share a broker.
String mqttBase() {
  if (cfg.mqTopic.length()) return cfg.mqTopic;
  uint64_t mac = ESP.getEfuseMac();         // first byte of the address is the lowest
  char b[40];
  snprintf(b, sizeof(b), "nightscout-monitor/%02x%02x%02x",
           (unsigned)(mac >> 24) & 0xFF, (unsigned)(mac >> 32) & 0xFF, (unsigned)(mac >> 40) & 0xFF);
  return b;
}

String mqttStatusText() {
  switch (mqttState) {
    case MQ_OFF:        return "off";
    case MQ_NOT_SET_UP: return "no broker address set";
    case MQ_NO_WIFI:    return "waiting for Wi-Fi";
    case MQ_VPN_OFF:    return "waiting - WireGuard is turned off";
    case MQ_NO_VPN:     return "waiting for the VPN to connect";
    case MQ_CONNECTING: return "connecting";
    case MQ_CONNECTED:  return mqttViaVpn ? "connected through the VPN" : mqttWss ? "connected securely (WSS)" : "connected";
    case MQ_NO_HOST:    return "can't find " + mqttWhere;
    case MQ_NO_ANSWER:  return "no answer from " + mqttWhere;
    case MQ_BAD_CERT:   return "couldn't trust the certificate from " + mqttWhere;
    case MQ_NO_WEBSOCKET: return "the web server didn't pass it on to the broker (code " + String(mqttHttpCode) + ")";
    case MQ_LOW_MEMORY: return "paused - not enough free memory, and readings come first";
    case MQ_BAD_LOGIN:  return "broker refused the user name or password";
    case MQ_REFUSED:    return "broker refused the connection";
    case MQ_NO_MEMORY:  return "not enough memory to start";
    case MQ_LOST:       return "connection lost - trying again";
  }
  return "";
}

bool mqttConnected() { return mqttState == MQ_CONNECTED; }

// The tunnel's network interface name, e.g. "wg0"
String wgIfName() {
  for (struct netif* n = netif_list; n; n = n->next)
    if (n->name[0] == 'w' && n->name[1] == 'g') return "wg" + String(n->num);
  return "";
}

// Reason not to connect right now, or MQ_CONNECTING when it's fine to
MqttState mqttGate() {
  if (WiFi.status() != WL_CONNECTED) return MQ_NO_WIFI;
  if (mqttViaVpn && !cfg.wgOn) return MQ_VPN_OFF;
  if (mqttViaVpn && !wgConnected()) return MQ_NO_VPN;
  return MQ_CONNECTING;
}

// Encrypted connection for WSS. The certificate and host name are checked
// against the list of trusted authorities built into the esp32 core.
class MqttTlsStream : public MqttStream {
  esp_tls_t* tls = nullptr;
  int fd = -1;
public:
  ~MqttTlsStream() { close(); }
  void close() override { if (tls) { esp_tls_conn_destroy(tls); tls = nullptr; } fd = -1; }
  bool wait(bool forWrite, uint32_t ms) override {
    if (!tls) return false;
    if (!forWrite && esp_tls_get_bytes_avail(tls) > 0) return true;   // already decrypted
    return mqttWaitFd(fd, forWrite, ms);
  }
  int result(int n) {
    if (n > 0) return n;
    return n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE ? 0 : -1;
  }
  int read(void* buf, size_t len) override { return result(esp_tls_conn_read(tls, buf, len)); }
  int write(const void* buf, size_t len) override { return result(esp_tls_conn_write(tls, buf, len)); }

  MqttState open(const MqttOptions& o) override {
    close();
    esp_tls_cfg_t c = {};
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.non_block = true;
    c.timeout_ms = o.timeoutMs;
    tls = esp_tls_init();
    if (!tls) return MQ_LOW_MEMORY;
    uint32_t start = millis();
    int r;
    while ((r = esp_tls_conn_new_async(o.host.c_str(), o.host.size(), o.port, &c, tls)) == 0) {
      if (elapsed(start, o.timeoutMs * 2)) { close(); return MQ_NO_ANSWER; }
      delay(10);
    }
    if (r > 0 && esp_tls_get_conn_sockfd(tls, &fd) == ESP_OK) return MQ_CONNECTED;

    esp_tls_error_handle_t h = nullptr;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    esp_tls_get_error_handle(tls, &h);
#else
    h = tls->error_handle;
#endif
    int code = 0, flags = 0;
    esp_err_t err = h ? esp_tls_get_and_clear_last_error(h, &code, &flags) : ESP_FAIL;
    Serial.printf("MQTT: secure connection failed, error %x, code %x, flags %x\n", err, code, flags);
    close();
    code = abs(code);
    if (err == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) return MQ_NO_HOST;
    if (code == 0x7F00 || code == 0x2880) return MQ_LOW_MEMORY;                 // out of memory
    if (flags || (code >= 0x2080 && code <= 0x3000)) return MQ_BAD_CERT;        // certificate errors
    return MQ_NO_ANSWER;
  }
};

// ---- Remote control, in the MQTT task (format and encryption: mqtt_remote.h) ----
struct RemoteAsk { char* json; uint32_t at; };
QueueHandle_t     remoteAsks = nullptr;       // one request for loop()
QueueHandle_t     remoteAnswers = nullptr;    // and its answer (char*, freed by the task)
bool              remoteWaiting = false;      // asked, not answered yet (task only)
char              remoteKey[40] = "";         // copy of cfg.mqKey for the task
volatile uint32_t remoteKeyVersion = 0;
portMUX_TYPE      remoteMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool     remoteUpdating = false;     // firmware is arriving over MQTT
volatile bool     remoteInstalled = false;    // it's in place: restart when no alarm is sounding
volatile bool     webUpdating = false;        // firmware is arriving through the settings page

void remoteKeyChanged() {
  portENTER_CRITICAL(&remoteMux);
  strlcpy(remoteKey, cfg.mqKey.c_str(), sizeof(remoteKey));
  portEXIT_CRITICAL(&remoteMux);
  remoteKeyVersion = remoteKeyVersion + 1;
}

const char* boardName() { return BOARD_WAVESHARE_S3 ? "ESP32-S3-Touch-LCD-2.8" : "ESP32-32E"; }

class MonitorRemoteHost : public RemoteHost {
  bool first = true;
  String version;
public:
  void random(void* out, size_t len) override { esp_fill_random(out, len); }

  bool ask(const std::string& json) override {
    if (remoteWaiting) return false;
    RemoteAsk a = { strdup(json.c_str()), millis() };
    if (!a.json) return false;
    if (xQueueSend(remoteAsks, &a, 0) != pdTRUE) { free(a.json); return false; }
    remoteWaiting = true;
    return true;
  }

  const char* updateBegin(uint32_t size, const char* v, const char* board) override {
    if (strcmp(board, boardName())) return "that firmware is for a different board";
    if (fwOnTrial) return "the last update is still being checked, try again in a few minutes";
    if (remoteInstalled || restartAt) return "about to restart, try again in a minute";
    if (webUpdating || Update.isRunning()) return "an update from the settings page is running";
    if (!Update.begin(size)) return updateProblem();
    version = v; version = version.substring(0, 20);
    first = true;
    remoteUpdating = true;
    return NULL;
  }
  const char* updateWrite(const uint8_t* d, size_t len) override {
    // byte 0 marks an ESP32 app; 12-13 name the chip it was built for
    if (first && (len < 14 || d[0] != 0xE9)) return "that isn't a firmware file";
    if (first && (d[12] | (d[13] << 8)) != CONFIG_IDF_FIRMWARE_CHIP_ID) return "that firmware is for a different board";
    first = false;
    return Update.write((uint8_t*)d, len) == len ? NULL : updateProblem();
  }
  const char* updateInstall() override {
    if (!Update.end()) return updateProblem();
    fwInstalled(version);
    remoteUpdating = false;
    remoteInstalled = true;
    return NULL;
  }
  void updateAbort() override {
    if (Update.isRunning()) Update.abort();
    remoteUpdating = false;
  }
private:
  char problem[80];
  const char* updateProblem() {
    snprintf(problem, sizeof(problem), "couldn't save the firmware: %s", Update.errorString());
    return problem;
  }
};
MonitorRemoteHost remoteHost;
RemoteControl     remote(remoteHost);
std::string       remoteTopic, remoteDataTopic;

// Runs in the MQTT task; loop() decides whether to obey. A retained command
// would come back after every restart, so those are never obeyed.
void mqttCommand(const std::string& topic, const std::string& msg, bool retained) {
  if (retained) return;
  if (topic == remoteDataTopic) remote.data(msg, millis());
  else if (topic == remoteTopic) remote.request(msg, millis());
  else if (msg == "reboot") mqttRebootAsked = true;
}

// opt never changes once this is running (saving MQTT or VPN settings restarts the monitor)
void mqttTask(void* arg) {
  MqttOptions opt = *(MqttOptions*)arg;
  delete (MqttOptions*)arg;
  const std::string base = mqttBase().c_str();
  const std::string stateTopic = base + "/state", commandTopic = base + "/command", replyTopic = base + "/remote/reply";
  const bool commands = cfg.mqCmd;
  remoteTopic = base + "/remote";
  remoteDataTopic = base + "/remote/data";
  uint32_t keyVersion = remoteKeyVersion - 1;
  MqttPlainStream plain;
  MqttTlsStream secure;
  MqttLink link(opt.wss ? (MqttStream&)secure : (MqttStream&)plain);
  link.onMessage = mqttCommand;
  int lowChecks = 0;
  uint32_t lastTry = 0, retryMs = 0;
  for (;;) {
    char* msg = nullptr;
    bool lively = link.up() && remote.busy();       // then wait for the broker instead, below
    xQueueReceive(mqttQueue, &msg, lively ? 1 : pdMS_TO_TICKS(200));

    if (keyVersion != remoteKeyVersion) {           // connect again, to listen or stop listening
      char key[sizeof(remoteKey)];
      portENTER_CRITICAL(&remoteMux);
      keyVersion = remoteKeyVersion;
      memcpy(key, remoteKey, sizeof(key));
      portEXIT_CRITICAL(&remoteMux);
      remote.setup(base, key);
      if (link.up()) { link.close(); lastTry = millis(); retryMs = 0; }
    }

    MqttState gate = mqttGate();
    if (gate != MQ_CONNECTING) {
      link.close();
      mqttState = gate;
      retryMs = 0;
    } else if (link.up()) {
      if (!link.loop(millis(), lively ? 100 : 0)) mqttState = MQ_LOST;
      // Readings come first: give the memory back if there's too little left
      // for Nightscout. Dips while it's being checked are normal, so skip those.
      bool low = opt.wss && !job.running && (ESP.getFreeHeap() < WSS_KEEP_HEAP || ESP.getMaxAllocHeap() < 20000);
      lowChecks = low ? lowChecks + 1 : 0;
      if (lowChecks >= 10) {
        link.close();
        mqttState = MQ_LOW_MEMORY;
        lastTry = millis(); retryMs = WSS_BACKOFF_MS;
        lowChecks = 0;
      }
    } else if (elapsed(lastTry, retryMs) && opt.wss && (ESP.getFreeHeap() < WSS_START_HEAP || ESP.getMaxAllocHeap() < 40000)) {
      if (!job.running) { mqttState = MQ_LOW_MEMORY; lastTry = millis(); retryMs = 60000; }
    } else if (elapsed(lastTry, retryMs)) {
      if (mqttViaVpn) opt.iface = wgIfName().c_str();
      if (retryMs == 0) mqttState = MQ_CONNECTING;    // later tries keep showing the last problem
      MqttState r = link.connect(opt, []() -> uint32_t { return millis(); });
      mqttHttpCode = link.httpCode;
      if (r == MQ_CONNECTED && !link.publish(opt.willTopic, "online", true)) r = MQ_LOST;
      if (r == MQ_CONNECTED && commands && !link.subscribe(commandTopic, 1)) r = MQ_LOST;
      if (r == MQ_CONNECTED && remote.on() && !(link.subscribe(remoteTopic, 2) && link.subscribe(remoteDataTopic, 3))) r = MQ_LOST;
      lastTry = millis();
      retryMs = r == MQ_CONNECTED ? 5000 : min((uint32_t)60000, retryMs + 10000);
      mqttState = r;
      if (r == MQ_CONNECTED) mqttConnects = mqttConnects + 1;
      Serial.printf("MQTT: %s\n", r == MQ_CONNECTED ? "connected" : "not connected");
    }

    char* answer = nullptr;
    if (xQueueReceive(remoteAnswers, &answer, 0) == pdTRUE) {
      remoteWaiting = false;
      if (answer) { remote.answer(answer); free(answer); }
    }
    remote.loop(millis());
    std::string reply;
    while (link.up() && remote.nextReply(reply))
      if (!link.publish(replyTopic, reply, false)) mqttState = MQ_LOST;

    mqttListening = link.subscribed(1);
    mqttRemoteOn = link.subscribed(2) && link.subscribed(3);

    if (msg) {
      if (link.up() && !link.publish(stateTopic, msg, true)) mqttState = MQ_LOST;
      free(msg);
    }
  }
}

void mqttStart() {
  if (!cfg.mqOn) return;
  if (cfg.mqHost.isEmpty()) { mqttState = MQ_NOT_SET_UP; return; }
  mqttViaVpn = cfg.mqVpn;
  MqttOptions* o = new MqttOptions();
  if (mqttParseAddress(cfg.mqHost.c_str(), cfg.mqPort, *o)) { delete o; mqttState = MQ_NOT_SET_UP; return; }
  if (o->wss && mqttViaVpn) { delete o; mqttState = MQ_NOT_SET_UP; return; }   // can't be saved this way
  mqttWss = o->wss;
  mqttWhere = String(o->host.c_str()) + ":" + String(o->port);
  o->random = esp_random;
  String base = mqttBase();
  uint64_t mac = ESP.getEfuseMac();
  char id[32];
  snprintf(id, sizeof(id), "nsmon-%04x%08x", (unsigned)(mac >> 32) & 0xFFFF, (unsigned)mac);
  o->user = cfg.mqUser.c_str(); o->pass = cfg.mqPass.c_str();
  o->clientId = id;
  o->willTopic = std::string(base.c_str()) + "/status";
  o->willMessage = "offline";
  mqttState = MQ_CONNECTING;
  remoteKeyChanged();
  mqttQueue = xQueueCreate(1, sizeof(char*));
  remoteAsks = xQueueCreate(1, sizeof(RemoteAsk));
  remoteAnswers = xQueueCreate(1, sizeof(char*));
  if (!mqttQueue || !remoteAsks || !remoteAnswers || xTaskCreatePinnedToCore(mqttTask, "mqtt", o->wss ? 10240 : 8192, o, 1, nullptr, 0) != pdPASS) {
    Serial.println("MQTT: not enough memory to start");
    delete o;
    mqttState = MQ_NO_MEMORY;
    if (mqttQueue) { vQueueDelete(mqttQueue); mqttQueue = nullptr; }
  }
}

const char* resetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_SW:       return "restart";          // settings saved or firmware updated
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "low voltage";
    default:               return "other";
  }
}

// Temperature inside the main chip in °C, NAN if it can't be read. This is not
// room temperature: the chip runs warmer.
float chipTemperature() {
  float t = temperatureRead();
#if !BOARD_WAVESHARE_S3
  // An ESP32 whose sensor doesn't work always says 53.33 (raw value 128), so
  // don't believe that until it has given some other reading.
  static bool works = false;
  if (fabsf(t - 53.33f) > 0.1f) works = true;
  if (!works) return NAN;
#endif
  return t > -40 && t < 125 ? t : NAN;
}

String mqttStateJson() {
  static const char* TRENDS[] = { "", "DoubleUp", "SingleUp", "FortyFiveUp", "Flat", "FortyFiveDown", "SingleDown", "DoubleDown" };
  static const char* VIEWS[NUM_SCREENS] = { "now", "24h", "info" };
  JsonDocument j;
  j["version"] = FW_VERSION;
  j["board"] = boardName();
  j["uptime_s"] = (uint32_t)(esp_timer_get_time() / 1000000);
  if (timeValid()) j["started_at"] = nowEpoch() - (uint32_t)(esp_timer_get_time() / 1000000);
  j["last_restart"] = resetReasonText();
  JsonArray commands = j["commands"].to<JsonArray>();   // what can be done over MQTT just now
  if (mqttListening) commands.add("reboot");
  if (mqttRemoteOn) { commands.add("settings"); commands.add("update"); }
  if (mqttLastCommand.length()) j["last_command"] = mqttLastCommand;
  j["muted"] = !cfg.sound;
  if (soundFault) j["sound_fault"] = true;

  j["alarm"] = alarmLevel == AL_NONE ? "none" : ALARM_NAMES[alarmLevel];
  bool snoozed = alarmLevel != AL_NONE && !alarmActive;
  j["alarm_snoozed"] = snoozed;
  j["snooze_left_s"] = snoozed && before(snoozeUntil[alarmLevel]) ? (snoozeUntil[alarmLevel] - millis()) / 1000 : 0;
  j["alarm_count"] = alarmCount;
  if (lastAlarm != AL_NONE) {
    j["last_alarm"] = ALARM_NAMES[lastAlarm];
    if (lastAlarmTime) j["last_alarm_time"] = lastAlarmTime;
  }

  int age = ageMinutes();
  if (age >= 0) j["reading_age_min"] = age; else j["reading_age_min"] = nullptr;
  j["reading_stale"] = age >= STALE_MINUTES;
  const Reading* r = latest();
  if (cfg.mqBg) {
    j["unit"] = unitName();
    if (r) {
      int d;
      j["glucose"] = serialized(fmtBg(r->sgv));
      j["glucose_mgdl"] = r->sgv;
      j["trend"] = TRENDS[r->dir];
      if (deltaValue(d)) j["delta"] = serialized(cfg.mmol ? String(d / MMOL, 1) : String(d));
      else j["delta"] = nullptr;
      j["reading_time"] = r->t;
    } else {
      j["glucose"] = nullptr;
    }
    if (!isnan(iob)) j["iob"] = serialized(String(iob, 2));
    if (!isnan(cob)) j["cob"] = (int)lroundf(cob);
    DayStats d = dayStats();                  // the same numbers as the 24-hour screen
    j["readings_24h"] = d.n;
    if (d.n) {
      j["average_24h"] = serialized(fmtBg(d.sum / d.n));
      j["in_range_pct"] = d.inRange * 100 / d.n;
      j["low_pct"] = d.low * 100 / d.n;
      j["high_pct"] = d.high * 100 / d.n;
    }
  }

  j["nightscout_ok"] = everPolled && lastHttpCode == 200;
  j["nightscout_code"] = lastHttpCode;
  if (everPolled && lastHttpCode != 200) j["nightscout_error"] = lastError;
  if (lastOkMs) j["last_fetch_s"] = (millis() - lastOkMs) / 1000; else j["last_fetch_s"] = nullptr;
  j["nightscout_failures"] = nsFailCount;
  j["wifi_ssid"] = WiFi.SSID();
  j["wifi_rssi"] = WiFi.RSSI();
  j["wifi_channel"] = WiFi.channel();
  j["wifi_drops"] = wifiDropCount;
  j["mqtt_reconnects"] = mqttConnects ? mqttConnects - 1 : 0;
  j["ip"] = WiFi.localIP().toString();
  j["vpn"] = !cfg.wgOn ? "off" : wgConnected() ? "connected" : "not connected";
  j["brightness"] = currentBrightness;
  j["night_dimmed"] = isDimmed;
  j["view"] = VIEWS[screen];
  float temp = chipTemperature();
  if (isnan(temp)) j["chip_temp_c"] = nullptr;
  else j["chip_temp_c"] = serialized(String(temp, 1));
  j["free_heap"] = ESP.getFreeHeap();
  j["min_free_heap"] = ESP.getMinFreeHeap();
  j["largest_free_block"] = ESP.getMaxAllocHeap();
#if BOARD_WAVESHARE_S3
  j["battery_v"] = serialized(String(analogReadMilliVolts(BATTERY_PIN) * BATTERY_SCALE / 1000.0f, 2));
#endif
  String out; serializeJson(j, out);
  return out;
}

// Sends the state every MQTT_INTERVAL_MS, and straight away when the sound,
// an alarm or the reading changes, or after a new connection.
void mqttLoop() {
  if (mqttRebootAsked) {
    mqttRebootAsked = false;
    if (restartAt) { /* already on its way */ }
    // Obeyed during alarms too, by request. Snoozes aren't kept, so an
    // alarm that still applies sounds again after the restart.
    else if (esp_timer_get_time() < 60 * 1000000LL) mqttLastCommand = "reboot refused: just started";
    else {
      mqttLastCommand = "reboot accepted";
      stopSound();                              // don't leave a note stuck on
      drawMessage("Restarting...", "Asked to over MQTT");
      restartAt = millis() + 2000;
    }
    mqttCommandDone = true;
    Serial.println("MQTT: " + mqttLastCommand);
  }
  static uint32_t lastSend = 0, seenConnects = 0, seenReading = 0;
  static bool seenSound = false, seenActive = false;
  static AlarmLvl seenLevel = AL_NONE;
  static bool seenListening = false, seenRemote = false;
  if (!mqttQueue || mqttState != MQ_CONNECTED) return;
  uint32_t newest = histCount ? hist[histCount - 1].t : 0;
  bool listening = mqttListening, remoteOn = mqttRemoteOn;
  bool changed = mqttCommandDone || listening != seenListening || remoteOn != seenRemote || mqttConnects != seenConnects || cfg.sound != seenSound || alarmLevel != seenLevel ||
                 alarmActive != seenActive || newest != seenReading;
  if (!changed && !elapsed(lastSend, MQTT_INTERVAL_MS)) return;
  if (uxQueueSpacesAvailable(mqttQueue) == 0) return;     // still sending the last one
  uint32_t conn = mqttConnects;
  char* msg = strdup(mqttStateJson().c_str());
  if (!msg) return;
  if (xQueueSend(mqttQueue, &msg, 0) != pdTRUE) { free(msg); return; }
  lastSend = millis();
  mqttCommandDone = false; seenListening = listening; seenRemote = remoteOn;
  seenConnects = conn; seenSound = cfg.sound; seenLevel = alarmLevel; seenActive = alarmActive; seenReading = newest;
}

// ---------------------------------------------------------------------------
//  Web settings page (runs on your home network: http://nightscout.local
//  or the IP address shown on the Info screen)
// ---------------------------------------------------------------------------
String htmlEsc(const String& s) {
  String o; o.reserve(s.length() + 8);
  for (char c : s) {
    if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;"; else o += c;
  }
  return o;
}

// Refuse form posts that come from another web page (cross-site request
// forgery): browsers send Origin (or Referer) with a form post, and it must
// name this device. Requests with neither (old browsers, curl) are allowed.
bool sameOrigin() {
  if (server.method() == HTTP_GET) return true;
  String o = server.header("Origin");
  if (o.isEmpty()) o = server.header("Referer");
  if (o.isEmpty()) return true;
  int p = o.indexOf("://");
  if (p < 0) return false;                    // "null" or junk: refuse
  o = o.substring(p + 3);
  int slash = o.indexOf('/');
  if (slash >= 0) o = o.substring(0, slash);
  return o.equalsIgnoreCase(server.hostHeader());
}

bool authed() {
  if (!sameOrigin()) { server.send(403, "text/plain", "Refused: request came from another web page."); return false; }
  if (cfg.webPass.isEmpty()) return true;
  if (server.authenticate("admin", cfg.webPass.c_str())) return true;
  server.requestAuthentication(BASIC_AUTH, "Nightscout Monitor");
  return false;
}

const char PAGE_HEAD[] PROGMEM = R"HTML(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Nightscout Monitor</title><style>
:root{color-scheme:dark}body{font-family:system-ui,sans-serif;background:#111;color:#eee;margin:0;padding:16px;max-width:520px;margin:auto}
h1{font-size:20px;margin:4px 0 12px}h2{font-size:15px;color:#7ad;margin:22px 0 8px;border-bottom:1px solid #333;padding-bottom:4px}
.bg{background:#1c1c1c;border-radius:10px;padding:14px;display:flex;align-items:baseline;gap:12px}
.bg b{font-size:44px}.bg span{color:#aaa}
label{display:block;margin:10px 0 4px;color:#bbb;font-size:14px}
textarea{width:100%;box-sizing:border-box;height:110px;font-family:monospace;font-size:12px;background:#222;color:#eee;border:1px solid #444;border-radius:6px}
input,select{width:100%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #444;background:#222;color:#eee;font-size:16px}
input[type=checkbox]{width:auto;margin-right:8px}.row{display:flex;gap:10px}.row>div{flex:1}
.chk{display:flex;align-items:center;margin-top:12px;color:#ddd}
button{margin-top:18px;width:100%;padding:12px;border:0;border-radius:8px;background:#2a7;color:#fff;font-size:16px}
button.sec{background:#444}button.dan{background:#a33}.note{color:#888;font-size:13px;margin-top:4px}
.ok{background:#1d3b2a;padding:10px;border-radius:6px;margin-bottom:10px}
</style></head><body><h1>Nightscout Monitor</h1>)HTML";

void sendPage(const String& msg = "", const String& key = "") {
  String h; h.reserve(11000);
  h += FPSTR(PAGE_HEAD);
  if (msg.length()) h += "<div class=ok>" + htmlEsc(msg) + "</div>";
  if (key.length()) h += "<div class=ok>Remote key: <b>" + key + "</b></div>";
  if (cfg.webPass.isEmpty())
    h += "<div class=note style='color:#fa3'><b>No password set.</b> Anyone on your Wi-Fi can change the alarms or "
         "replace the firmware. Set one under <i>Settings page password</i> below.</div>";

  const Reading* r = latest();
  h += "<div class=bg><b id=v style='color:";
  h += r ? (colourFor(r->sgv) == C_RED ? "#f55" : colourFor(r->sgv) == C_AMBER ? "#fa3" : "#4d4") : "#888";
  h += "'>" + (r ? fmtBg(r->sgv) : String("--")) + "</b><span id=s>";
  int age = ageMinutes();
  h += r ? String(unitName()) + (age >= 0 ? String(" &middot; ") + String(age) + " min ago" : String("")) : String("no data yet");
  h += "</span></div>";

  h += "<form method=post action=/sound style='margin-top:10px'><button class=";
  h += cfg.sound ? "sec>&#128263; Turn alarm sound OFF" : "dan>&#128264; Alarm sound is OFF &ndash; turn ON";
  h += "</button></form>";
  h += "<form method=post action=/save>";
  h += "<h2>Nightscout</h2>";
  h += "<label>Site address</label><input name=url placeholder='https://mysite.herokuapp.com' value=\"" + htmlEsc(cfg.url) + "\">";
  h += "<label>Access token or API secret</label><input name=secret type=password autocomplete=off placeholder='";
  h += cfg.secret.length() ? "saved - leave blank to keep" : "none";
  h += "'><div class=note>Best: a token with the <i>readable</i> role (Admin Tools &rarr; Subjects).</div>";
  if (cfg.secret.length()) h += "<div class=chk><input type=checkbox name=clearsecret>Remove saved token</div>";
  h += "<label>Units</label><select name=units><option value=mmol";
  h += cfg.mmol ? " selected" : "";
  h += ">mmol/L</option><option value=mgdl";
  h += cfg.mmol ? "" : " selected";
  h += ">mg/dL</option></select>";

  h += "<h2>Alarms</h2><div class=row>";
  h += "<div><label>Urgent low</label><input name=ulow inputmode=decimal value=" + bgForForm(cfg.urgentLow) + "></div>";
  h += "<div><label>Low</label><input name=low inputmode=decimal value=" + bgForForm(cfg.low) + "></div></div><div class=row>";
  h += "<div><label>High</label><input name=high inputmode=decimal value=" + bgForForm(cfg.high) + "></div>";
  h += "<div><label>Urgent high</label><input name=uhigh inputmode=decimal value=" + bgForForm(cfg.urgentHigh) + "></div></div>";
  h += "<div class=note>Enter in mmol/L (e.g. 3.9) or mg/dL (e.g. 70).</div>";
  h += "<div class=chk><input type=checkbox name=sound";
  h += cfg.sound ? " checked" : "";
  h += ">Alarm sound on</div>";

  h += "<h2>Screen</h2><div class=row>";
  h += "<div><label>Night dimming from (hour)</label><input name=nstart type=number min=0 max=23 value=" + String(cfg.nightStart) + "></div>";
  h += "<div><label>Until (hour)</label><input name=nend type=number min=0 max=23 value=" + String(cfg.nightEnd) + "></div></div>";
  h += "<div class=note>Set both the same to turn night dimming off.</div><div class=row>";
  h += "<div><label>Day brightness</label><input name=bday type=range min=10 max=255 value=" + String(cfg.briDay) + "></div>";
  h += "<div><label>Night brightness</label><input name=bnight type=range min=1 max=255 value=" + String(cfg.briNight) + "></div></div>";
  h += "<div class=chk><input type=checkbox name=flip";
  h += cfg.flip ? " checked" : "";
  h += ">Turn screen upside down</div>";
  h += "<div class=chk><input type=checkbox name=invert";
  h += cfg.invert ? " checked" : "";
  h += ">Invert colours (tick or untick if the background shows white)</div>";
  h += "<button>Save</button></form>";

  // ---- Remote access ----
  h += "<form method=post action=/vpn><h2>Remote access (WireGuard)</h2>";
  h += "<div class=note>Status: " + htmlEsc(wgStatusText()) + "</div>";
  h += "<div class=chk><input type=checkbox name=wgon";
  h += cfg.wgOn ? " checked" : "";
  h += ">Use WireGuard VPN</div>";
  h += "<label>Paste a WireGuard config (fills in the boxes below)</label><textarea name=wgconf placeholder='[Interface]\nPrivateKey = ...\nAddress = 10.99.0.2/32\n\n[Peer]\nPublicKey = ...\nEndpoint = myrouter.sn.mynetname.net:13231'></textarea>";
  h += "<label>This monitor's private key</label><input name=wgpriv type=password autocomplete=off placeholder='";
  h += cfg.wgPriv.length() ? "saved - leave blank to keep" : "not set";
  h += "'><div class=row><div><label>Monitor tunnel IP</label><input name=wgaddr value=\"" + htmlEsc(cfg.wgAddr) + "\"></div>";
  h += "<div><label>Router tunnel IP</label><input name=wggw value=\"" + htmlEsc(cfg.wgGw) + "\"></div></div>";
  h += "<label>Router public key</label><input name=wgpub value=\"" + htmlEsc(cfg.wgPeerPub) + "\">";
  h += "<div class=row><div style='flex:3'><label>Router address (DDNS name or IP)</label><input name=wghost value=\"" + htmlEsc(cfg.wgHost) + "\"></div>";
  h += "<div><label>Port</label><input name=wgport type=number value=" + String(cfg.wgPort) + "></div></div>";
  if (cfg.wgOn && cfg.webPass.isEmpty()) h += "<div class=note style='color:#fa3'>Set a password below before using remote access.</div>";
  h += "<button>Save VPN settings (restarts)</button></form>";

  // ---- MQTT ----
  h += "<form method=post action=/mqtt><h2>MQTT status messages</h2>";
  h += "<div class=note>Status: " + htmlEsc(mqttStatusText()) + "</div>";
  h += "<div class=chk><input type=checkbox name=mqon";
  h += cfg.mqOn ? " checked" : "";
  h += ">Send status to an MQTT broker</div>";
  h += "<div class=row><div style='flex:3'><label>Broker address</label><input name=mqhost placeholder='192.168.88.10' value=\"" + htmlEsc(cfg.mqHost) + "\"></div>";
  h += "<div><label>Port</label><input name=mqport type=number min=1 max=65535 value=" + String(cfg.mqPort) + "></div></div>";
  h += "<div class=note>For a broker behind a Cloudflare Tunnel, enter an address like <i>wss://mqtt.example.com</i>. The port is then ignored.</div>";
  h += "<div class=row><div><label>User name</label><input name=mquser autocomplete=off value=\"" + htmlEsc(cfg.mqUser) + "\"></div>";
  h += "<div><label>Password</label><input name=mqpass type=password autocomplete=new-password placeholder='";
  h += cfg.mqPass.length() ? "saved - leave blank to keep" : "none";
  h += "'></div></div>";
  h += "<label>Topic (blank = automatic)</label><input name=mqtopic value=\"" + htmlEsc(cfg.mqTopic) + "\">";
  h += "<div class=note>Sends to <b>" + htmlEsc(mqttBase()) + "/state</b> and <b>/status</b>.</div>";
  h += "<div class=chk><input type=checkbox name=mqbg";
  h += cfg.mqBg ? " checked" : "";
  h += ">Include glucose readings</div>";
  h += "<div class=chk><input type=checkbox name=mqvpn";
  h += cfg.mqVpn ? " checked" : "";
  h += ">Send only through the WireGuard VPN</div>";
  h += "<div class=chk><input type=checkbox name=mqcmd";
  h += cfg.mqCmd ? " checked" : "";
  h += ">Allow restart over MQTT</div>";
  h += "<div class=note>Anyone who can log in to the broker could then restart this monitor. Needs a user name and password.</div>";
  h += "<div class=note>MQTT isn't encrypted by itself. Use a broker on your home network, a wss:// address, or the VPN. "
       "Alarm state is always included.</div>";
  h += "<button>Save MQTT settings (restarts)</button></form>";

  h += "<form method=post action=/remote><h2>Remote control over MQTT</h2>";
  h += "<div class=note>Lets the web page change every setting and update the firmware through the broker, without the VPN. "
       "Each monitor has its own key, and the broker login isn't enough without it.</div>";
  h += "<div class=note>Status: ";
  h += cfg.mqKey.isEmpty() ? "off" : mqttRemoteOn ? "on" : "on, but not connected or not allowed by the broker";
  h += "</div><button name=action value=new>";
  h += cfg.mqKey.length() ? "Make a new key (the old one stops working)" : "Turn on and show the key";
  h += "</button>";
  if (cfg.mqKey.length()) h += "<button class=sec name=action value=off>Turn off</button>";
  h += "</form>";

  // ---- Security ----
  h += "<form method=post action=/security><h2>Settings page password</h2>";
  h += "<div class=note>";
  h += cfg.webPass.length() ? "A password is set. User name: <b>admin</b>." : "No password - anyone who can reach this page can change it.";
  h += "</div><div class=row><div><label>New password</label><input name=p1 type=password autocomplete=new-password></div>";
  h += "<div><label>Repeat</label><input name=p2 type=password autocomplete=new-password></div></div>";
  if (cfg.webPass.length()) h += "<div class=chk><input type=checkbox name=nopass>Remove the password</div>";
  h += "<button class=sec>Save password</button></form>";

  // ---- Firmware ----
  h += "<form method=post action=/update enctype=multipart/form-data><h2>Firmware update</h2>";
  h += "<div class=note>Running version <b>" FW_VERSION "</b>.<br>In Arduino IDE: Sketch &rarr; Export Compiled Binary, then upload the <i>NightscoutMonitor.ino.bin</i> file from the sketch's build folder.</div>";
  h += "<input type=file name=fw accept=.bin style='margin-top:8px'><button class=sec>Upload firmware</button></form>";

  h += "<h2>Tools</h2>";
  h += "<form method=post action=/test><button class=sec>Test alarm sound</button></form>";
  h += "<form method=post action=/forgetwifi onsubmit=\"return confirm('Forget Wi-Fi and restart into setup mode?')\">"
       "<button class=dan>Forget Wi-Fi</button></form>";
  h += "<div class=note style='margin-top:16px'>Device " + WiFi.localIP().toString() + " &middot; " +
       WiFi.SSID() + " " + String(WiFi.RSSI()) + " dBm &middot; last fetch " +
       (lastHttpCode == 200 ? String("OK") : htmlEsc(lastError) + " (" + String(lastHttpCode) + ")") + "</div>";
  h += "<script>setInterval(()=>fetch('/api/status').then(r=>r.json()).then(j=>{"
       "document.getElementById('v').textContent=j.bg;document.getElementById('v').style.color=j.colour;"
       "document.getElementById('s').textContent=j.info}),30000)</script>";
  h += "</body></html>";
  server.send(200, "text/html", h);
}

// Puts changed everyday settings into use and saves them. Connection settings
// aren't dealt with here: they need a restart.
void applySettings(const Settings& n) {
  bool newUrl = n.url != cfg.url, newFlip = n.flip != cfg.flip, newInvert = n.invert != cfg.invert;
  cfg = n;
  if (newUrl) { histCount = 0; dataWaitStartMs = millis(); job.running = false; }
  if (newFlip) tft.setRotation(cfg.flip ? 3 : 1);
  if (newInvert) tft.invertDisplay(cfg.invert);
  if (!cfg.sound) stopSound();
  saveSettings();
  lastPollMs = 0;               // fetch straight away with the new settings
  needRedraw = true;
}

void handleSave() {
  if (!authed()) return;
  Settings n = cfg;
  if (server.hasArg("url")) n.url = normaliseUrl(server.arg("url"));
  String s = server.arg("secret"); s.trim();
  if (server.hasArg("clearsecret")) n.secret = "";
  else if (s.length()) n.secret = s;

  n.mmol = server.arg("units") != "mgdl";
  bgRejected = false;
  n.urgentLow  = parseBg(server.arg("ulow"), cfg.urgentLow);
  n.low        = parseBg(server.arg("low"), cfg.low);
  n.high       = parseBg(server.arg("high"), cfg.high);
  n.urgentHigh = parseBg(server.arg("uhigh"), cfg.urgentHigh);
  if (n.low <= n.urgentLow) n.low = n.urgentLow + 10;
  if (n.high <= n.low) n.high = n.low + 40;
  if (n.urgentHigh <= n.high) n.urgentHigh = n.high + 20;
  n.sound = server.hasArg("sound");

  if (server.hasArg("nstart")) n.nightStart = constrain(server.arg("nstart").toInt(), 0, 23);
  if (server.hasArg("nend"))   n.nightEnd   = constrain(server.arg("nend").toInt(), 0, 23);
  if (server.hasArg("bday"))   n.briDay     = constrain(server.arg("bday").toInt(), 10, 255);
  if (server.hasArg("bnight")) n.briNight   = constrain(server.arg("bnight").toInt(), 1, 255);
  n.flip = server.hasArg("flip");
  n.invert = server.hasArg("invert");

  applySettings(n);
  sendPage(bgRejected ? String("Saved, but an alarm level didn't make sense for ") + unitName() +
                        " and was left as it was. Check the alarm levels."
                      : String("Saved."));
}

void handleStatus() {
  if (!authed()) return;
  const Reading* r = latest();
  int age = ageMinutes();
  JsonDocument j;
  j["bg"] = r ? fmtBg(r->sgv) : String("--");
  j["mgdl"] = r ? r->sgv : 0;
  j["colour"] = r ? (colourFor(r->sgv) == C_RED ? "#f55" : colourFor(r->sgv) == C_AMBER ? "#fa3" : "#4d4") : "#888";
  j["info"] = r ? String(unitName()) + (age >= 0 ? String(" - ") + String(age) + " min ago" : String("")) : String("no data yet");
  j["age_min"] = age;
  j["alarm"] = alarmActive ? ALARM_NAMES[alarmLevel] : "";
  j["vpn"] = wgStatusText();
  j["mqtt"] = mqttStatusText();
  j["sound"] = cfg.sound;
  j["version"] = FW_VERSION;
  String out; serializeJson(j, out);
  server.send(200, "application/json", out);
}

void sendRestarting() {
  restartAt = millis() + 2000;
  server.send(200, "text/html", "<body style='background:#111;color:#eee;font-family:sans-serif;padding:20px'>"
              "Saved. Restarting - this page will reload in 20 seconds."
              "<script>setTimeout(()=>location='/',20000)</script></body>");
}

// Checks MQTT settings and tidies up the address and topic. Returns what's
// wrong, or "" when they're fine.
String checkMqtt(Settings& n) {
  MqttOptions o;
  if (n.mqOn || n.mqHost.length()) {
    const char* wrong = mqttParseAddress(n.mqHost.c_str(), n.mqPort, o);
    if (wrong) return wrong;
  }
  if (n.mqUser.isEmpty()) n.mqPass = "";
  bool hasLogin = n.mqUser.length() && n.mqPass.length();
  if (o.wss && n.mqVpn) return "a wss:// address is already encrypted and goes over the internet, so untick the VPN box";
  if (o.wss && !hasLogin) return "a wss:// broker can be reached from the internet, so it needs a user name and password";
  if (n.mqCmd && !hasLogin) return "allowing restart over MQTT needs a user name and password";
  if (n.mqKey.length() && !hasLogin) return "remote control over MQTT needs a user name and password";
  if (o.wss) {                                // kept as a full address, in its shortest form
    n.mqHost = "wss://" + String(o.host.c_str());
    if (o.port != 443) n.mqHost += ":" + String(o.port);
    if (o.path != "/mqtt") n.mqHost += o.path.c_str();
  } else if (n.mqHost.length()) {
    n.mqHost = o.host.c_str(); n.mqPort = o.port;
  }
  while (n.mqTopic.startsWith("/")) n.mqTopic.remove(0, 1);
  while (n.mqTopic.endsWith("/")) n.mqTopic.remove(n.mqTopic.length() - 1);
  if (n.mqTopic.indexOf('#') >= 0 || n.mqTopic.indexOf('+') >= 0 || n.mqTopic.length() > 100)
    return "the topic can't contain # or +, and can be up to 100 characters";
  return "";
}

void handleMqtt() {
  if (!authed()) return;
  Settings n = cfg;
  n.mqOn = server.hasArg("mqon");
  n.mqHost = server.arg("mqhost"); n.mqHost.trim();
  n.mqTopic = server.arg("mqtopic"); n.mqTopic.trim();
  n.mqUser = server.arg("mquser"); n.mqUser.trim();
  if (server.arg("mqpass").length()) n.mqPass = server.arg("mqpass");
  n.mqPort = server.arg("mqport").toInt();
  n.mqVpn = server.hasArg("mqvpn");
  n.mqBg = server.hasArg("mqbg");
  n.mqCmd = server.hasArg("mqcmd");
  String wrong = checkMqtt(n);
  if (wrong.length()) { sendPage("Nothing saved: " + wrong + "."); return; }
  if (n.mqPort < 1 || n.mqPort > 65535) n.mqPort = n.mqHost.startsWith("wss://") ? cfg.mqPort : 1883;
  trialClear();
  copyConnection(cfg, n);
  saveSettings();
  sendRestarting();
}

// Turns remote control over MQTT on (with a new key, shown once) or off
void handleRemote() {
  if (!authed()) return;
  if (server.arg("action") == "off") {
    cfg.mqKey = "";
    saveSettings();
    remoteKeyChanged();
    sendPage("Remote control over MQTT is off.");
    return;
  }
  if (server.arg("action") != "new") { sendPage("Nothing changed."); return; }
  if (cfg.webPass.isEmpty()) { sendPage("Nothing changed: set a settings page password first."); return; }
  if (!cfg.mqOn || cfg.mqUser.isEmpty() || cfg.mqPass.isEmpty()) {
    sendPage("Nothing changed: set up MQTT first, with a user name and password."); return;
  }
  static const char* LETTERS = "abcdefghijkmnpqrstuvwxyz23456789";   // 32, no l, o, 0 or 1
  String key;
  for (int i = 0; i < 32; i++) key += LETTERS[esp_random() & 31];
  cfg.mqKey = key;
  saveSettings();
  remoteKeyChanged();
  sendPage("Remote control over MQTT is on. Copy the key now: it isn't shown again.", key);
}

void handleVpn() {
  if (!authed()) return;
  // the boxes first, then anything in a pasted config overrides them
  String v;
  v = server.arg("wgpriv"); v.trim(); if (v.length()) cfg.wgPriv = v;
  v = server.arg("wgaddr"); v.trim(); if (v.length()) cfg.wgAddr = v;
  v = server.arg("wggw");   v.trim(); if (v.length()) cfg.wgGw = v;
  v = server.arg("wgpub");  v.trim(); if (v.length()) cfg.wgPeerPub = v;
  v = server.arg("wghost"); v.trim(); if (v.length()) cfg.wgHost = v;
  if (server.arg("wgport").toInt() > 0) cfg.wgPort = server.arg("wgport").toInt();
  String conf = server.arg("wgconf"); conf.trim();
  if (conf.length()) parseWgConfig(conf);
  cfg.wgOn = server.hasArg("wgon");
  trialClear();
  saveSettings();
  sendRestarting();
}

void testSound() {                            // plays even when the sound is off
  bool was = cfg.sound; cfg.sound = true;
  playPattern(PAT_LOW);
  cfg.sound = was;
}

void handleSecurity() {
  if (!authed()) return;
  if (server.hasArg("nopass")) {
    if (cfg.mqKey.length()) { sendPage("Nothing changed: turn off remote control over MQTT first. It needs a password on this page."); return; }
    cfg.webPass = "";
  } else {
    String a = server.arg("p1"), b = server.arg("p2");
    if (a.isEmpty()) { sendPage("No password entered - nothing changed."); return; }
    if (a != b)      { sendPage("Passwords didn't match - nothing changed."); return; }
    if (a.length() < 6) { sendPage("Use at least 6 characters."); return; }
    cfg.webPass = a;
  }
  saveSettings();
  sendPage(cfg.webPass.length() ? "Password set. User name is admin." : "Password removed.");
}

bool otaAllowed = false;
bool otaWrongChip = false;
bool otaFirstChunk = false;

void handleUpdateDone() {
  if (!authed()) return;
  needRedraw = true;
  webUpdating = false;
  if (!otaAllowed) { sendPage(remoteUpdating || remoteInstalled ? "Not updated: an update over MQTT is already under way." : "Not allowed."); return; }
  if (otaWrongChip) {
    sendPage("Update refused: that file was built for the other kind of board. In Arduino IDE pick "
#if BOARD_WAVESHARE_S3
             "'ESP32S3 Dev Module'"
#else
             "'ESP32 Dev Module'"
#endif
             " under Tools > Board, export the binary again and upload that.");
    return;
  }
  if (Update.hasError() || !Update.isFinished()) {
    String e = Update.errorString();
    sendPage("Update failed: " + e + ". If it mentions the partition or space: in Arduino IDE set "
             "Tools > Partition Scheme > 'Minimal SPIFFS (1.9MB APP with OTA)' and upload once by USB.");
    return;
  }
  server.send(200, "text/html", "<body style='background:#111;color:#eee;font-family:sans-serif;padding:20px'>"
              "Firmware updated. Restarting - this page will reload in 25 seconds."
              "<script>setTimeout(()=>location='/',25000)</script></body>");
  needRedraw = false;
  fwInstalled("");
  drawMessage("Firmware updated", "Restarting...");
  restartAt = millis() + 1500;
}

void handleUpdateUpload() {
  HTTPUpload& up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    otaAllowed = sameOrigin() && (cfg.webPass.isEmpty() || server.authenticate("admin", cfg.webPass.c_str()));
    if (remoteUpdating || remoteInstalled) otaAllowed = false;
    if (!otaAllowed) return;
    webUpdating = true;
    fwKeep();                                 // this version works well enough to be replacing it
    otaWrongChip = false; otaFirstChunk = true;
    stopSound();
    drawMessage("Updating firmware", "Don't unplug...");
    Serial.printf("OTA: %s\n", up.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (otaAllowed && otaFirstChunk && up.currentSize >= 14) {
      otaFirstChunk = false;
      // bytes 12-13 of an ESP32 app image name the chip it was built for
      if ((up.buf[12] | (up.buf[13] << 8)) != CONFIG_IDF_FIRMWARE_CHIP_ID) {
        otaWrongChip = true;
        Update.abort();
        drawMessage("Wrong firmware file", "Built for a different board");
        return;
      }
    }
    if (otaAllowed && Update.isRunning()) Update.write(up.buf, up.currentSize);
  } else if (up.status == UPLOAD_FILE_END) {
    if (otaAllowed && Update.isRunning()) Update.end(true);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    if (webUpdating) Update.abort();
    webUpdating = false;
    needRedraw = true;
  }
}

void startWebUi() {
  static bool routesAdded = false;
  if (WiFi.status() != WL_CONNECTED || webRunning) return;
  if (!routesAdded) {
    routesAdded = true;
    server.on("/", HTTP_GET, []() { if (authed()) sendPage(); });
    server.on("/vpn", HTTP_POST, handleVpn);
    server.on("/mqtt", HTTP_POST, handleMqtt);
    server.on("/remote", HTTP_POST, handleRemote);
    server.on("/sound", HTTP_POST, []() {
      if (!authed()) return;
      cfg.sound = !cfg.sound;
      saveSettings();
      if (!cfg.sound) stopSound();
      needRedraw = true;
      sendPage(cfg.sound ? "Alarm sound is ON." : "Alarm sound is OFF. Screen alarms still show.");
    });
    server.on("/security", HTTP_POST, handleSecurity);
    server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);
    server.on("/save", HTTP_POST, handleSave);
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/test", HTTP_POST, []() {
      if (!authed()) return;
      testSound();
      sendPage("Playing test sound.");
    });
    server.on("/forgetwifi", HTTP_POST, []() {
      if (!authed()) return;
      server.send(200, "text/html", "<body style='background:#111;color:#eee;font-family:sans-serif'>"
                  "Wi-Fi forgotten. Join the Nightscout-Monitor network to set it up again.</body>");
      delay(500);
      trialClear();
      wm.resetSettings();
      restartNow();
    });
    server.onNotFound([]() { server.sendHeader("Location", "/"); server.send(302); });
  }
  static const char* hdrs[] = { "Origin", "Referer" };
  server.collectHeaders(hdrs, 2);
  server.begin();
  webRunning = true;
  MDNS.end();
  if (MDNS.begin("nightscout")) MDNS.addService("http", "tcp", 80);
  Serial.printf("Settings page: http://%s  (http://nightscout.local)\n", WiFi.localIP().toString().c_str());
}

// ---------------------------------------------------------------------------
//  Settings over MQTT (loop()'s side of remote control)
// ---------------------------------------------------------------------------
// [remote settings]
void remoteGet(JsonObject o) {
  o["url"] = cfg.url;
  o["units"] = cfg.mmol ? "mmol" : "mgdl";
  o["ulow"] = serialized(bgForForm(cfg.urgentLow));
  o["low"] = serialized(bgForForm(cfg.low));
  o["high"] = serialized(bgForForm(cfg.high));
  o["uhigh"] = serialized(bgForForm(cfg.urgentHigh));
  o["sound"] = cfg.sound; o["flip"] = cfg.flip; o["invert"] = cfg.invert;
  o["nstart"] = cfg.nightStart; o["nend"] = cfg.nightEnd;
  o["bday"] = cfg.briDay; o["bnight"] = cfg.briNight;
  o["mqhost"] = cfg.mqHost; o["mqport"] = cfg.mqPort; o["mquser"] = cfg.mqUser; o["mqtopic"] = cfg.mqTopic;
  o["mqbg"] = cfg.mqBg; o["mqcmd"] = cfg.mqCmd; o["mqvpn"] = cfg.mqVpn;
  o["wgon"] = cfg.wgOn; o["wgaddr"] = cfg.wgAddr; o["wggw"] = cfg.wgGw; o["wgpub"] = cfg.wgPeerPub;
  o["wghost"] = cfg.wgHost; o["wgport"] = cfg.wgPort;
  o["wifi_ssid"] = WiFi.SSID();
  JsonObject has = o["has"].to<JsonObject>();       // secrets are never sent, only whether they're set
  has["secret"] = cfg.secret.length() > 0;
  has["webpass"] = cfg.webPass.length() > 0;
  has["mqpass"] = cfg.mqPass.length() > 0;
  has["wgpriv"] = cfg.wgPriv.length() > 0;
  has["wifi_pass"] = WiFi.psk().length() > 0;
}

// Reads one kind of value. False (with a reason in wrong) if it isn't that.
bool takeText(const char* name, JsonVariant v, String& to, unsigned longest, String& wrong) {
  if (!v.is<const char*>()) { wrong = String(name) + " must be text"; return false; }
  String t = v.as<const char*>();
  if (!strstr(name, "pass") && strcmp(name, "wifi_ssid")) t.trim();   // spaces can be part of those
  if (t.length() > longest) { wrong = String(name) + " is too long"; return false; }
  to = t;
  return true;
}
bool takeBool(const char* name, JsonVariant v, bool& to, String& wrong) {
  if (!v.is<bool>()) { wrong = String(name) + " must be true or false"; return false; }
  to = v.as<bool>();
  return true;
}
bool takeInt(const char* name, JsonVariant v, int& to, int low, int high, String& wrong) {
  if (!v.is<int>() || v.as<int>() < low || v.as<int>() > high) {
    wrong = String(name) + " must be " + String(low) + " to " + String(high); return false;
  }
  to = v.as<int>();
  return true;
}
bool takeBg(const char* name, JsonVariant v, int& to, String& wrong) {
  bgRejected = !v.is<float>();
  if (!bgRejected) to = parseBg(String(v.as<float>(), 1), to);
  if (bgRejected) wrong = String(name) + " must be 2 to 25 mmol/L or 36 to 450 mg/dL";
  return !bgRejected;
}

// Works on n, so nothing is changed unless all of it is right.
String remoteCheck(JsonObject o, Settings& n, String& ssid, String& wifiPass) {
  String wrong;
  bool bg = false, wifi = false, wifiPassGiven = false;
  if (o.size() == 0) return "nothing to change";
  for (JsonPair kv : o) {
    const char* k = kv.key().c_str();
    JsonVariant v = kv.value();
    #define IS(name) (!strcmp(k, name))
    bool ok;
    if (IS("url")) {
      ok = takeText(k, v, n.url, 128, wrong);
      if (ok && n.url.isEmpty()) return "url can't be empty";
      n.url = normaliseUrl(n.url);
    }
    else if (IS("secret"))  ok = takeText(k, v, n.secret, 128, wrong);
    else if (IS("units")) {
      String u;
      ok = takeText(k, v, u, 4, wrong);
      if (ok && u != "mmol" && u != "mgdl") return "units must be mmol or mgdl";
      n.mmol = u == "mmol";
    }
    else if (IS("ulow"))    { bg = true; ok = takeBg(k, v, n.urgentLow, wrong); }
    else if (IS("low"))     { bg = true; ok = takeBg(k, v, n.low, wrong); }
    else if (IS("high"))    { bg = true; ok = takeBg(k, v, n.high, wrong); }
    else if (IS("uhigh"))   { bg = true; ok = takeBg(k, v, n.urgentHigh, wrong); }
    else if (IS("sound"))   ok = takeBool(k, v, n.sound, wrong);
    else if (IS("flip"))    ok = takeBool(k, v, n.flip, wrong);
    else if (IS("invert"))  ok = takeBool(k, v, n.invert, wrong);
    else if (IS("nstart"))  ok = takeInt(k, v, n.nightStart, 0, 23, wrong);
    else if (IS("nend"))    ok = takeInt(k, v, n.nightEnd, 0, 23, wrong);
    else if (IS("bday"))    ok = takeInt(k, v, n.briDay, 10, 255, wrong);
    else if (IS("bnight"))  ok = takeInt(k, v, n.briNight, 1, 255, wrong);
    else if (IS("webpass")) {
      ok = takeText(k, v, n.webPass, 64, wrong);
      if (ok && n.webPass.length() < 6) return "webpass must be at least 6 characters";
    }
    else if (IS("mqhost"))  ok = takeText(k, v, n.mqHost, 128, wrong);
    else if (IS("mqport"))  ok = takeInt(k, v, n.mqPort, 1, 65535, wrong);
    else if (IS("mquser"))  ok = takeText(k, v, n.mqUser, 128, wrong);
    else if (IS("mqpass"))  ok = takeText(k, v, n.mqPass, 128, wrong);
    else if (IS("mqtopic")) ok = takeText(k, v, n.mqTopic, 100, wrong);
    else if (IS("mqbg"))    ok = takeBool(k, v, n.mqBg, wrong);
    else if (IS("mqcmd"))   ok = takeBool(k, v, n.mqCmd, wrong);
    else if (IS("mqvpn"))   ok = takeBool(k, v, n.mqVpn, wrong);
    else if (IS("wgon"))    ok = takeBool(k, v, n.wgOn, wrong);
    else if (IS("wgpriv"))  ok = takeText(k, v, n.wgPriv, 64, wrong);
    else if (IS("wgaddr"))  ok = takeText(k, v, n.wgAddr, 15, wrong);
    else if (IS("wggw"))    ok = takeText(k, v, n.wgGw, 15, wrong);
    else if (IS("wgpub"))   ok = takeText(k, v, n.wgPeerPub, 64, wrong);
    else if (IS("wghost"))  ok = takeText(k, v, n.wgHost, 128, wrong);
    else if (IS("wgport"))  ok = takeInt(k, v, n.wgPort, 1, 65535, wrong);
    else if (IS("wifi_ssid")) { wifi = true; ok = takeText(k, v, ssid, 32, wrong); }
    else if (IS("wifi_pass")) { wifiPassGiven = true; ok = takeText(k, v, wifiPass, 63, wrong); }
    else return String("unknown setting: ") + k;
    #undef IS
    if (!ok) return wrong;
  }
  if (bg && !(n.urgentLow < n.low && n.low < n.high && n.high < n.urgentHigh))
    return "the alarm levels must go up in order: urgent low, low, high, urgent high";
  if (wifi != wifiPassGiven) return "wifi_ssid and wifi_pass must be sent together";
  if (wifi && ssid.isEmpty()) return "wifi_ssid can't be empty";
  if (wifiPass.length() && wifiPass.length() < 8) return "wifi_pass must be at least 8 characters, or empty for an open network";
  if (n.wgOn) {
    IPAddress ip;
    if (!wgConfigured(n)) return "the VPN isn't fully set up";
    if (!ip.fromString(n.wgAddr) || !ip.fromString(n.wgGw)) return "the VPN addresses must look like 10.99.0.2";
  }
  if (n.mqVpn && !n.wgOn) return "MQTT can't go through the VPN while the VPN is off";
  return checkMqtt(n);
}

void remoteSet(JsonObject o, JsonDocument& answer) {
  Settings n = cfg;
  String ssid, wifiPass;
  String wrong = remoteCheck(o, n, ssid, wifiPass);
  if (wrong.isEmpty() && restartAt) wrong = "about to restart, try again in a minute";
  answer["ok"] = wrong.isEmpty();
  if (wrong.length()) { answer["error"] = wrong; return; }

  bool restarting = ssid.length() || !sameConnection(n, cfg), soundWas = cfg.sound;
  if (restarting) {                           // used from the restart on, so this answer still gets out
    nextCfg = n; haveNext = true;
    nextSsid = ssid; nextWifiPass = wifiPass;
    copyConnection(n, cfg);
  }
  applySettings(n);
  if (cfg.sound != soundWas) showSoundNotice();
  mqttLastCommand = restarting ? "trying new connection settings" : "settings changed";
  mqttCommandDone = true;
  if (restarting) {
    stopSound();
    drawMessage("Restarting...", "New connection settings");
    restartAt = millis() + 3000;
  }
  answer["restarting"] = restarting;
}
// [/remote settings]

void remoteLoop() {
  RemoteAsk a;
  if (remoteAsks && xQueueReceive(remoteAsks, &a, 0) == pdTRUE) {
    JsonDocument q, answer;
    bool late = elapsed(a.at, 10000);         // the sender has probably given up, so don't surprise anyone
    bool bad = (bool)deserializeJson(q, a.json);
    free(a.json);
    String cmd = q["cmd"] | "";
    if (bad || late) { answer["ok"] = false; answer["error"] = "busy, try again"; }
    else if (cmd == "get") { answer["ok"] = true; remoteGet(answer["settings"].to<JsonObject>()); }
    else if (cmd == "set") remoteSet(q["settings"].as<JsonObject>(), answer);
    else if (cmd == "test") { testSound(); answer["ok"] = true; }
    else { answer["ok"] = false; answer["error"] = "unknown command"; }
    String s; serializeJson(answer, s);
    char* out = strdup(s.c_str());
    xQueueSend(remoteAnswers, &out, 0);       // always room: one request at a time
  }

  if (remoteInstalled && !restartAt && !alarmActive) {
    stopSound();
    drawMessage("Firmware updated", "Restarting...");
    restartAt = millis() + 3000;
  }
}

// ---------------------------------------------------------------------------
//  On-screen setup: touch calibration, Wi-Fi list and keyboard
// ---------------------------------------------------------------------------
struct TouchCal { bool valid; bool swap; int16_t x1, x2, y1, y3; bool flip; } tcal = { false, false, 0, 0, 0, 0, false };

bool touchCalibrated() { return tcal.valid; }

void loadTouchCal() {
  prefs.begin("touch", true);
  tcal.valid = prefs.getBool("ok", false);
  tcal.swap  = prefs.getBool("swap", false);
  tcal.x1    = prefs.getShort("x1", 0);
  tcal.x2    = prefs.getShort("x2", 0);
  tcal.y1    = prefs.getShort("y1", 0);
  tcal.y3    = prefs.getShort("y3", 0);
  tcal.flip  = prefs.getBool("flip", false);
  prefs.end();
  if (tcal.x1 == tcal.x2 || tcal.y1 == tcal.y3) tcal.valid = false;
}

void saveTouchCal() {
  prefs.begin("touch", false);
  prefs.putBool("ok", tcal.valid);  prefs.putBool("swap", tcal.swap);
  prefs.putShort("x1", tcal.x1);    prefs.putShort("x2", tcal.x2);
  prefs.putShort("y1", tcal.y1);    prefs.putShort("y3", tcal.y3);
  prefs.putBool("flip", tcal.flip);
  prefs.end();
}

// averaged raw reading while pressed
bool rawTouch(int& rx, int& ry) {
#if BOARD_WAVESHARE_S3
  return capTouch(rx, ry);
#else
  if (!touch.touched()) return false;
  long sx = 0, sy = 0; int n = 0;
  for (int i = 0; i < 8; i++) {
    TS_Point p = touch.getPoint();
    if (p.z > 150) { sx += p.x; sy += p.y; n++; }
    delay(2);
  }
  if (!n) return false;
  rx = sx / n; ry = sy / n;
  return true;
#endif
}

void mapTouch(int rx, int ry, int& x, int& y) {
  int a = tcal.swap ? ry : rx, b = tcal.swap ? rx : ry;
  x = 20 + (long)(a - tcal.x1) * 280 / (tcal.x2 - tcal.x1);
  y = 20 + (long)(b - tcal.y1) * 200 / (tcal.y3 - tcal.y1);
  if (tcal.flip != cfg.flip) { x = SCREEN_W - 1 - x; y = SCREEN_H - 1 - y; }
  x = constrain(x, 0, SCREEN_W - 1);
  y = constrain(y, 0, SCREEN_H - 1);
}

// Wait for a tap (press + release). raw=true returns raw touch values.
bool waitTap(int& x, int& y, uint32_t timeoutMs, bool raw = false) {
  uint32_t start = millis();
  // wait until any earlier press (e.g. the 3-second hold) is let go, so it
  // can't count as a tap on whatever is drawn next
  while (touchPressed()) {
    if (elapsed(start, timeoutMs)) return false;
    delay(5);
  }
  while (!elapsed(start, timeoutMs)) {
    int rx, ry;
    if (rawTouch(rx, ry)) {
      int rx2, ry2;
      delay(15);
      if (rawTouch(rx2, ry2)) { rx = (rx + rx2) / 2; ry = (ry + ry2) / 2; }
      uint32_t r = millis();
      while (touchPressed() && !elapsed(r, 3000)) delay(5);
      delay(30);
      if (raw || !tcal.valid) { x = rx; y = ry; }
      else mapTouch(rx, ry, x, y);
      return true;
    }
    delay(8);
  }
  return false;
}

void drawBtn(int x, int y, int w, int h, const String& label, uint16_t bg, uint16_t fg = C_TEXT, int font = 2) {
  tft.fillRoundRect(x, y, w, h, 5, bg);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(fg, bg);
  tft.drawString(label, x + w / 2, y + h / 2 + 1, font);
  tft.setTextDatum(TL_DATUM);
}

bool inBox(int px, int py, int x, int y, int w, int h) { return px >= x && px < x + w && py >= y && py < y + h; }

bool calibrateTouch() {
  const int pts[3][2] = { {20, 20}, {300, 20}, {20, 220} };
  int raw[3][2];
  for (int attempt = 0; attempt < 3; attempt++) {
    for (int i = 0; i < 3; i++) {
      tft.fillScreen(C_BG);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(C_ACCENT, C_BG);
      tft.drawString("Touch calibration", SCREEN_W / 2, 100, 4);
      tft.setTextColor(C_DIM, C_BG);
      tft.drawString("Tap the centre of the cross (" + String(i + 1) + " of 3)", SCREEN_W / 2, 132, 2);
      tft.drawString("A fingernail works best", SCREEN_W / 2, 152, 2);
      tft.setTextDatum(TL_DATUM);
      int cx = pts[i][0], cy = pts[i][1];
      tft.drawFastHLine(cx - 12, cy, 25, C_GREEN);
      tft.drawFastVLine(cx, cy - 12, 25, C_GREEN);
      tft.drawCircle(cx, cy, 6, C_GREEN);
      if (!waitTap(raw[i][0], raw[i][1], 60000, true)) return false;
    }
    bool swap = abs(raw[1][1] - raw[0][1]) > abs(raw[1][0] - raw[0][0]);
    int x1 = swap ? raw[0][1] : raw[0][0], x2 = swap ? raw[1][1] : raw[1][0];
    int y1 = swap ? raw[0][0] : raw[0][1], y3 = swap ? raw[2][0] : raw[2][1];
    if (abs(x2 - x1) < TOUCH_CAL_MIN_SPAN || abs(y3 - y1) < TOUCH_CAL_MIN_SPAN) {
      drawMessage("Didn't quite catch that", "Let's try again");
      delay(1500);
      continue;
    }
    tcal = { true, swap, (int16_t)x1, (int16_t)x2, (int16_t)y1, (int16_t)y3, cfg.flip };
    saveTouchCal();
    drawMessage("Touch calibrated", "");
    delay(800);
    return true;
  }
  return false;
}

// ---- Keyboard ---------------------------------------------------------------
bool keyboardInput(const String& title, String& text, bool secret) {
  static const char* LAY[3][4] = {
    { "1234567890", "qwertyuiop", "asdfghjkl.", "zxcvbnm-" },
    { "1234567890", "QWERTYUIOP", "ASDFGHJKL@", "ZXCVBNM_" },
    { "!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "~`" } };
  const int KW = 32, KH = 36, Y0 = 46, RS = 40, YB = 206, BH = 32;
  int layer = 0;
  bool show = !secret;

  auto rowX0 = [&](int r) {
    int n = strlen(LAY[layer][r]);
    int w = n * KW + (r == 3 ? 2 * KW : 0);
    return (SCREEN_W - w) / 2;
  };
  auto drawField = [&]() {
    tft.fillRect(0, 16, SCREEN_W, 28, C_BG);
    tft.drawRoundRect(4, 17, SCREEN_W - 8, 26, 4, C_DIM);
    String s;
    if (show) s = text; else for (unsigned i = 0; i < text.length(); i++) s += '*';
    s += "_";
    while (tft.textWidth(s, 2) > SCREEN_W - 24) s = s.substring(1);
    tft.setTextColor(C_TEXT, C_BG);
    tft.setTextDatum(ML_DATUM);
    tft.drawString(s, 10, 30, 2);
    tft.setTextDatum(TL_DATUM);
  };
  auto drawAll = [&]() {
    tft.fillScreen(C_BG);
    tft.setTextColor(C_ACCENT, C_BG);
    String t = title;
    while (tft.textWidth(t, 2) > SCREEN_W - 10) t = t.substring(0, t.length() - 1);
    tft.drawString(t, 6, 0, 2);
    drawField();
    for (int r = 0; r < 4; r++) {
      int x0 = rowX0(r), n = strlen(LAY[layer][r]);
      for (int c = 0; c < n; c++) drawBtn(x0 + c * KW + 1, Y0 + r * RS, KW - 2, KH, String(LAY[layer][r][c]), C_BTN);
      if (r == 3) drawBtn(x0 + n * KW + 1, Y0 + r * RS, 2 * KW - 2, KH, "<-", C_BTN2);
    }
    drawBtn(0,   YB, 46, BH, layer == 1 ? "abc" : "ABC", C_BTN2);
    drawBtn(48,  YB, 46, BH, layer == 2 ? "abc" : "#+=", C_BTN2);
    drawBtn(96,  YB, 94, BH, "space", C_BTN);
    if (secret) drawBtn(192, YB, 46, BH, show ? "Hide" : "Show", C_BTN2);
    drawBtn(240, YB, 38, BH, "X", C_RED);
    drawBtn(280, YB, 40, BH, "OK", 0x0400);
  };

  drawAll();
  for (;;) {
    int x, y;
    if (!waitTap(x, y, 180000)) return false;            // 3 min idle: give up
    if (y >= YB - 2) {
      if (x < 47)       { layer = layer == 1 ? 0 : 1; drawAll(); }
      else if (x < 95)  { layer = layer == 2 ? 0 : 2; drawAll(); }
      else if (x < 191) { if (text.length() < 64) text += ' '; drawField(); }
      else if (x < 239) { if (secret) { show = !show; drawAll(); } }
      else if (x < 279) return false;
      else return true;
    } else if (y >= Y0 - 2 && y < Y0 + 4 * RS) {
      int r = constrain((y - Y0 + 2) / RS, 0, 3);
      int x0 = rowX0(r), n = strlen(LAY[layer][r]);
      if (x < x0) continue;
      int c = (x - x0) / KW;
      if (c < n) { if (text.length() < 64) text += LAY[layer][r][c]; drawField(); }
      else if (r == 3 && c < n + 2) { if (text.length()) text.remove(text.length() - 1); drawField(); }
    }
  }
}

// ---- Wi-Fi list -------------------------------------------------------------
bool connectWifi(const String& ssid, const String& pass) {
  drawMessage("Connecting...", ssid.c_str());
  String oldSsid = WiFi.SSID(), oldPass = WiFi.psk();
  if (webRunning) { server.stop(); webRunning = false; }
  trialClear();                               // someone is here choosing for themselves
  WiFi.disconnect();
  delay(200);
  WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : nullptr);   // also saved for next boot
  uint32_t s = millis();
  while (WiFi.status() != WL_CONNECTED && !elapsed(s, 20000)) delay(200);
  bool ok = WiFi.status() == WL_CONNECTED;
  if (!ok && oldSsid.length() && oldSsid != ssid) {
    WiFi.disconnect(); delay(200);
    WiFi.begin(oldSsid.c_str(), oldPass.c_str());                    // go back to the old network
  }
  if (ok) {
    if (wgUp) useWifiForInternet();
    String l = "http://" + WiFi.localIP().toString();
    drawMessage("Connected", l.c_str());
    delay(2000);
    lastPollMs = 0;
  }
  return ok;
}

struct NetInfo { String ssid; int rssi; bool open; };

bool wifiPicker() {
  for (;;) {                                         // scan loop
    drawMessage("Looking for Wi-Fi...", "");
    int n = WiFi.scanNetworks();
    std::vector<NetInfo> nets;
    for (int i = 0; i < n; i++) {
      String s = WiFi.SSID(i);
      if (s.isEmpty()) continue;
      bool found = false;
      for (auto& e : nets) if (e.ssid == s) { found = true; if ((int)WiFi.RSSI(i) > e.rssi) e.rssi = (int)WiFi.RSSI(i); }
      if (!found) nets.push_back({ s, (int)WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN });
    }
    WiFi.scanDelete();
    std::sort(nets.begin(), nets.end(), [](const NetInfo& a, const NetInfo& b) { return a.rssi > b.rssi; });

    const int PER = 5, RY = 28, RH = 34;
    int page = 0, pages = max(1, (int)((nets.size() + PER - 1) / PER));
    bool rescan = false;
    while (!rescan) {
      tft.fillScreen(C_BG);
      tft.setTextColor(C_ACCENT, C_BG);
      tft.drawString("Choose Wi-Fi", 8, 4, 4);
      if (pages > 1) { tft.setTextColor(C_DIM, C_BG); tft.setTextDatum(TR_DATUM); tft.drawString(String(page + 1) + "/" + String(pages), SCREEN_W - 8, 10, 2); tft.setTextDatum(TL_DATUM); }
      if (nets.empty()) { tft.setTextColor(C_DIM, C_BG); tft.drawString("No networks found", 12, 60, 2); }
      for (int i = 0; i < PER; i++) {
        int idx = page * PER + i;
        if (idx >= (int)nets.size()) break;
        int y = RY + i * (RH + 1);
        bool current = WiFi.status() == WL_CONNECTED && nets[idx].ssid == WiFi.SSID();
        tft.fillRoundRect(4, y, SCREEN_W - 8, RH, 5, current ? 0x0320 : C_BTN);
        String name = nets[idx].ssid;
        while (tft.textWidth(name, 2) > 220) name = name.substring(0, name.length() - 1);
        tft.setTextColor(C_TEXT, current ? 0x0320 : C_BTN);
        tft.drawString(name, 14, y + 9, 2);
        int bars = nets[idx].rssi > -55 ? 4 : nets[idx].rssi > -65 ? 3 : nets[idx].rssi > -75 ? 2 : 1;
        for (int b = 0; b < 4; b++) {
          int h = 4 + b * 4, bx = SCREEN_W - 34 + b * 6, by = y + RH - 8;
          if (b < bars) tft.fillRect(bx, by - h, 4, h, C_TEXT); else tft.drawRect(bx, by - h, 4, h, C_DIM);
        }
        if (!nets[idx].open) {                               // padlock
          int lx = SCREEN_W - 52, ly = y + 12;
          tft.drawRoundRect(lx + 1, ly - 5, 7, 8, 3, C_DIM);
          tft.fillRect(lx, ly, 9, 8, C_DIM);
        }
      }
      const int BY = 206, BW = 62;
      drawBtn(0, BY, BW, 32, "Rescan", C_BTN2);
      drawBtn(64, BY, BW, 32, "<", page > 0 ? C_BTN2 : C_DARK);
      drawBtn(128, BY, BW, 32, ">", page < pages - 1 ? C_BTN2 : C_DARK);
      drawBtn(192, BY, BW, 32, "Other", C_BTN2);
      drawBtn(256, BY, 64, 32, "Back", C_BTN2);

      int x, y;
      if (!waitTap(x, y, 180000)) return false;
      if (y >= BY - 2) {
        if (x < 64) rescan = true;
        else if (x < 128) { if (page > 0) page--; }
        else if (x < 192) { if (page < pages - 1) page++; }
        else if (x < 256) {
          String ssid, pass;
          if (!keyboardInput("Network name (hidden network)", ssid, false) || ssid.isEmpty()) continue;
          if (!keyboardInput("Password for " + ssid + " (blank if none)", pass, true)) continue;
          if (connectWifi(ssid, pass)) return true;
          drawMessage("Couldn't connect", "Check the name and password"); delay(2500);
        }
        else return false;
        continue;
      }
      int i = (y - RY) / (RH + 1);
      int idx = page * PER + i;
      if (y < RY || i >= PER || idx >= (int)nets.size()) continue;
      String pass;
      if (!nets[idx].open) {
        bool again = true;
        while (again) {
          if (!keyboardInput("Password for " + nets[idx].ssid, pass, true)) { again = false; break; }
          if (connectWifi(nets[idx].ssid, pass)) return true;
          drawMessage("Couldn't connect", "Wrong password? Try again"); delay(2500);
        }
      } else {
        if (connectWifi(nets[idx].ssid, "")) return true;
        drawMessage("Couldn't connect", nets[idx].ssid.c_str()); delay(2500);
      }
    }
  }
}

// ---- Setup menu (hold the screen 3 s) -----------------------------------------
void setupMenu() {
  stopSound();
  setBacklight(cfg.briDay);
  if (!tcal.valid && !calibrateTouch()) { needRedraw = true; return; }
  for (;;) {
    tft.fillScreen(C_BG);
    tft.setTextColor(C_ACCENT, C_BG);
    tft.drawString("Setup", 10, 8, 4);
    drawBtn(10, 44, 300, 40, "Choose Wi-Fi on this screen", C_BTN);
    drawBtn(10, 92, 300, 40, "Wi-Fi setup with phone", C_BTN);
    drawBtn(10, 140, 96, 36, "Calibrate", C_BTN2);
    drawBtn(112, 140, 96, 36, cfg.sound ? "Sound: ON" : "Sound: OFF", cfg.sound ? 0x0400 : 0x8000);
    drawBtn(214, 140, 96, 36, "Back", C_BTN2);
    tft.setTextColor(C_DIM, C_BG);
    String w = WiFi.status() == WL_CONNECTED ? "On " + WiFi.SSID() + "   http://" + WiFi.localIP().toString() : String("Not connected to Wi-Fi");
    tft.drawString(w, 10, 192, 2);
    tft.drawString("Other settings: open the address above", 10, 212, 2);

    int x, y;
    if (!waitTap(x, y, 60000)) break;
    if (inBox(x, y, 10, 44, 300, 40))       { if (wifiPicker()) break; }
    else if (inBox(x, y, 10, 92, 300, 40))  { runPortalOnDemand(); break; }
    else if (inBox(x, y, 10, 140, 96, 36))  { calibrateTouch(); }
    else if (inBox(x, y, 112, 140, 96, 36)) { cfg.sound = !cfg.sound; saveSettings(); if (!cfg.sound) stopSound(); }
    else if (inBox(x, y, 214, 140, 96, 36)) break;
  }
  if (WiFi.status() == WL_CONNECTED && !webRunning) startWebUi();
  needRedraw = true;
}

// First start with no Wi-Fi saved: phone portal runs, and a tap switches to on-screen setup.
bool firstRunHint = false;
void firstRunWifi(const char* apPass) {
  firstRunHint = true;
  wm.setConfigPortalBlocking(false);
  wm.setConfigPortalTimeout(0);
  wm.startConfigPortal(PORTAL_AP_NAME, apPass);
  for (;;) {
    if (wm.process() || WiFi.status() == WL_CONNECTED) break;   // done from the phone
    if (touchPressed()) {
      uint32_t t = millis();
      while (touchPressed() && !elapsed(t, 3000)) delay(5);
      wm.stopConfigPortal();
      WiFi.mode(WIFI_STA);
      if ((tcal.valid || calibrateTouch()) && wifiPicker()) break;
      wm.startConfigPortal(PORTAL_AP_NAME, apPass);              // cancelled: back to phone setup
    }
    delay(10);
  }
  if (WiFi.getMode() != WIFI_STA) { wm.stopConfigPortal(); WiFi.mode(WIFI_STA); }
  wm.setConfigPortalBlocking(true);
  firstRunHint = false;
}

// ---------------------------------------------------------------------------
//  Setup / loop
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  Serial.println("\nNightscout monitor " FW_VERSION " starting");

#if BOARD_WAVESHARE_S3
  pinMode(POWER_HOLD_PIN, OUTPUT); digitalWrite(POWER_HOLD_PIN, HIGH);   // stay on if USB power drops
#endif
  soundInit();
#if LED_ENABLED
  pinMode(LED_R_PIN, OUTPUT); pinMode(LED_G_PIN, OUTPUT); pinMode(LED_B_PIN, OUTPUT);
#endif
  setLed(false, false, false);

  loadSettings();
  trialBegin();

  backlightInit();
  setBacklight(0);
  tft.init();
  tft.invertDisplay(cfg.invert);
  tft.setRotation(0);
  tft.fillScreen(C_BG);              // clear the whole panel memory, not just one orientation
  tft.setRotation(cfg.flip ? 3 : 1);
  tft.fillScreen(C_BG);
  Serial.printf("Display %dx%d\n", tft.width(), tft.height());
  setBacklight(cfg.briDay);

  touchInit();
  drawBootMessage("Connecting to Wi-Fi...");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  wm.setTitle("Nightscout Monitor");
  wm.setClass("invert");
  wm.setAPCallback(drawPortalScreen);
  wm.setSaveParamsCallback(onSaveParams);
  static std::vector<const char*> menu = { "wifi", "param", "info", "exit" };
  wm.setMenu(menu);
  wm.setConnectTimeout(20);
  buildParams();

  const char* apPass = strlen(PORTAL_AP_PASSWORD) ? PORTAL_AP_PASSWORD : nullptr;
  loadTouchCal();
  if (!wm.getWiFiIsSaved()) {
    firstRunWifi(apPass);                         // first run: phone portal, or tap to set up on screen
  } else {
    wm.setConfigPortalTimeout(180);               // Wi-Fi gone? portal for 3 min, then keep retrying
    if (trialOn || fwOnTrial) wm.setEnableConfigPortal(false);   // these sort themselves out sooner
    wm.autoConnect(PORTAL_AP_NAME, apPass);
  }
  WiFi.mode(WIFI_STA);
  for (int i = 0; i < 100 && WiFi.status() != WL_CONNECTED; i++) delay(100);
  if (trialWifi && WiFi.status() != WL_CONNECTED) trialUndo();   // wrong name or password: don't wait 5 minutes
  startWebUi();
  mqttStart();

  configTzTime(TZ_INFO, "pool.ntp.org", "time.google.com");
  drawBootMessage("Getting time + readings...");
  for (int i = 0; i < 50 && !timeValid(); i++) delay(100);

  needRedraw = true;
}

void loop() {
  if (!restartAt) handleTouch();             // nothing to tap while restarting
  soundUpdate();

  // settings web page
  if (WiFi.status() == WL_CONNECTED) {
    if (!webRunning) startWebUi();
    server.handleClient();
  } else if (webRunning) {
    server.stop(); webRunning = false;     // restarted when Wi-Fi comes back
  }
  wgLoop();
  static bool lastVpn = false;
  bool vpnNow = wgConnected();
  if (vpnNow != lastVpn) { lastVpn = vpnNow; if (!needRedraw) drawHeader(); }
  static bool lastMqtt = false;
  bool mqttNow = mqttConnected();
  if (mqttNow != lastMqtt) { lastMqtt = mqttNow; if (!needRedraw && !restartAt) drawHeader(); }
  static bool lastWifi = false;
  bool wifiNow = WiFi.status() == WL_CONNECTED;
  if (lastWifi && !wifiNow) wifiDropCount++;
  lastWifi = wifiNow;
  if (restartAt && !before(restartAt)) restartNow();

  if (!job.running && WiFi.status() == WL_CONNECTED && cfg.url.length() &&
      (lastPollMs == 0 || elapsed(lastPollMs, POLL_INTERVAL_MS))) {
    startFetch(histCount == 0 || lastFullMs == 0 || elapsed(lastFullMs, FULL_REFRESH_MS));
  }
  // one request per pass; wait while an alarm pattern is playing so a slow
  // reply can't hold a single note on
  if (job.running && !curPat) {
    if (WiFi.status() != WL_CONNECTED || cfg.url.isEmpty()) job.running = false;
    else if (fetchStep()) {
      everPolled = true;
      if (lastHttpCode != 200) nsFailCount++;
      lastPollMs = millis();
      if (lastPollMs == 0) lastPollMs = 1;
    }
  }

  updateAlarm();
  updateBacklight();
  updateLed();
  remoteLoop();
  trialLoop();
  mqttLoop();

  if (noticeUntil && (alarmActive || !before(noticeUntil))) { noticeUntil = 0; needRedraw = true; }
  if (restartAt) { /* keep the "Restarting" message up */ }
  else if (noticeUntil) { /* sound on/off message showing */ }
  else if (needRedraw) drawScreen();
  else if (dataChanged) drawScreenPartial();
  else if (elapsed(lastDrawMs, 20000)) {          // keep clock + "min ago" ticking
    // partial updates only: a full redraw clears the screen and flickers
    if (screen == 0) { drawHeader(); drawStatusLine(); if (alarmActive) drawAlarmBorder(flashOn); }
    else if (screen == 1) drawHeader();
    else drawInfoScreen(false);
    lastDrawMs = millis();
  }

  delay(10);
}
