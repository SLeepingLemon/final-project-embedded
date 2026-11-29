# LPG Monitor: Child and Mother over ESP-NOW

The **child** (ESP32-S) reads the load cell and sends the weight to the **mother** (ESP32-WROOM-32) over ESP-NOW. The mother shows it on an LCD. Only the mother will ever join home WiFi.

> **Safety: do not put an LPG cylinder on the 10 kg load cell.**
> The load cell carries the gas, the steel cylinder and the platform. Our data contract's sample reading is already 20.2 kg. Too much weight can permanently damage the load cell or make the platform collapse.
> - Test with objects. Keep the **total load, including the platform, below 10 kg**. Taring hides the platform's weight, but the load cell still carries it.
> - Before using a real cylinder, switch to a stable platform rated well above the full load (for example, 4 x 50 kg sensors for a typical household cylinder). Then update `LOAD_CELL_MAX_KG` and calibrate again.
> - This system measures weight. It is **not** a gas leak detector.

## How it works

- **Pairing:** the mother's station MAC is saved in the child's code. It doesn't change when the WiFi changes.
- **The problem:** both boards must be on the same WiFi channel. When the mother joins a router, she has to use the router's channel.
- **The solution:** after 3 failed sends in a row, the child tries channels 1-13, with 3 probes on each. It keeps the channel with the most deliveries and saves it in flash (`Preferences`). If neighbouring channels tie, it picks the middle one, because a nearby channel can sometimes be heard too.
- **When the router is off:** the mother stays on the last known channel and tries WiFi for up to 10 seconds every minute. Constant scanning would keep interrupting ESP-NOW.
- **What "delivered" means:** the mother's radio acknowledged the packet. To confirm that her program processed it, check for the same `seq` in her log.

## 1. Install Arduino IDE and the ESP32 core

1. Install **Arduino IDE 2.x** from <https://www.arduino.cc/en/software>.
2. Open **File > Preferences** and add this to **Additional boards manager URLs**:
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
3. Open **Boards Manager** and search for **esp32 by Espressif Systems**.
   - For core 2.x, install **2.0.17**.
   - If you already have **4.0.0**, keep it. You don't need to downgrade.

   The code checks the version and uses the matching ESP-NOW callbacks. Use the same version on every team computer if you can.
4. Choose the board under **Tools > Board > esp32**:

| Module | Board setting |
|---|---|
| Mother: ESP32-WROOM-32 | **ESP32 Dev Module** |
| Child labelled ESP-32S or NodeMCU-32S | **ESP32 Dev Module** |
| Child labelled ESP32-S2 | **ESP32S2 Dev Module** |
| Child labelled ESP32-S3 | **ESP32S3 Dev Module** |

**Check the child's label first.** "ESP32-S" is not specific enough: ESP-32S uses the original ESP32 chip, but the S2 and S3 are different chips.

Use these upload settings, and leave the rest at their defaults:

| Setting | Value |
|---|---|
| Port | The COM port that appears when you plug in the board |
| Upload Speed | 921600 (use 115200 if uploading fails) |
| Serial Monitor | **115200 baud**, line ending **New Line** |

On an S2 or S3, if you're using the chip's own USB port and Serial Monitor is blank, set **USB CDC On Boot** to **Enabled** and upload again.

## 2. Install the libraries

Open **Library Manager** and install:

| Exact name | Author | Why |
|---|---|---|
| **HX711 Arduino Library** | Bogdan Necula, Andreas Motl | Reads the load cell amplifier |
| **LiquidCrystal I2C** | Frank de Brabander | Controls the LCD |
| **WiFiManager** (2.0.17) | tzapu | Runs the mother's WiFi setup hotspot and page |

Other libraries have similar names, so check the author. If `LiquidCrystal_I2C` 1.1.4 by Frank de Brabander is already installed, you can keep it. You may see a warning that the LCD library is made for `avr`. That warning alone doesn't stop the code from compiling.

`WiFi`, `esp_now`, `esp_wifi`, `Preferences` and `Wire` come with the ESP32 core.

## 3. Wiring

**Unplug the boards before changing any wires.**

### Child: HX711

| HX711 | Child |
|---|---|
| VCC | **3V3** (not 5V, so DT stays at a safe voltage) |
| GND | GND |
| DT / DOUT | GPIO16 |
| SCK | GPIO17 |

On some ESP-32S boards, GPIO16 and GPIO17 are labelled **RX2** and **TX2**. If your board doesn't have these pins or uses them for something else, choose other pins and update CONFIG.

| HX711 | Common 4-wire load cell colour |
|---|---|
| E+ | Red |
| E- | Black |
| A- | White |
| A+ | Green |

**Colours vary**, so check your load cell's datasheet. Fix one end of the cell firmly and put the load on the other end, in the direction of its arrow. Nothing else should touch the part that bends.

### Mother: 16x2 I2C LCD

ESP32 pins **can't safely take 5V**, but an LCD backpack running on 5V often puts 5V on SDA and SCL. Use a two-way I2C level shifter:

| LCD | Level shifter: 5V side | Level shifter: 3.3V side | Mother |
|---|---|---|---|
| SDA | HV1 | LV1 | GPIO21 |
| SCL | HV2 | LV2 | GPIO22 |
| VCC | HV | - | 5V / VIN |
| - | - | LV | 3V3 |
| GND | GND | GND | GND |

5V / VIN supplies 5V when the mother is powered by USB. If you use another power source, check this pin's voltage first. Connect all the grounds together.

Without a level shifter, power the LCD from **3V3**, never 5V. Some LCDs will look dim or won't work this way. Turn the small contrast screw on the back if the text isn't visible.

The LCD is optional. Without it, everything still appears in Serial Monitor.

### Mother: reset button and status LED

| Part | Connect to |
|---|---|
| Push button, one side | GPIO27 (**D27** on many boards) |
| Push button, other side | GND |
| Status LED | GPIO2, which is the built-in LED on many boards |

The button doesn't need a resistor. With a 4-leg button, use two **diagonally opposite** legs. Mount it where users can reach it without opening the case. No button yet? For testing, use a jumper wire to connect GPIO27 to **GND** (never to 3V3 or 5V).

| LED | Meaning |
|---|---|
| Fast blinking | The setup hotspot is open |
| Slow blinking | Not connected to WiFi; still trying |
| Always on | Connected to WiFi (this doesn't mean the internet is working) |

The LED may pause briefly while the mother scans or tests a WiFi connection.

## 4. Upload and run

1. **Get the mother's MAC.** Connect only the mother. Open `tools/mac_printer/mac_printer.ino`, upload it, and open Serial Monitor:

   ```text
   Mother station MAC: 24:6F:28:AA:BB:CC
   Paste this line into child.ino:
   const uint8_t MOTHER_MAC[6] = {0x24, 0x6F, 0x28, 0xAA, 0xBB, 0xCC};
   ```

   This MAC is only an example. Use the one from **your mother board**.
2. **Add it to the child.** In `child/child.ino`, replace the whole `MOTHER_MAC` line.
3. **Upload the mother.** Open `mother/mother.ino`, set a different `SETUP_PASSWORD` for each mother, and upload it. This replaces the MAC printer. You can test the child before setting up WiFi (section 5).
4. **Upload the child.** Connect the child, check its board and port, then upload `child/child.ino`. Check the port each time so you don't upload to the wrong board.
5. **Check both logs.** The numbers will differ. The weight won't be accurate until you calibrate it.

   Child, on its first run (a nearby channel may also receive some probes):

   ```text
   [SEARCH] Looking for the mother on channels 1-13...
   [SEARCH] Channel 1: 3/3 delivered
   [SEARCH] Channel 2: 0/3 delivered
   ...
   [SEARCH] Mother found. Using channel 1
   [SEND] ch=1 seq=2 weight=1.25 kg delivery=OK
   ```

   Mother:

   ```text
   [INFO] Channel: 1, saved WiFi: none
   [SETUP] Join the hotspot "LPG-Setup-7648" (password on the label)
   [RECV] ch=1 seq=2 weight=1.25 kg child_uptime=7200 ms
   ```

The LCD shows the weight and reading number. After 15 seconds without readings, it shows **NO CHILD SIGNAL**. If the child can't read the HX711, it shows **Scale error**.

To see both logs at once, use a separate serial monitor or computer for the second board.

## 5. Connect the mother to home WiFi

Users don't need to change any code or open the case. **The child never needs the WiFi password.**

**Before giving a mother to a household:** put her hotspot name and `SETUP_PASSWORD` on her label, and give each mother a different password. Keep both private, including in shared code and screenshots.

1. Turn on the mother. On first use, the LED blinks fast. The hotspot stays open until setup is finished.
2. On a phone, join **LPG-Setup-XXXX** using the password on the label. `XXXX` is the end of that mother's MAC. If the phone says there's no internet, stay connected.
3. The setup page should open by itself. If it doesn't, turn off mobile data and go to `http://192.168.4.1` (**not** https).
4. Tap **Configure WiFi**. Choose the home's **2.4 GHz** WiFi, enter its password and save.
5. Wait up to 30 seconds. The phone may leave the hotspot when the mother changes channel, so **check the LED instead of the page**:
   - **Always on:** the WiFi works and setup is done. The hotspot closes, and the mother reconnects by herself after a restart. If Serial Monitor shows `could not save`, she'll need to be set up again after a restart.
   - **Still blinking fast:** it didn't connect. Join the hotspot again and check the details. **Details that don't work aren't saved.**

**To change the WiFi:** with the mother already on, hold the reset button for 5 seconds, then release it. She erases her saved WiFi, restarts and opens the hotspot. The child's saved channel, tare and calibration aren't affected.

**If the router is off:** the mother keeps her saved WiFi and tries again about once a minute. **The hotspot stays closed.** If the WiFi name or password changes, use the reset button.

Readings may pause during setup while the mother scans, connects or changes channel. The child then finds her again by itself.

**Security:** the setup page uses HTTP, so the hotspot's WPA2 password protects the home WiFi password while it's being sent. Extra WiFiManager pages, such as firmware upload, are blocked. The home WiFi details are stored on the mother **without flash encryption**, so someone who has the board could read them. Reset the WiFi before giving the device away. A reset isn't a guaranteed secure erase, so use **Erase All Flash Before Sketch Upload** if you need to clear the whole chip.

## 6. Calibrate the load cell

You need an object with a known weight, such as 2 kg. **The object and platform together must stay below 10 kg.** Check that `LOAD_CELL_MAX_KG` matches the rating printed on the load cell.

Set the MAC and upload the child first. Calibration doesn't need the mother to be on, but commands may respond a few seconds late while the child searches for her.

1. Put the **empty** platform in its final position and wait about a minute for it to settle.
2. In the child's Serial Monitor, send `t`. Wait for `Tare saved`.
3. Place the known weight on the platform and wait for it to settle.
4. Send `c` followed by the weight in kg. For 2 kg, send `c2.0`.
5. Copy the printed `CALIBRATION_FACTOR` line into CONFIG and upload again. A negative number is fine: it means the signal direction is reversed. If it's close to 0, check the wiring and make sure the weight is on the platform.
6. Check the result with a **different** known weight. If it's wrong, repeat these steps.

The calibration formula is:

```text
factor = (reading with weight - empty reading) / known weight in kg
weight = (current reading - empty reading) / factor
```

The tare is saved in flash, so restarting the child with something on the scale **doesn't reset the weight to zero**. Only send `t` when the platform is empty. If you change the load cell, HX711 or platform, tare and calibrate again. A normal upload keeps the saved values. **Erase All Flash Before Sketch Upload** deletes the saved tare and channel.

## 7. Test plan

For tests 2-5, use a 2.4 GHz router whose channel you can change. Set it to a **fixed channel**, not Auto. A test router is best because changing the channel briefly disconnects everyone.

| # | Do this | Expected result |
|---|---|---|
| 1 | **Normal link:** turn on both boards before setting up WiFi | The child shows `delivery=OK`, and the mother shows matching `seq` values |
| 2 | **Mother joins WiFi:** set the router to channel 6, then set up WiFi on a phone (section 5) | The LED stays on and the mother shows `channel 6`. The child finds her, and readings start again. |
| 3 | **Router changes channel:** set the router to channel 1 and wait for the link to recover. Then change it to 11 without touching either board. | The mother reconnects on channel 11, and the child finds her by itself. |
| 4 | **Restart the child** by unplugging it and plugging it back in | It tries the saved channel first. The mother shows `The child restarted`, and the saved tare is still used. |
| 5 | **Restart the mother** by unplugging her and plugging her back in | She rejoins WiFi. If 3 sends in a row fail while she's off, the child searches until it finds her again. |
| 6 | **Child stops sending:** unplug the child for at least 20 seconds, then plug it back in | The mother's log shows `no readings for 15 seconds`, then readings return. If there's an LCD, it shows `NO CHILD SIGNAL` until they do. |
| 7 | **Wrong password:** reset the WiFi, then enter the wrong password on the setup page. Restart the mother. | She shows `Could not connect`, and the hotspot stays open. After the restart, she shows `saved WiFi: none` and opens the hotspot again. |
| 8 | **Router off:** with the WiFi saved, turn off the router for 3 minutes, then turn it back on | The hotspot stays closed. The mother keeps getting readings, with possible short gaps, then reconnects. |
| 9 | **Reset button:** tap it, then hold it for 5 seconds | Tapping it doesn't reset anything. Holding it erases the saved WiFi and opens the hotspot. |
| 10 | **Blocked pages:** while on the hotspot, open `http://192.168.4.1/update` and `http://192.168.4.1/erase` | Both show `Not found` |

**How long it takes:** once the mother is on a stable channel, the child usually needs 3 failed sends (about 9 seconds) plus the search. If the mother's first WiFi attempt fails, she tries again about a minute after that attempt began. Allow **2-3 minutes after the router is back on** before marking a test as failed. `NO CHILD SIGNAL` may appear while they reconnect.

**Why we test 1 to 11:** nearby channels overlap, so a small change such as 6 to 7 may not trigger a search.

Record the old channel, new channel, reconnection time, and the `seq` values before and after. Readings that fail to send are not stored or sent again later.

**Never share or commit the real `SETUP_PASSWORD`**, and hide it and your WiFi name in screenshots.

## 8. Troubleshooting

| Problem | What to do |
|---|---|
| Upload stops at `Connecting...` | Hold **BOOT**, click Upload, and release it when writing starts. If it still fails, close other serial monitors, check the port, set the speed to 115200, and use a USB **data** cable. |
| `Set MOTHER_MAC` keeps appearing | Paste the line from `mac_printer.ino` into `child.ino`, then upload the child again. |
| Every channel shows `0/3` | Check that the mother is on and running `mother.ino`. Compare `MOTHER_MAC` with the **Station MAC** in her startup log. Don't use `softAPmacAddress()`: that's the access point MAC, which is different. Use the new MAC if you replace the mother board. |
| The child shows `OK`, but the mother shows no readings | `OK` only confirms that her radio received the packet. Make sure `mother.ino` is running and that `LpgPacket` is the same in both files. |
| You can't see the `LPG-Setup-XXXX` hotspot | Check for fast blinking. If the LED is always on or blinking slowly, WiFi is already saved, so hold the reset button for 5 seconds. Also check Serial Monitor for errors. |
| The setup page doesn't open | Stay on the hotspot, turn off mobile data and any VPN, then go to `http://192.168.4.1`. |
| The hotspot password doesn't work | Use the mother's `SETUP_PASSWORD`, **not** the home WiFi password. Forget the hotspot on the phone, then join it again. |
| The phone leaves the hotspot after you save | This can happen when the mother changes channel. Check the LED. If it's still blinking fast after 30 seconds, join the hotspot again. |
| The reset button does nothing | Check that it connects GPIO27 to GND. Let go of it once after the mother starts, then hold it for 5 seconds. |
| The WiFi resets by itself | Check for a stuck button or a short between GPIO27 and GND. |
| `WiFiManager.h: No such file or directory` | Install **WiFiManager** by **tzapu** from Library Manager. |
| Arduino IDE says `out of memory` | Close other apps and compile again. Your computer ran out of memory, not the ESP32. |
| The mother can't join WiFi | Check the name and password. These boards only use **2.4 GHz**, so 5 GHz networks won't appear on the page. Turn on the router's 2.4 GHz band, or give it a separate name. If the router uses only WPA3, try WPA2 or WPA2/WPA3 mode. WiFi with a login page won't work. |
| Channel 12 or 13 doesn't work | Your router or country may not allow it. Use a channel from 1-11. Both sketches turn on channels 1-13, so **check your local rules before using 12 or 13**. If they aren't allowed, change the upper limit from 13 to 11: `LAST_CHANNEL` in `child.ino` and `country.nchan` in `mother.ino`. |
| `invalid conversion` error on an ESP-NOW callback | The callback doesn't match the core version. Keep the full `#if / #else / #endif` blocks. The receive callback changed in **core 3.x**. The send callback changed in newer cores based on **ESP-IDF 5.5+**. Examples written only for 2.x often fail on newer cores. |
| `HX711 not responding` or `Scale error` | Check VCC, GND, DT and SCK, and make sure the pins match CONFIG. |
| The weight is stuck, jumps around or drifts | Check the load cell wires and how it's mounted, and make sure nothing touches the part that bends. Let it settle, then tare and calibrate again. |
| `OVER THE LIMIT` | **Remove the load immediately.** If there was little or no load, check the wiring, tare and calibration. This warning relies on calibration and doesn't count the tared platform, so **it isn't a safety device**. |
| `[LCD] Not found` | Check the wiring, then restart the mother. She finds the LCD's address by herself, and readings still appear in Serial Monitor without an LCD. |
| The LCD lights up but shows no text | Turn the contrast screw on the back. |

## Later phases (not built yet)

The comment marked `LATER` in `mother.ino` shows where to add this:

- **Firebase:** `handleReading()` queues the upload to `/devices/<mother-MAC>/`. Don't upload from the ESP-NOW callback. Skip `NAN` weights, because they mean the scale couldn't be read.
