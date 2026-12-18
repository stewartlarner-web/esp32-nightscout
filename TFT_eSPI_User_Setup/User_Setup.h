// TFT_eSPI setup for the LCDwiki 2.8" ESP32-32E display (E32R28T / E32R28T-1)
// Copy this file over:  Documents/Arduino/libraries/TFT_eSPI/User_Setup.h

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

// ---- Fonts -----------------------------------------------------------------
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT

// ---- SPI speed ---------------------------------------------------------------
#define SPI_FREQUENCY       27000000   // 40000000 is faster but can cause streaks on some boards
#define SPI_READ_FREQUENCY  20000000
