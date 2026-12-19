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

## 5. First-time setup
Either **tap the screen** to choose your Wi-Fi on the monitor itself (you'll be asked to tap three crosses once, to calibrate the touch screen), or join the **Nightscout-Monitor** Wi-Fi on your phone and fill in the page that opens (or go to 192.168.4.1).
After choosing Wi-Fi on the screen, open the address it shows (http://...) in a browser to enter your Nightscout details.

**Hold the screen for 3 seconds** any time for the setup menu: choose Wi-Fi on the screen, Wi-Fi setup with your phone, or recalibrate touch.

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
