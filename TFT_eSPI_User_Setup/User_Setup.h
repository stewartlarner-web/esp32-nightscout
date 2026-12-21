// TFT_eSPI setup for the Nightscout monitor. One file covers both boards:
//   - LCDwiki 2.8" ESP32-32E (E32R28T / E32R28T-1), Tools > Board "ESP32 Dev Module"
//   - Waveshare ESP32-S3-Touch-LCD-2.8,             Tools > Board "ESP32S3 Dev Module"
// The right half is picked from the board chosen in the Arduino IDE.
// Copy this file over:  Documents/Arduino/libraries/TFT_eSPI/User_Setup.h

#if defined(CONFIG_IDF_TARGET_ESP32S3)
// ============================================================================
//  Waveshare ESP32-S3-Touch-LCD-2.8 (2.8" IPS, ST7789)
// ============================================================================
#define USER_SETUP_INFO "Waveshare ESP32-S3-Touch-LCD-2.8"

#define ST7789_DRIVER
#define TFT_RGB_ORDER TFT_RGB     // if red and blue are swapped, change to TFT_BGR
// Colour inversion is set by the sketch (settings page: "Invert colours").

#define TFT_WIDTH  240
#define TFT_HEIGHT 320

#define TFT_MISO -1
#define TFT_MOSI 45
#define TFT_SCLK 40
#define TFT_CS   42
#define TFT_DC   41
#define TFT_RST  39
#define USE_HSPI_PORT             // avoids a start-up crash on the S3 with newer esp32 versions
// Backlight (IO5) is controlled by the sketch, so TFT_BL is not set here.

#define SPI_FREQUENCY       40000000
#define SPI_READ_FREQUENCY  20000000

#else
// ============================================================================
//  LCDwiki 2.8" ESP32-32E (E32R28T / E32R28T-1)
// ============================================================================
#define USER_SETUP_INFO "E32R28T 2.8in ESP32-32E"

// ---- Pick ONE driver -------------------------------------------------------
// Try them in this order until the picture fills the whole screen, sideways:
#define ILI9341_2_DRIVER      // 1st choice - most 2.8" ESP32-32E boards (TPM408-2.8 panel)
//#define ILI9341_DRIVER      // 2nd choice
//#define ST7789_DRIVER       // 3rd choice - E32R28T-1 boards with the ST7789 chip

// If colours look inverted (black shows as white), add ONE of these:
//#define TFT_INVERSION_ON
//#define TFT_INVERSION_OFF
// If red and blue are swapped:
//#define TFT_RGB_ORDER TFT_BGR

#define TFT_WIDTH  240
#define TFT_HEIGHT 320

// ---- Pins (screen on HSPI) -------------------------------------------------
#define TFT_MISO 12
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS   15
#define TFT_DC    2
#define TFT_RST  -1          // shared with ESP32 reset
#define USE_HSPI_PORT
// Backlight (IO21) is controlled by the sketch, so TFT_BL is not set here.

// ---- SPI speed ---------------------------------------------------------------
#define SPI_FREQUENCY       27000000   // 40000000 is faster but can cause streaks on some boards
#define SPI_READ_FREQUENCY  20000000
#endif

// ---- Fonts (both boards) -------------------------------------------------------
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT
