# LPG Monitor: Child and Mother over ESP-NOW

The **child** (ESP32-S) reads the load cell, an MQ-135 gas module and an ADXL345 tilt sensor, and sends them to the **mother** (ESP32-WROOM-32) over ESP-NOW. The mother shows the days of gas left and the net weight on an LCD, and sends the readings to the web app over MQTT. Only the mother will ever join home WiFi.

> **Safety: do not put an LPG cylinder on the 10 kg load cell.**
> The load cell carries the gas, the steel cylinder and the platform. Our data contract's sample reading is already 20.2 kg. Too much weight can permanently damage the load cell or make the platform collapse.
> - Test with objects. Keep the **total load, including the platform, below 10 kg**. Taring hides the platform's weight, but the load cell still carries it.
> - Before using a real cylinder, switch to a stable platform rated well above the full load (for example, 4 x 50 kg sensors for a typical household cylinder). Then update `LOAD_CELL_MAX_KG` and calibrate again.
> - **The gas alarm is not a certified LPG detector.** The MQ-135 is an air-quality sensor, and it reacts only weakly to LPG (propane and butane). Keep a proper LPG alarm near the cylinder. For a project that detects LPG leaks, use an MQ-2, MQ-5 or MQ-6 instead.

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
| **MQTT** (2.6.0) | Joel Gaehwiler | Publishes the mother's readings to HiveMQ Cloud |
| **ArduinoJson** (7.x) | Benoit Blanchon | Builds the mother's MQTT messages |

Other libraries have similar names, so check the author. If `LiquidCrystal_I2C` 1.1.4 by Frank de Brabander is already installed, you can keep it. You may see a warning that the LCD library is made for `avr`. That warning alone doesn't stop the code from compiling. ArduinoJson must be version 7: version 6 doesn't compile with this code.

`WiFi`, `WiFiClientSecure`, `esp_now`, `esp_wifi`, `Preferences` and `Wire` come with the ESP32 core. The child reads the ADXL345 directly, so it doesn't need another library.

## 3. Wiring

**Unplug the boards before changing any wires.**

### Child: HX711

| HX711 | Child |
|---|---|
| VCC | **3V3** (not 5V, so DT stays at a safe voltage) |
| GND | GND |
| DT / DOUT | GPIO32 (**D32** on many boards) |
| SCK | GPIO33 (**D33** on many boards) |

If your HX711 board has both **VCC** and **VDD** pins, connect both to 3V3. To use other pins, update `HX711_DT_PIN` and `HX711_SCK_PIN` in CONFIG. Don't use GPIO34-39 for DT: they have no internal pull-up.

| HX711 | Common 4-wire load cell colour |
|---|---|
| E+ | Red |
| E- | Black |
| A- | White |
| A+ | Green |

**Colours vary**, so check your load cell's datasheet. Fix one end of the cell firmly and put the load on the other end, in the direction of its arrow. Nothing else should touch the part that bends.

### Child: ADXL345 tilt sensor

| ADXL345 | Child |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SDA | GPIO21 |
| SCL | GPIO22 |
| CS | 3V3 (selects I2C) |
| SDO | GND (sets the address to `0x53`) |

Fix the sensor firmly to the cylinder or its holder, so it tilts with the cylinder. It can face any direction, because you save the upright position after mounting it (section 7).

### Child: MQ-135 gas module

| MQ-135 module | Connect to |
|---|---|
| VCC | 5V from the separate power module |
| GND | GND of the power module **and** a GND pin on the child |
| DO | GPIO34 |
| AO | Not connected |

**Connect the grounds together**, or GPIO34 can't read DO reliably.

**Check DO's voltage before connecting it to GPIO34.** Many modules pull DO up to their own VCC, so a module on 5V can put 4-5V on GPIO34 and damage the ESP32. With the module on and no gas, measure from DO to GND:
- **3.3V or less:** connect it directly.
- **More than 3.3V:** don't connect it directly. Use one of these:
  - **Level shifter:** a spare channel of a two-way level shifter, like the one for the mother's LCD. Connect HV to the module's 5V and LV to the child's 3V3. DO goes to the HV side and GPIO34 to the LV side.
  - **Two resistors:** 10 kΩ between DO and GPIO34, and 20 kΩ between GPIO34 and GND.

  Then check that GPIO34 reads **between 2.5V and 3.3V** with no gas. Above 3.3V isn't safe. Below about 2.5V, the ESP32 may not read it reliably.

GPIO34 can only be used as an input, and it has no pull-up resistor. The module drives DO itself, so that's fine.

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

### Mother: reset button, LEDs and buzzer

| Part | Connect to |
|---|---|
| Push button, one side | GPIO27 (**D27** on many boards) |
| Push button, other side | GND |
| Alarm LED, long leg (+) | GPIO25, through a 220-330 Ω resistor |
| Alarm LED, short leg (-) | GND |
| Active buzzer, + or I/O | GPIO19 |
| Active buzzer, - | GND (a 3-pin module's VCC goes to 3V3) |
| Status LED | GPIO2, which is the built-in LED on many boards |

The button doesn't need a resistor. With a 4-leg button, use two **diagonally opposite** legs. Mount it where users can reach it without opening the case. No button yet? For testing, use a jumper wire to connect GPIO27 to **GND** (never to 3V3 or 5V).

**Buzzer:** a 3-pin buzzer module has its own transistor, so it's safe on GPIO19. A bare 2-pin buzzer may draw more current than an ESP32 pin should supply (about 20 mA), so check its rating or drive it through a transistor. The mother gives a short beep at startup. If yours stays on instead and goes quiet during alarms, it's a "low-level trigger" module: set `BUZZER_ACTIVE_HIGH` to `false`.

**The alarm LED (GPIO25)** flashes in time with the buzzer during an alarm (section 7), and is off when there's no alarm.

**The status LED (GPIO2)** shows the WiFi status:

| Status LED | Meaning |
|---|---|
| Fast blinking | The setup hotspot is open |
| Slow blinking | Not connected to WiFi; still trying |
| Always on | Connected to WiFi (this doesn't mean the internet is working) |

The LEDs may pause briefly while the mother scans or tests a WiFi connection.

**The reset button:** tap it to silence the buzzer for 5 minutes. Hold it for 5 seconds, then let go, to reset the WiFi. Hold it for 15 seconds to reset everything, including the hotspot name, password and device ID (section 5).

## 4. Upload and run

1. **Get the mother's MAC.** Connect only the mother. Open `tools/mac_printer/mac_printer.ino`, upload it, and open Serial Monitor:

   ```text
   Mother station MAC: 24:6F:28:AA:BB:CC
   Paste this line into child.ino:
   const uint8_t MOTHER_MAC[6] = {0x24, 0x6F, 0x28, 0xAA, 0xBB, 0xCC};
   ```

   This MAC is only an example. Use the one from **your mother board**.
2. **Add it to the child.** In `child/child.ino`, replace the whole `MOTHER_MAC` line.
3. **Upload the mother.** Copy `mother/secrets.example.h` to `mother/secrets.h` and fill in your HiveMQ Cloud host, username and password. Never commit `secrets.h`. Open `mother/mother.ino` and upload it. Every mother starts with the same default hotspot name, password and device ID. The setup page requires a new device ID (section 5). This replaces the MAC printer. You can test the child before setting up WiFi (section 5).
4. **Upload the child.** Connect the child, check its board and port, then upload `child/child.ino`. Check the port each time so you don't upload to the wrong board.
5. **Check both logs.** The numbers will differ. The weight won't be accurate until you calibrate it.

   Child, on its first run (a nearby channel may also receive some probes):

   ```text
   [GAS] Warming up for 60 seconds
   [TILT] ADXL345 found
   [TILT] Upright not saved. Stand the cylinder upright, then send: u
   [SEARCH] Looking for the mother on channels 1-13...
   [SEARCH] Channel 1: 3/3 delivered
   [SEARCH] Channel 2: 0/3 delivered
   ...
   [SEARCH] Mother found. Using channel 1
   [SEND] ch=1 seq=2 weight=1.25 kg gas=warming up tilt=upright not saved delivery=OK
   ```

   Mother:

   ```text
   [INFO] Channel: 1, saved WiFi: none
   [SETUP] Join the hotspot "LPG-Connectivity", password lpg-default-2026
   [RECV] ch=1 seq=2 weight=1.250 kg gas=warming up tilt=upright not saved child_uptime=7200 ms
   ```

The LCD shows the days of gas left on line 1. Line 2 switches every 2 seconds between the net weight, the child link and the mother's cloud connection:

```text
+----------------+        +----------------+        +----------------+
|  15 days left  |        |  15 days left  |        |  15 days left  |
|NET WEIGHT: 250g|  then  |Child: Connected|  then  |WiFi: Online    |
+----------------+        +----------------+        +----------------+
```

- **Net weight** is the gas alone, in whole grams. The child is tared with the empty cylinder on, so the cylinder's own 38 g isn't counted (section 6).
- **Days left** = net weight ÷ `FULL_LPG_G` (500 g) × `FULL_DAYS` (30), rounded down. A full 500 g lasts 30 days, so each day is about 16.7 g: 250 g shows 15 days. It never shows more than 30. It's an estimate, not measured usage.
- **`Child:Disconnect`** appears after 15 seconds without readings. The days and net weight then stay at the last weight the child sent.
- **`WiFi: Online`** means the readings can reach the web app: she's on the home WiFi **and** connected to HiveMQ Cloud. Otherwise it shows `WiFi: Offline`.
- **During a gas or tilt alarm,** every other turn of line 2 shows the alarm: `GAS LEAK!`, weight, `GAS LEAK!`, child, `GAS LEAK!`, WiFi.
- **Line 1 shows a message instead** if the child can't read the HX711 (**Scale error**), the cylinder is lifted off (**No cylinder**), or nothing has arrived since startup (**No reading yet**). The net weight then shows `NET WEIGHT:  --`.

Sensor notes such as `gas=warming up` or `tilt=upright not saved` appear only in Serial Monitor.

**Always upload both sketches after changing the data they send.** An old mother ignores the new child's packets. A new mother logs `Ignored a 12-byte packet` if the child still runs the old code.

To see both logs at once, use a separate serial monitor or computer for the second board.

## 5. Connect the mother to home WiFi

Users don't need to change any code or open the case. **The child never needs the WiFi password.**

Every mother starts with these defaults, set in CONFIG:

| Setting | Default | Rules |
|---|---|---|
| Hotspot name | `LPG-Connectivity` | 1-16 letters, numbers, spaces, `-`, `_` or `.` (fits on the LCD) |
| Hotspot password | `lpg-default-2026` | 8-63 characters. This is **not** the home WiFi password. |
| Device ID | `device-setup-001` | 1-32 letters, numbers, `-` or `_`. The web app knows the mother by this. **Must be changed:** the setup page won't save with the default. |

The defaults are in the shared code, so anyone can find them. Changing the hotspot name and password is recommended. **Give each mother a different device ID.** Two mothers with the same ID mix up their readings in the web app and keep disconnecting each other from HiveMQ Cloud. The page refuses the default ID, but it can't tell whether another mother already uses the ID you type, so keep a list of the IDs you've given out.

> **Romeo's data contract** (`mqtt-firestore-contract.md` in LPG-MQTT-Consumer) still says the device ID is `lpg-` + the mother's MAC. Update it to match, and make sure HiveMQ Cloud lets the mothers' login publish under any device ID.

1. Turn on the mother. On first use, the LED blinks fast. The hotspot stays open until setup is finished.
2. On a phone, join **LPG-Connectivity** with the password `lpg-default-2026`, or the name and password set on her setup page. If the phone says there's no internet, stay connected.
3. The setup page should open by itself. If it doesn't, turn off mobile data and go to `http://192.168.4.1` (**not** https).
4. Tap **Configure WiFi**. Choose the home's **2.4 GHz** WiFi and enter its password.
5. Under **Device settings**, enter the mother's own device ID. While she still has the default ID, this section is open and a red note asks for it, and **Save won't work until you change it**. You can also change the hotspot name and password here. A grey note recommends it while they're still the defaults, but it's optional. The fields are filled in with the current values. Leave the hotspot password blank to keep it. On later visits, once the ID has been changed, the section is folded: tap **Device settings** to open it.
6. Tap **Save** and wait up to 30 seconds. The phone may leave the hotspot when the mother changes channel, so **check the LED instead of the page**:
   - **Always on:** the WiFi works and setup is done. The hotspot closes, and the mother reconnects by herself after a restart. If Serial Monitor shows `could not save`, she'll need to be set up again after a restart.
   - **Still blinking fast:** it didn't connect. Join the hotspot again and check the details. **Details that don't work aren't saved**, and neither are the Device settings sent with them.

**After saving the Device settings:** a new hotspot name and password take effect the next time the hotspot opens. A new device ID takes effect straight away, so **link the mother again in the web app** under her new ID. Her Serial Monitor shows each change, but never the password.

**To change the WiFi:** with the mother already on, hold the reset button for 5 seconds. When the LCD shows `Release: WiFi`, let go. She erases her saved WiFi, restarts and opens the hotspot with her current name and password. The Device settings, and the child's saved channel, tare, calibration and upright position, aren't affected.

**If the hotspot password is forgotten:** hold the reset button for 15 seconds, past the `Release: WiFi` prompt, until the LCD shows `Reset all`. She erases her saved WiFi, puts the hotspot name, password and device ID back to the defaults, and opens the `LPG-Connectivity` hotspot. The setup page then asks for a device ID again: enter the same one as before, so the web app keeps her readings together. Uploading the code again does **not** reset them, because saved settings survive an upload.

**A mother updated from older code** keeps her saved WiFi, so the hotspot doesn't open, and her device ID becomes `device-setup-001`. Her Serial Monitor shows `WARNING: still using the default device ID`. Hold the reset button for 5 seconds, let go, and set her own ID on the setup page.

**If the router is off:** the mother keeps her saved WiFi and tries again about once a minute. **The hotspot stays closed.** If the WiFi name or password changes, use the reset button.

Readings may pause during setup while the mother scans, connects or changes channel. The child then finds her again by itself.

**The setup page's look** (red and white, the gas tank logo, the title **LPG Monitoring System** and the steps on the first page) is in `SETUP_PAGE_STYLE` and `SETUP_PAGE_INTRO`, at the end of `mother.ino`. **Keep them at the end:** Arduino's automatic function declarations get lost inside these raw strings, so a function placed after them fails with `was not declared in this scope`. WiFiManager builds the pages, and these only restyle them. The phone has no internet while it's on the hotspot, so keep everything inside them: online fonts, images and CSS frameworks won't load. Keep them small, because the mother is near her memory limit.

**Security:** the setup page uses HTTP, so the hotspot's WPA2 password protects the home WiFi password while it's being sent. While the default `lpg-default-2026` is in use, anyone who knows it can join the hotspot whenever it's open, so change it on the setup page. Extra WiFiManager pages, such as firmware upload, are blocked. The home WiFi details and the Device settings are stored on the mother **without flash encryption**, so someone who has the board could read them. Hold the reset button for 15 seconds before giving the device away. A reset isn't a guaranteed secure erase, so use **Erase All Flash Before Sketch Upload** if you need to clear the whole chip.

## 6. Calibrate the load cell

You need an object with a known weight, such as 2 kg. **The object and platform together must stay below 10 kg.** Check that `LOAD_CELL_MAX_KG` matches the rating printed on the load cell.

Set the MAC and upload the child first. Calibration doesn't need the mother to be on, but commands may respond a few seconds late while the child searches for her.

1. Put the platform in its final position with the **empty cylinder** on it, and wait about a minute for it to settle. The weight is then the gas alone, which the mother's LPG levels need (section 7).
2. In the child's Serial Monitor, send `t`. Wait for `Tare saved`.
3. Place the known weight on the platform and wait for it to settle.
4. Send `c` followed by the weight in kg. For 2 kg, send `c2.0`. For the 500 g miniature, a weight close to 500 g gives the best accuracy: for 500 g, send `c0.5`.
5. Copy the printed `CALIBRATION_FACTOR` line into CONFIG and upload again. A negative number is fine: it means the signal direction is reversed. If it's close to 0, check the wiring and make sure the weight is on the platform.
6. Check the result with a **different** known weight. If it's wrong, repeat these steps.

The calibration formula is:

```text
factor = (reading with weight - empty reading) / known weight in kg
weight = (current reading - empty reading) / factor
```

The tare is saved in flash, so restarting the child with something on the scale **doesn't reset the weight to zero**. Only send `t` with the empty cylinder on the platform. If you change the load cell, HX711 or platform, tare and calibrate again. A normal upload keeps the saved values. **Erase All Flash Before Sketch Upload** deletes the saved tare, channel and upright position.

## 7. Alarms

The child checks for gas and tilt. The mother sounds the buzzer, flashes the alarm LED and shows the alarm on the LCD. She also works out the LPG level for the web app, but she doesn't beep for it.

The gas and tilt alarms start or end only after their condition lasts **2 seconds** (`ALARM_CONFIRM_MS`), so a bump or a short blip doesn't count. When either alarm starts or ends, the child sends straight away instead of waiting for the next reading.

### Tilt

1. Mount the ADXL345 (section 3), then stand the cylinder or test object **upright and still**.
2. In the child's Serial Monitor, send `u`. Wait for `Upright position saved`.
3. Tilt it more than 15° and hold it there. After 2 seconds, the child shows `[TILT] ALARM`.
4. Stand it back up. Once it's been within 10° of upright for 2 seconds, the alarm clears. The 5° gap stops the alarm switching on and off near the limit.

The upright position is saved in flash like the tare. Send `u` again if you move or remount the sensor. To change the limit, edit `TILT_ALARM_DEG` in CONFIG.

### Gas

1. Turn on the child. For the first 60 seconds it shows `gas=warming up` and ignores the module while its heater warms up (`GAS_WARMUP_MS`). **A brand-new MQ-135 needs to run for 24-48 hours** before its readings settle, so do that before you set the level.
2. In clean air, turn the blue screw on the module until its **DO LED** just turns off. Turning it the other way makes the sensor more sensitive.
3. To test, turn the screw until the DO LED turns on. After 2 seconds, the child shows `[GAS] ALARM` and the mother shows `[ALARM] GAS LEAK!`. Then turn it back.

The level is set only by the screw. The code just reads whether DO says "gas". If the child shows `gas=ALARM` while the DO LED is off, your module works the other way round: set `GAS_ACTIVE_LOW` to `false` in CONFIG.

### LPG level (mother)

Tare the child with the **empty cylinder** (38 g) on the platform (section 6), so the weight it sends is the gas left: the net weight. Set these in the mother's CONFIG:

| Level | Starts at | Ends at |
|---|---|---|
| Full (`FULL_LPG_G`) | 500 g (30 days) | - |
| Low (`LOW_LPG_G`) | 10 g or less | 35 g or more |
| Critical (`CRITICAL_LPG_G`) | 5 g or less | 30 g or more (then it's low) |

Each level ends 25 g above where it starts, so a reading that wobbles around a limit doesn't switch it on and off. The level isn't updated while the cylinder is tilted or the scale shows an error, because the weight is wrong then. Below -20 g (`NO_CYLINDER_G`), the cylinder has been lifted off: the LCD shows **No cylinder**, and it doesn't count as empty.

Every MQTT reading carries the current level as `weight.level`: `normal`, `low` or `critical`. The web app shows it. **The mother doesn't beep or flash for a low or critical level**: her LCD shows the days left instead, and the level appears in her Serial Monitor as `[LPG] LOW` or `[LPG] CRITICAL`.

### How the mother warns

Only the most serious alarm sounds. When it ends, the other one takes over.

| Alarm | Buzzer and alarm LED (GPIO25) | LCD line 2 |
|---|---|---|
| 1. Gas | Fast beeping, nonstop | `GAS LEAK!` |
| 2. Tilt | Beep-beep, every second | `TILTED!` |

- **Tap the reset button** (less than 1 second) to silence the buzzer for 5 minutes. The LED and LCD keep showing the alarm. If a different alarm starts, it sounds straight away. If the same alarm is still there after 5 minutes, it beeps again. Holding the button for 1-5 seconds and then letting go does nothing.
- **If the child stops sending,** the LCD shows **Child:Disconnect**, and the last alarms keep going, so a gas leak isn't hidden by a lost signal. There's no extra beep for a lost signal.

To change a pattern, edit `PATTERNS` in `mother.ino`.

## 8. Test plan

For tests 2-5, use a 2.4 GHz router whose channel you can change. Set it to a **fixed channel**, not Auto. A test router is best because changing the channel briefly disconnects everyone.

| # | Do this | Expected result |
|---|---|---|
| 1 | **Normal link:** turn on both boards before setting up WiFi | The child shows `delivery=OK`, and the mother shows matching `seq` values |
| 2 | **Mother joins WiFi:** set the router to channel 6, then set up WiFi on a phone (section 5) | The LED stays on and the mother shows `channel 6`. The child finds her, and readings start again. |
| 3 | **Router changes channel:** set the router to channel 1 and wait for the link to recover. Then change it to 11 without touching either board. | The mother reconnects on channel 11, and the child finds her by itself. |
| 4 | **Restart the child** by unplugging it and plugging it back in | It tries the saved channel first. The mother shows `The child restarted`, and the saved tare is still used. |
| 5 | **Restart the mother** by unplugging her and plugging her back in | She rejoins WiFi. If 3 sends in a row fail while she's off, the child searches until it finds her again. |
| 6 | **Child stops sending:** unplug the child for at least 20 seconds, then plug it back in | The mother's log shows `no readings for 15 seconds`, then readings return. If there's an LCD, it shows `Child:Disconnect` until they do. |
| 7 | **Wrong password:** reset the WiFi, then enter the wrong password on the setup page. Restart the mother. | She shows `Could not connect`, and the hotspot stays open. After the restart, she shows `saved WiFi: none` and opens the hotspot again. |
| 8 | **Router off:** with the WiFi saved, turn off the router for 3 minutes, then turn it back on | The hotspot stays closed. The mother keeps getting readings, with possible short gaps, then reconnects. |
| 9 | **Reset button:** with no alarm, tap it. Then hold it for 5 seconds and let go when the LCD shows `Release: WiFi`. | Tapping it shows `No alarm to silence` and doesn't reset anything. Letting go after 5 seconds erases the saved WiFi and opens the hotspot with the same name and password as before. |
| 10 | **Blocked pages:** while on the hotspot, open `http://192.168.4.1/update` and `http://192.168.4.1/erase` | Both show `Not found` |
| 11 | **Both boards updated:** upload the latest child and mother | The mother's `[RECV]` lines show `gas=` and `tilt=`, and she never shows `Ignored a ... packet` |
| 12 | **Gas warm-up:** restart the child | It shows `gas=warming up` for 60 seconds, then `[GAS] Warmed up. No gas sensed.` |
| 13 | **Gas alarm:** after warm-up, make the DO LED turn on for 3 seconds (section 7), then turn it off. Repeat for just 1 second. | The child shows `[GAS] ALARM` and then `Gas cleared`. The mother shows `[ALARM] GAS LEAK!`, then `[ALARM] All clear`. The 1-second blip doesn't start the alarm. |
| 14 | **Tilt alarm:** after saving upright, tilt past 15° for 3 seconds, then stand it up. Also give it a quick knock. | The child shows `[TILT] ALARM`, then `[TILT] OK`. The mother shows `[ALARM] TILTED!`, then `[ALARM] All clear`. The knock doesn't start the alarm. |
| 15 | **Tilt sensor missing:** turn off the child, disconnect the ADXL345's SDA wire, and turn it on | The child shows `ADXL345 not responding` and `tilt=no sensor`, but still sends the weight and gas |
| 16 | **Startup:** restart the mother | One short beep. The LCD shows `LPG Monitor`, then the days left once readings arrive. |
| 17 | **LPG levels:** with the empty cylinder tared, put a total of 100 g on it, then change it to 8 g, then 4 g. Then go back up to 20 g, 32 g, then 50 g. | No beeps and the alarm LED stays off throughout. Line 1 shows `6 days left`, `0 days left`, `0 days left`, `1 day left`, `1 day left`, then `3 days left`, and line 2's weight matches each step, e.g. `NET WEIGHT: 100g`. The mother's log shows `[LPG] LOW` at 8 g, `[LPG] CRITICAL` at 4 g, `[LPG] LOW` at 32 g and `[LPG] Level OK` at 50 g. At 20 g it stays critical. The web app shows the same levels. |
| 18 | **Priority:** during a tilt alarm, set off the gas alarm | Gas takes over. When it ends, the tilt alarm returns. |
| 19 | **Silence:** during an alarm, tap the reset button | The buzzer stops for 5 minutes, but the LED and LCD keep showing the alarm. A new, different alarm sounds straight away. |
| 20 | **Lifted cylinder:** lift the cylinder off the platform | The LCD shows `No cylinder` and `NET WEIGHT:  --`, and the level stays normal. Lifting it may also set off the tilt alarm. |
| 21 | **Lost signal during an alarm:** during a gas or tilt alarm, unplug the child | After 15 seconds the LCD shows `Child:Disconnect`, and the alarm keeps sounding |
| 22 | **Cloud status on the LCD:** with WiFi set up and `secrets.h` filled in, watch line 2. Then turn off the router, and turn it back on. | `WiFi: Online` once the log shows `[MQTT] Connected`. `WiFi: Offline` soon after the router goes off, then `WiFi: Online` again after she reconnects. |
| 23 | **Full cylinder:** with the empty cylinder tared, put on a full one (500 g of gas) | `30 days left` and `NET WEIGHT: 500g`. A reading a few grams over 500 g still shows 30 days. |
| 24 | **Default ID refused:** on a fresh setup page, choose the home WiFi but leave the device ID as `device-setup-001`, then tap Save | Device settings is already open with the red note. The phone refuses to save and points at the device ID. |
| 25 | **Device settings:** set the name to `LPG-Test`, a new 8+ character password and the ID `device-test-002`. Save with the right home WiFi. Then hold the reset button for 5 seconds and let go. | The log shows the new hotspot name, `Hotspot password changed` and the new device ID, and `[INFO] Device ID: device-test-002` after a restart. The hotspot then opens as `LPG-Test` with the new password. Device settings is folded, with no red or grey note. |
| 26 | **Device settings with the wrong WiFi:** change the device ID, then save with a wrong home WiFi password | `Could not connect`, and the device ID stays the same. Nothing from that attempt is saved. |
| 27 | **Field rules:** on the setup page, try a 17-character hotspot name, a 5-character password, a device ID with a space, and a blank WiFi name. Also fold Device settings before saving. | The name box stops at 16 characters. The phone refuses to save the short password, the space and the blank WiFi name, and opens Device settings to show the wrong field. |
| 28 | **Reset everything:** hold the reset button for 15 seconds, past `Release: WiFi` | The LCD shows `Reset all`. She restarts and opens `LPG-Connectivity` with `lpg-default-2026`. The setup page asks for a device ID again, with Device settings open. |

**How long it takes:** once the mother is on a stable channel, the child usually needs 3 failed sends (about 9 seconds) plus the search. If the mother's first WiFi attempt fails, she tries again about a minute after that attempt began. Allow **2-3 minutes after the router is back on** before marking a test as failed. `Child:Disconnect` may appear while they reconnect.

**Why we test 1 to 11:** nearby channels overlap, so a small change such as 6 to 7 may not trigger a search.

Record the old channel, new channel, reconnection time, and the `seq` values before and after. Readings that fail to send are not stored or sent again later.

**Never share a hotspot password set on the setup page**, and hide it and your WiFi name in screenshots. Only the default `lpg-default-2026` belongs in the code.

## 9. Troubleshooting

| Problem | What to do |
|---|---|
| Upload stops at `Connecting...` | Hold **BOOT**, click Upload, and release it when writing starts. If it still fails, close other serial monitors, check the port, set the speed to 115200, and use a USB **data** cable. |
| `Set MOTHER_MAC` keeps appearing | Paste the line from `mac_printer.ino` into `child.ino`, then upload the child again. |
| Every channel shows `0/3` | Check that the mother is on and running `mother.ino`. Compare `MOTHER_MAC` with the **Station MAC** in her startup log. Don't use `softAPmacAddress()`: that's the access point MAC, which is different. Use the new MAC if you replace the mother board. |
| The child shows `OK`, but the mother shows no readings | `OK` only confirms that her radio received the packet. Make sure the **latest** `mother.ino` is running and that `LpgPacket` is the same in both files. An old mother ignores the new, bigger packets without any message. |
| The mother shows `Ignored a 12-byte packet` | The child still runs the old code. Upload the latest `child.ino`. If it's a different number, check that `AlertState` and `LpgPacket` are identical in both files. |
| You can't see the `LPG-Connectivity` hotspot | Check for fast blinking. If the LED is always on or blinking slowly, WiFi is already saved, so hold the reset button for 5 seconds and let go. If her hotspot name was changed, look for that name instead: Serial Monitor shows it at startup. |
| The setup page doesn't open | Stay on the hotspot, turn off mobile data and any VPN, then go to `http://192.168.4.1`. |
| The hotspot password doesn't work | Use the hotspot password (`lpg-default-2026`, or the one set on the setup page), **not** the home WiFi password. Forget the hotspot on the phone, then join it again. If nobody remembers it, hold the reset button for 15 seconds to go back to the default. |
| `Release: WiFi` appeared, but nothing was reset | The reset only happens when you let go. Holding until 15 seconds resets everything instead. |
| `[SETUP] ... NOT changed` in the log | That Device setting broke the rules in section 5 and kept its old value. The rest of the setup was saved. |
| The web app stopped getting readings after setup | The device ID was probably changed. Check `[INFO] Device ID` in Serial Monitor and link the mother under that ID in the web app. If HiveMQ Cloud only allows certain device IDs, the readings are refused: ask Romeo to allow the new one. |
| Save does nothing and Device settings opens | A field breaks its rule, or the device ID is still `device-setup-001`. The phone shows which field. |
| `WARNING: still using the default device ID` | Hold the reset button for 5 seconds, let go, and set her own device ID on the setup page. |
| Two mothers keep going offline and online in the web app | They have the same device ID. Give one of them a different ID on its setup page. |
| The phone leaves the hotspot after you save | This can happen when the mother changes channel. Check the LED. If it's still blinking fast after 30 seconds, join the hotspot again. |
| The reset button does nothing | Check that it connects GPIO27 to GND. Let go of it once after the mother starts, then hold it for 5 seconds and let go. |
| The WiFi resets by itself | Check for a stuck button or a short between GPIO27 and GND. |
| `WiFiManager.h: No such file or directory` | Install **WiFiManager** by **tzapu** from Library Manager. |
| `secrets.h: No such file or directory` | Copy `mother/secrets.example.h` to `mother/secrets.h` and fill it in (section 4, step 3). |
| `Sketch too big` when uploading the mother | Set **Tools > Partition Scheme** to **Huge APP (3MB No OTA/1MB SPIFFS)**. The mother uses about 95% of the default partition, so a small addition can push it over. |
| The LCD shows `WiFi: Offline` while the WiFi LED is on | She's on the home WiFi but not connected to HiveMQ Cloud. See `[MQTT] Could not connect` below. |
| `[MQTT] Could not connect` in the mother's log | Check `MQTT_HOST`, `MQTT_USERNAME` and `MQTT_PASSWORD` in `secrets.h`, and that the internet works. She connects only after `[TIME] Waiting for NTP...` is done, then retries every 10 seconds. Alarms and the LCD keep working, with short pauses during each try. |
| Arduino IDE says `out of memory` | Close other apps and compile again. Your computer ran out of memory, not the ESP32. |
| The mother can't join WiFi | Check the name and password. These boards only use **2.4 GHz**, so 5 GHz networks won't appear on the page. Turn on the router's 2.4 GHz band, or give it a separate name. If the router uses only WPA3, try WPA2 or WPA2/WPA3 mode. WiFi with a login page won't work. |
| Channel 12 or 13 doesn't work | Your router or country may not allow it. Use a channel from 1-11. Both sketches turn on channels 1-13, so **check your local rules before using 12 or 13**. If they aren't allowed, change the upper limit from 13 to 11: `LAST_CHANNEL` in `child.ino` and `country.nchan` in `mother.ino`. |
| `invalid conversion` error on an ESP-NOW callback | The callback doesn't match the core version. Keep the full `#if / #else / #endif` blocks. The receive callback changed in **core 3.x**. The send callback changed in newer cores based on **ESP-IDF 5.5+**. Examples written only for 2.x often fail on newer cores. |
| `HX711 not responding` or `Scale error` | Check VCC, GND, DT and SCK, and make sure the pins match CONFIG. |
| `ADXL345 not responding` or `tilt=no sensor` | Turn off the child and check VCC (3V3), GND, SDA (GPIO21), SCL (GPIO22), CS (3V3) and SDO (GND). With SDO on 3V3, the address changes and the child can't find it. |
| `tilt=upright not saved` | Stand the cylinder upright and still, then send `u`. |
| The tilt alarm goes off while it's upright | Make sure the sensor is fixed firmly, then send `u` again with the cylinder upright and still. |
| No beep at startup, or the buzzer is on when it shouldn't be | Check that the buzzer is on GPIO19 and GND, and that it's an **active** buzzer. If it sounds when it should be quiet, set `BUZZER_ACTIVE_HIGH` to `false`. |
| The alarm LED on GPIO25 never lights | Check the resistor and that the LED's long leg goes to GPIO25. Turn the LED round if it's in backwards. |
| `[LPG] LOW`, `[LPG] CRITICAL` or very few days left with a full cylinder | The tare was probably done without the empty cylinder. Put the empty cylinder on and send `t` again (section 6), then check the calibration. |
| `No cylinder` while the cylinder is on the scale | The weight is below -20 g. Tare again with the empty cylinder on the platform. |
| Gas alarm whenever the gas module is switched off | Expected. With no power, DO drops to 0V, which looks the same as gas. This is the safe choice: a dead sensor can't hide a leak. Keep the module powered whenever the child is on. |
| `gas=ALARM` in clean air, or never | Adjust the module's screw (section 7). If the alarm is the opposite of the DO LED, change `GAS_ACTIVE_LOW`. Check that the module's GND is connected to the child's GND, and that DO really goes to GPIO34. |
| The weight is stuck, jumps around or drifts | Check the load cell wires and how it's mounted, and make sure nothing touches the part that bends. Let it settle, then tare and calibrate again. |
| `OVER THE LIMIT` | **Remove the load immediately.** If there was little or no load, check the wiring, tare and calibration. This warning relies on calibration and doesn't count the tared platform, so **it isn't a safety device**. |
| `[LCD] Not found` | Check the wiring, then restart the mother. She finds the LCD's address by herself, and readings still appear in Serial Monitor without an LCD. |
| The LCD lights up but shows no text | Turn the contrast screw on the back. |
| The LCD shows random symbols | Make sure the LCD's power supply shares **GND** with the mother. Turn on the LCD's supply before or together with the mother. The mother waits `LCD_POWER_UP_MS` (4 seconds) before starting the LCD. If the supply needs longer, increase it, or press the mother's EN/RST button once the LCD is powered. If the LCD runs on 5V, SDA and SCL need a level shifter (section 3). |

## Later phases (not built yet)

The comment marked `LATER` in `mother.ino` shows where to add this:

- **Firebase:** `handleReading()` queues the upload to `/devices/<mother-MAC>/`. Don't upload from the ESP-NOW callback. Skip `NAN` weights, because they mean the scale couldn't be read.
