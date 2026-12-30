# Installing with the Arduino IDE

## 1. ESP32 board support (skip if already installed)
File → Preferences → Additional boards manager URLs:
`https://espressif.github.io/arduino-esp32/package_esp32_index.json`
Then Tools → Board → Boards Manager → search **esp32** → install **esp32 by Espressif Systems**.

## 2. Libraries
Sketch → Include Library → Manage Libraries, install:
- **TFT_eSPI** by Bodmer
- **XPT2046_Touchscreen** by Paul Stoffregen
- **ArduinoJson** by Benoit Blanchon (version 7)
- **WiFiManager** by tzapu
- **WireGuard-ESP32** by Kenta Ida (for remote access - if you don't want it, set `ENABLE_WIREGUARD 0` in config.h)

## 3. Set up TFT_eSPI for this screen
Copy `TFT_eSPI_User_Setup/User_Setup.h` over the one in
`Documents/Arduino/libraries/TFT_eSPI/User_Setup.h` (replace it).

If you already set TFT_eSPI up for this board last time and the LCDwiki demos worked, you can skip this step.

The file uses the `ILI9341_2_DRIVER` setting, which suits most of these boards. If the picture doesn't fill the screen sideways, try the next driver listed in the file (put `//` in front of the active one and remove it from the next).

## Waveshare ESP32-S3-Touch-LCD-2.8
The same download also runs on the Waveshare ESP32-S3 2.8" board (IPS screen, capacitive touch). Steps 1 to 3 are the same; the supplied `User_Setup.h` covers both boards, so copy it again if you set up TFT_eSPI before 1.0.5. Then in the Tools menu:
- Board: **ESP32S3 Dev Module**
- USB CDC On Boot: **Enabled** (so the serial monitor works over the USB-C port)
- Flash Size: **16MB (128Mb)**
- PSRAM: **OPI PSRAM**
- Partition Scheme: **Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)**
- Upload Mode and USB Mode: leave as they are
- Port: the board's COM port. If uploading doesn't start, hold the **BOOT** button while plugging the USB cable in, then try again.

Use esp32 version **2.0.17** here too. XPT2046_Touchscreen isn't needed for this board, but it does no harm installed.
The board has no RGB LED, so alarms show on screen and sound through its speaker. When you build the binary for a firmware update, keep the board set to ESP32S3 Dev Module: the settings page refuses a file built for the other board.

## 4. Open and upload
1. Copy the `NightscoutMonitor` folder into `Documents/Arduino/`.
2. Open `NightscoutMonitor/NightscoutMonitor.ino`.
3. Tools menu:
   - Board: **ESP32 Dev Module**
   - Partition Scheme: **Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)** - this allows firmware updates from the settings page
   - Port: the board's COM port
4. Click **Upload**.

ESP32 board version: if you get compile errors from the WireGuard library or the screen stays blank, install **esp32 version 2.0.17** in Boards Manager - both libraries are known to work with it.

## Firmware updates without USB
Sketch → Export Compiled Binary. In the sketch folder a `build` folder appears with a file ending `.ino.bin`. Upload that on the settings page under *Firmware update*. (The first upload after changing the partition scheme has to be by USB.)

## Remote access
See **MIKROTIK-WIREGUARD.md**.

## MQTT status messages
The monitor can send its status (muted, uptime, alarm, reading, Wi-Fi and so on) to an MQTT broker. No extra library is needed. See **MQTT.md**. If you allow it there, you can also restart the monitor, change its settings and update its firmware through the broker, without a VPN.

## One page for several monitors
The `dashboard` folder is a small web page that shows every monitor's state from MQTT, and changes their settings and updates their firmware from one place. It runs on a home web server with PHP, not on the monitor. See **dashboard/README.md**.

## 5. First-time setup
Either **tap the screen** to choose your Wi-Fi on the monitor itself (you'll be asked to tap three crosses once, to calibrate the touch screen), or join the **Nightscout-Monitor** Wi-Fi on your phone and fill in the page that opens (or go to 192.168.4.1).
After choosing Wi-Fi on the screen, open the address it shows (http://...) in a browser to enter your Nightscout details.

**Hold the screen for 3 seconds** any time for the setup menu: choose Wi-Fi on the screen, Wi-Fi setup with your phone, or recalibrate touch.

## Turning the alarm sound off and on
Tap the **speaker button** next to the clock. It turns red with a cross while the sound is off; tap it again to turn the sound back on. It stays off until you do, even after a power cut, and alarms still show on the screen.
If an alarm is sounding, tap anywhere to snooze it. That quietens only that alarm for a while and leaves the sound on for the next one. At night, the first tap only wakes the screen.
If the button doesn't respond where you tap, hold the screen for 3 seconds and choose **Calibrate**.

## Changing settings later
Once it's on your Wi-Fi, open **http://nightscout.local** (or the address shown on the Info screen - tap the screen twice) in any browser on the same network.
You can change the Nightscout site, token, units, alarm levels, sound, night dimming hours, brightness and flip the screen. There's also a test-sound button and a "Forget Wi-Fi" button.
Holding the screen for 3 seconds still opens the Wi-Fi setup hotspot, for moving it to a different network.
Note: anyone on your home network can open this page.

## White lines / gap at the edge of the screen
That means TFT_eSPI isn't using the setup for this screen. Copy `TFT_eSPI_User_Setup/User_Setup.h` over `Documents/Arduino/libraries/TFT_eSPI/User_Setup.h`, and check `User_Setup_Select.h` in the same folder has only `#include <User_Setup.h>` active (every other `#include <User_Setups/...>` line starts with `//`).
The sketch now refuses to compile if the screen size or pins are wrong, and tells you why.
If only part of the screen is used and the rest is noise, the driver is wrong: try the next one listed in User_Setup.h. The Info screen shows which driver is in use.

## Which version is on the board?
It's shown at the bottom of the screen while the monitor starts up. Or tap the screen twice for the Info screen: the firmware version is on the *Sound* line. The settings page shows it under *Firmware update*. Changes in each version are listed in `CHANGELOG.md`.
