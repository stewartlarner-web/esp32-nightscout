#pragma once

// Firmware version. Goes up by one (1.0.1, 1.0.2, ...) with every release;
// shown on the Info screen, the settings page and the serial log.
#define FW_VERSION       "1.0.13"
// ---------------------------------------------------------------------------
//  Hardware + behaviour settings.
//  Nightscout URL, token, units and alarm levels are NOT set here - they are
//  entered on the setup page the device shows on first boot (or long-press
//  the screen for 3 seconds to open it again).
// ---------------------------------------------------------------------------

// ---- Which board ------------------------------------------------------------
// Picked automatically from Tools > Board in the Arduino IDE:
//   "ESP32 Dev Module"   -> LCDwiki 2.8" ESP32-32E (E32R28T / E32R28T-1)
//   "ESP32S3 Dev Module" -> Waveshare ESP32-S3-Touch-LCD-2.8
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  #define BOARD_WAVESHARE_S3 1
#else
  #define BOARD_WAVESHARE_S3 0
#endif

#if BOARD_WAVESHARE_S3
// ---- Board pins (Waveshare ESP32-S3-Touch-LCD-2.8, IPS, capacitive touch) --
// Screen pins are in TFT_eSPI's User_Setup.h (ST7789: MOSI 45, SCLK 40,
// CS 42, DC 41, RST 39).
#define TOUCH_SDA        1      // CST328 (V1 boards) or CST3530 (V2), I2C
#define TOUCH_SCL        3
#define TOUCH_INT_PIN    4
#define TOUCH_RST_PIN    2

#define BACKLIGHT_PIN    5
#define I2S_BCLK_PIN     48     // PCM5101 audio DAC -> amplifier -> speaker
#define I2S_LRCK_PIN     38
#define I2S_DOUT_PIN     47
#define I2S_SAMPLE_RATE  44100
#define I2S_VOLUME       30000  // square-wave level, max 32767
#define BATTERY_PIN      8      // battery voltage, through a divide-by-3
#define BATTERY_SCALE    (3.0f / 0.990476f)   // from Waveshare's own demo
#define POWER_HOLD_PIN   7      // HIGH keeps the board on when running from a battery

#define LED_ENABLED      0      // no RGB LED on this board
#define TOUCH_CAL_MIN_SPAN 100  // calibration taps must be this far apart (touch units)

#else
// ---- Board pins (LCDwiki 2.8" ESP32-32E, E32R28T / E32R28T-1) -------------
#define TOUCH_SCK        25
#define TOUCH_MOSI       32
#define TOUCH_MISO       39
#define TOUCH_CS_PIN     33
#define TOUCH_IRQ_PIN    36

#define BACKLIGHT_PIN    21
#define SPEAKER_PIN      26     // DAC output to the on-board amplifier
#define AUDIO_EN_PIN     4      // amplifier enable, LOW = on

#define LED_R_PIN        22     // RGB LED, common anode (LOW = on)
#define LED_G_PIN        16
#define LED_B_PIN        17
#define LED_ENABLED      1      // 0 to keep the RGB LED off
#define TOUCH_CAL_MIN_SPAN 400  // calibration taps must be this far apart (touch units)
#endif

// ---- Screen ---------------------------------------------------------------
#define SCREEN_ROTATION  1      // 1 = landscape; 3 = landscape flipped 180°

// ---- Time zone (POSIX string). UK by default -------------------------------
#define TZ_INFO          "GMT0BST,M3.5.0/1,M10.5.0"

// ---- Brightness (0-255) and night dimming ---------------------------------
#define BRIGHTNESS_DAY   255
#define BRIGHTNESS_NIGHT 20
#define NIGHT_START_HOUR 22     // dim from 22:00 ...
#define NIGHT_END_HOUR   7      // ... until 07:00 (set both equal to disable)
#define WAKE_SECONDS     20     // a tap at night brightens the screen this long

// ---- Polling ---------------------------------------------------------------
#define POLL_INTERVAL_MS 60000UL   // check for a new reading every minute
#define FULL_REFRESH_MS  900000UL  // reload the full 24h history every 15 min
#define STALE_MINUTES    15        // reading older than this = "stale"
#define GRAPH_HOURS      3         // hours shown on the main screen graph
#define HTTP_TIMEOUT_MS  6000      // give up on a slow Nightscout reply after this; keeps alarms responsive

// ---- Setup portal ----------------------------------------------------------
#define PORTAL_AP_NAME     "Nightscout-Monitor"
#define PORTAL_AP_PASSWORD ""      // set 8+ chars to password-protect setup
#define LONG_PRESS_MS      3000

// ---- Defaults used before setup (all in mg/dL) ----------------------------
#define DEFAULT_URGENT_LOW   56    // 3.1 mmol/L
#define DEFAULT_LOW          77    // 4.3 mmol/L
#define DEFAULT_HIGH         288   // 16.0 mmol/L
#define DEFAULT_URGENT_HIGH  305   // 16.9 mmol/L
#define DEFAULT_MMOL         true

// ---- Alarm sound (how often each alarm repeats until snoozed, seconds) ----
#define REPEAT_URGENT_LOW    20
#define REPEAT_LOW           60
#define REPEAT_URGENT_HIGH   120
#define REPEAT_HIGH          600
#define REPEAT_STALE         600
// Snooze lengths (minutes) when you tap the screen during an alarm
#define SNOOZE_URGENT_LOW    15
#define SNOOZE_LOW           30
#define SNOOZE_URGENT_HIGH   30
#define SNOOZE_HIGH          60
#define SNOOZE_STALE         30

// How long the "Alarm sound is OFF" message shows after tapping the speaker button
#define SOUND_NOTICE_MS      2500

// ---- Remote access (WireGuard VPN) ------------------------------------------
// Needs the "WireGuard-ESP32" library (Library Manager). Set to 0 to build
// without it. The VPN itself is switched on and set up on the settings page.
#define ENABLE_WIREGUARD     1
#define WG_KEEPALIVE_SECONDS 25        // keeps the tunnel open through NAT
#define WG_TUNNEL_MASK       "255.255.255.0"

// ---- MQTT status messages ----------------------------------------------------
// Switched on and set up on the settings page. Changes to the sound, alarm or
// reading are sent straight away; everything else goes this often.
#define MQTT_INTERVAL_MS     60000UL
// MQTT over WSS keeps an encrypted connection open, which takes about 45 KB.
// Nightscout needs as much again for each check, so WSS only connects with
// this much memory free, and gives way if less than the second figure is left.
#define WSS_START_HEAP       110000
#define WSS_KEEP_HEAP        60000
#define WSS_BACKOFF_MS       300000UL   // then waits this long before trying again

// ---- Undoing remote changes that don't work ----------------------------------
// Counted from the restart. New connection settings must reach the broker, and
// new firmware must do what the old version could, or the monitor goes back.
#define SETTINGS_TRIAL_MS    300000UL
#define FIRMWARE_TRIAL_MS    600000UL
