// CHILD (ESP32-S): reads the load cell, the MQ-135 gas module and the ADXL345
// tilt sensor, and sends them to the mother over ESP-NOW.
// The child never joins home WiFi.
//
// Serial Monitor commands (115200 baud):
//   t      = tare: save the current load as zero
//   c2.0   = calibrate using a known 2.0 kg weight (tare first)
//   u      = save the current position as upright, for the tilt alarm

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <Wire.h>
#include <HX711.h>

// ===================== CONFIG: change these =====================
// REQUIRED: the mother's Station MAC, from her startup log or mac_printer.ino.
// Put 0x before each pair. Example: 24:6F:28:AA:BB:CC becomes
// {0x24, 0x6F, 0x28, 0xAA, 0xBB, 0xCC}. All zeros = not set yet.
const uint8_t MOTHER_MAC[6] = {0x68, 0x09, 0x47, 0x9C, 0x89, 0xB0};

const int HX711_DT_PIN  = 32;
const int HX711_SCK_PIN = 33;

// HX711 counts per kg, from calibrating with a 430 g weight (README section 6).
const float CALIBRATION_FACTOR = 227255.8;

// Rated capacity printed on the load cell. Never load it beyond this.
const float LOAD_CELL_MAX_KG = 10.0;

// MQ-135 gas module: its digital output (DO). The blue screw on the module
// sets the alarm level. Most modules pull DO LOW when they sense gas.
const int GAS_DO_PIN = 34;
const bool GAS_ACTIVE_LOW = true;      // Set to false if DO goes HIGH on gas
const uint32_t GAS_WARMUP_MS = 60000;  // Ignore the sensor while it heats up

// ADXL345 tilt sensor on I2C (CS to 3V3, SDO to GND)
const int TILT_SDA_PIN = 21;
const int TILT_SCL_PIN = 22;
const float TILT_ALARM_DEG = 30.0;  // Alarm when tilted more than this from upright

// An alarm starts or ends only after its condition lasts this long,
// so a bump or a short blip doesn't count.
const uint32_t ALARM_CONFIRM_MS = 2000;

const uint32_t SEND_INTERVAL_MS = 3000;  // Keep between 2000 and 5000
// ================================================================

const uint8_t FIRST_CHANNEL = 1;
const uint8_t LAST_CHANNEL = 13;
const int PROBES_PER_CHANNEL = 3;
const int MAX_FAILS = 3;  // Failed sends in a row before searching again
const int SAMPLES_PER_READING = 5;

const uint8_t ADXL345_ADDRESS = 0x53;  // 0x53 because SDO is on GND
const float TILT_CLEAR_DEG = TILT_ALARM_DEG - 5;  // Must lean back below this to clear
const uint32_t SENSOR_CHECK_MS = 100;  // Check gas and tilt this often
const uint32_t TILT_RETRY_MS = 5000;   // Look for a missing ADXL345 this often

// Gas and tilt states. Must be IDENTICAL in child.ino and mother.ino.
enum AlertState : uint8_t {
  ALERT_CLEAR = 0,      // Checked: no problem
  ALERT_ALARM = 1,      // Gas sensed, or tilted past the limit
  ALERT_NOT_READY = 2,  // Gas: still warming up. Tilt: upright not saved yet
  ALERT_NO_SENSOR = 3   // Tilt: the ADXL345 isn't responding
};

// Must be IDENTICAL in child.ino and mother.ino.
typedef struct __attribute__((packed)) {
  float weight_kg;     // NAN means the load cell could not be read
  uint32_t seq;        // Goes up by 1 with every new reading
  uint32_t uptime_ms;  // Time since the child started
  float tilt_deg;      // Angle from upright. NAN unless tilt is CLEAR or ALARM
  uint8_t gas;         // AlertState
  uint8_t tilt;        // AlertState
} LpgPacket;

// A yes/no state that changes only after the new value has lasted
// confirmMs without a break.
struct ConfirmedState {
  bool value = false;
  bool changing = false;
  uint32_t changeStartMs = 0;

  bool update(bool now, uint32_t confirmMs) {
    if (now == value) {
      changing = false;
    } else if (!changing) {
      changing = true;
      changeStartMs = millis();
    } else if (millis() - changeStartMs >= confirmMs) {
      value = now;
      changing = false;
    }
    return value;
  }
};

HX711 scale;
Preferences prefs;  // Flash storage: its values survive a power cycle
LpgPacket packet = {0, 0, 0, NAN, ALERT_NOT_READY, ALERT_NOT_READY};

uint8_t currentChannel = 0;  // 0 = no known channel yet
int failCount = 0;
long tareOffset = 0;
uint32_t lastSendMs = 0;
uint32_t lastSensorMs = 0;

uint8_t gasState = ALERT_NOT_READY;
bool gasWarm = false;
ConfirmedState gasConfirmed;

uint8_t tiltState = ALERT_NOT_READY;
float tiltDeg = NAN;
bool tiltSensorOk = false;
uint32_t tiltRetryMs = 0;
float upright[3];     // Saved direction of gravity when upright, in g
bool hasUpright = false;
float smoothed[3];    // Recent acceleration, smoothed to ignore vibration
bool hasSmoothed = false;
ConfirmedState tiltConfirmed;

// Set by the send callback, which runs in the WiFi task (hence "volatile").
volatile bool sendDone = false;
volatile bool sendOk = false;

// ---------------------------- ESP-NOW ----------------------------

// Called after each send. SUCCESS means the mother's radio acknowledged it.
// The callback's first parameter changed in newer ESP32 core versions.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void onDataSent(const esp_now_send_info_t *info, esp_now_send_status_t status) {
#else
void onDataSent(const uint8_t *mac, esp_now_send_status_t status) {
#endif
  sendOk = (status == ESP_NOW_SEND_SUCCESS);
  sendDone = true;
}

// Sends the current packet and waits for the delivery result.
bool sendPacket() {
  sendDone = false;
  sendOk = false;
  if (esp_now_send(MOTHER_MAC, (const uint8_t *)&packet, sizeof(packet)) != ESP_OK) {
    return false;
  }
  uint32_t start = millis();
  while (!sendDone && millis() - start < 200) delay(1);
  return sendDone && sendOk;
}

bool setChannel(uint8_t channel) {
  return esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) == ESP_OK;
}

// Newer cores allow only channels 1-11 by default, so ask for 1-13.
void allowChannels1to13() {
  wifi_country_t country = {};
  memcpy(country.cc, "01", 2);  // "01" = no specific country
  country.schan = FIRST_CHANNEL;
  country.nchan = LAST_CHANNEL;
  country.policy = WIFI_COUNTRY_POLICY_MANUAL;
  if (esp_wifi_set_country(&country) != ESP_OK) {
    Serial.println("[WIFI] WARNING: could not enable channels 1-13");
  }
}

// Tries every channel and keeps the one with the most delivered probes.
// We don't stop at the first success because a nearby channel can sometimes
// be heard too. If neighbouring channels tie, we use the middle one.
void searchChannel() {
  Serial.println("[SEARCH] Looking for the mother on channels 1-13...");
  int bestScore = 0;
  uint8_t bestFirst = 0;
  uint8_t bestLast = 0;

  for (uint8_t ch = FIRST_CHANNEL; ch <= LAST_CHANNEL; ch++) {
    if (!setChannel(ch)) {
      Serial.printf("[SEARCH] Channel %u: not available\n", ch);
      continue;
    }
    delay(10);  // Let the radio settle

    int score = 0;
    for (int i = 0; i < PROBES_PER_CHANNEL; i++) {
      if (sendPacket()) score++;
    }
    Serial.printf("[SEARCH] Channel %u: %d/%d delivered\n", ch, score, PROBES_PER_CHANNEL);

    if (score > bestScore) {
      bestScore = score;
      bestFirst = ch;
      bestLast = ch;
    } else if (score > 0 && score == bestScore && ch == bestLast + 1) {
      bestLast = ch;
    }
  }

  failCount = 0;  // Either way, allow 3 more sends before the next search

  if (bestScore == 0) {
    if (currentChannel != 0) setChannel(currentChannel);
    Serial.println("[SEARCH] Mother not found. Will try again.");
    return;
  }

  uint8_t found = (bestFirst + bestLast) / 2;
  setChannel(found);
  Serial.printf("[SEARCH] Mother found. Using channel %u\n", found);

  if (found != currentChannel) {  // Save only changes, to reduce flash wear
    currentChannel = found;
    prefs.putUChar("channel", currentChannel);
  }
}

// --------------------------- LOAD CELL ---------------------------

// Averages several raw readings. Returns false if the HX711 doesn't respond.
bool readRawAverage(int samples, long &average) {
  int64_t total = 0;
  for (int i = 0; i < samples; i++) {
    if (!scale.wait_ready_timeout(300, 1)) return false;
    total += scale.read();
  }
  average = total / samples;
  return true;
}

float readWeightKg() {
  long raw;
  if (!readRawAverage(SAMPLES_PER_READING, raw)) {
    Serial.println("[SCALE] ERROR: HX711 not responding. Check the wiring.");
    return NAN;
  }
  float kg = (raw - tareOffset) / CALIBRATION_FACTOR;
  if (fabsf(kg) > LOAD_CELL_MAX_KG) {
    Serial.println("[SCALE] WARNING: OVER THE LIMIT! Remove the load, then check calibration.");
  }
  return kg;
}

void tareScale() {
  long raw;
  if (!readRawAverage(20, raw)) {
    Serial.println("[SCALE] Tare failed: HX711 not responding");
    return;
  }
  tareOffset = raw;
  prefs.putLong("offset", tareOffset);
  Serial.printf("[SCALE] Tare saved (offset %ld)\n", tareOffset);
}

void calibrateScale(float knownKg) {
  if (!prefs.isKey("offset")) {
    Serial.println("[SCALE] Tare first: empty the scale, then send: t");
    return;
  }
  if (knownKg <= 0 || knownKg > LOAD_CELL_MAX_KG) {
    Serial.printf("[SCALE] Use a weight above 0 and up to %.1f kg, e.g. c2.0\n", LOAD_CELL_MAX_KG);
    return;
  }
  long raw;
  if (!readRawAverage(20, raw)) {
    Serial.println("[SCALE] Calibration failed: HX711 not responding");
    return;
  }
  float factor = (raw - tareOffset) / knownKg;
  if (fabsf(factor) < 1000) {  // Far too small for a working load cell
    Serial.println("[SCALE] The reading barely changed. Check the weight and wiring.");
    return;
  }
  Serial.println("[SCALE] Paste this line into CONFIG, then upload again:");
  Serial.printf("const float CALIBRATION_FACTOR = %.1f;\n", factor);
}

// ------------------------------ GAS ------------------------------

const char *gasText(uint8_t state) {
  switch (state) {
    case ALERT_CLEAR: return "ok";
    case ALERT_ALARM: return "ALARM";
    case ALERT_NOT_READY: return "warming up";
    default: return "unknown";
  }
}

// The module decides "gas or no gas" itself; its screw sets the level.
void updateGas() {
  if (!gasWarm) {
    if (millis() < GAS_WARMUP_MS) return;
    gasWarm = true;
  }
  bool sensed = digitalRead(GAS_DO_PIN) == (GAS_ACTIVE_LOW ? LOW : HIGH);
  uint8_t state = gasConfirmed.update(sensed, ALARM_CONFIRM_MS) ? ALERT_ALARM : ALERT_CLEAR;
  if (state == gasState) return;

  if (state == ALERT_ALARM) {
    Serial.println("[GAS] ALARM: the gas module senses gas");
  } else if (gasState == ALERT_ALARM) {
    Serial.println("[GAS] Gas cleared");
  } else {
    Serial.println("[GAS] Warmed up. No gas sensed.");
  }
  gasState = state;
}

// ------------------------------ TILT -----------------------------

const char *tiltText(uint8_t state) {
  switch (state) {
    case ALERT_CLEAR: return "ok";
    case ALERT_ALARM: return "ALARM";
    case ALERT_NOT_READY: return "upright not saved";
    case ALERT_NO_SENSOR: return "no sensor";
    default: return "unknown";
  }
}

bool adxlWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(ADXL345_ADDRESS);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool adxlRead(uint8_t reg, uint8_t *buffer, uint8_t length) {
  Wire.beginTransmission(ADXL345_ADDRESS);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(ADXL345_ADDRESS, length) != length) return false;
  for (uint8_t i = 0; i < length; i++) buffer[i] = Wire.read();
  return true;
}

// Reads the acceleration on each axis, in g. Gravity alone reads about 1 g.
bool readAcceleration(float accel[3]) {
  uint8_t raw[6];
  if (!adxlRead(0x32, raw, 6)) return false;  // DATAX0 to DATAZ1
  for (int i = 0; i < 3; i++) {
    int16_t counts = (int16_t)(raw[2 * i] | (raw[2 * i + 1] << 8));
    accel[i] = counts / 256.0f;  // Full resolution: about 256 counts per g
  }
  return true;
}

// Angle between two directions, in degrees. NAN if either is about zero.
float angleBetween(const float a[3], const float b[3]) {
  float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  float lengths = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) *
                  sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
  if (lengths < 0.01f) return NAN;
  float cosine = constrain(dot / lengths, -1.0f, 1.0f);
  return degrees(acosf(cosine));
}

void setTiltState(uint8_t state) {
  if (state == tiltState) return;
  switch (state) {
    case ALERT_ALARM:
      Serial.printf("[TILT] ALARM: %.0f degrees from upright\n", tiltDeg);
      break;
    case ALERT_CLEAR:
      Serial.printf("[TILT] OK: %.0f degrees from upright\n", tiltDeg);
      break;
    case ALERT_NOT_READY:
      Serial.println("[TILT] Upright not saved. Stand the cylinder upright, then send: u");
      break;
    case ALERT_NO_SENSOR:
      Serial.println("[TILT] ERROR: ADXL345 not responding. Check the wiring.");
      break;
  }
  tiltState = state;
}

// Checks that the ADXL345 is there and starts it measuring.
bool startTiltSensor() {
  tiltRetryMs = millis();
  uint8_t id = 0;
  bool ok = adxlRead(0x00, &id, 1) && id == 0xE5 &&  // DEVID is always 0xE5
            adxlWrite(0x31, 0x08) &&  // DATA_FORMAT: full resolution, +-2 g
            adxlWrite(0x2C, 0x09) &&  // BW_RATE: 50 readings per second
            adxlWrite(0x2D, 0x08);    // POWER_CTL: start measuring
  if (!ok) {
    tiltDeg = NAN;
    setTiltState(ALERT_NO_SENSOR);
    return false;
  }
  tiltSensorOk = true;
  hasSmoothed = false;
  Serial.println("[TILT] ADXL345 found");
  return true;
}

void updateTilt() {
  if (!tiltSensorOk) {
    if (millis() - tiltRetryMs < TILT_RETRY_MS) return;
    if (!startTiltSensor()) return;
  }

  float accel[3];
  if (!readAcceleration(accel)) {
    tiltSensorOk = false;
    tiltRetryMs = millis();
    tiltDeg = NAN;
    setTiltState(ALERT_NO_SENSOR);
    return;
  }
  for (int i = 0; i < 3; i++) {
    smoothed[i] = hasSmoothed ? smoothed[i] + 0.2f * (accel[i] - smoothed[i]) : accel[i];
  }
  hasSmoothed = true;

  if (!hasUpright) {
    tiltDeg = NAN;
    setTiltState(ALERT_NOT_READY);
    return;
  }

  float angle = angleBetween(smoothed, upright);
  if (isnan(angle)) return;  // Falling: no gravity to measure, keep the last state
  tiltDeg = angle;

  // Leaning back just under the limit isn't enough to clear the alarm
  float limit = tiltConfirmed.value ? TILT_CLEAR_DEG : TILT_ALARM_DEG;
  bool tilted = tiltConfirmed.update(angle > limit, ALARM_CONFIRM_MS);
  setTiltState(tilted ? ALERT_ALARM : ALERT_CLEAR);
}

// Saves the current direction of gravity as "upright".
void saveUpright() {
  if (!tiltSensorOk) {
    Serial.println("[TILT] Can't save: ADXL345 not responding");
    return;
  }
  const int samples = 25;
  float sum[3] = {0, 0, 0};
  for (int i = 0; i < samples; i++) {
    float accel[3];
    if (!readAcceleration(accel)) {
      Serial.println("[TILT] Save failed: ADXL345 not responding");
      return;
    }
    for (int k = 0; k < 3; k++) sum[k] += accel[k];
    delay(20);  // The ADXL345 makes a new reading every 20 ms
  }

  float average[3];
  for (int k = 0; k < 3; k++) average[k] = sum[k] / samples;
  float g = sqrtf(average[0] * average[0] + average[1] * average[1] + average[2] * average[2]);
  if (g < 0.7f || g > 1.3f) {  // Should be about 1 g when still
    Serial.println("[TILT] Save failed: keep the cylinder still, then send u again");
    return;
  }
  if (prefs.putBytes("upright", average, sizeof(average)) != sizeof(average)) {
    Serial.println("[TILT] Save failed: could not write to flash");
    return;
  }
  memcpy(upright, average, sizeof(upright));
  hasUpright = true;
  tiltConfirmed = ConfirmedState();  // Start fresh from the new position
  Serial.println("[TILT] Upright position saved");
}

// ------------------------- SERIAL COMMANDS -----------------------

void handleSerialCommands() {
  if (!Serial.available()) return;
  String command = Serial.readStringUntil('\n');
  command.trim();
  if (command == "t") {
    tareScale();
  } else if (command == "u") {
    saveUpright();
  } else if (command.startsWith("c")) {
    calibrateScale(command.substring(1).toFloat());
  } else if (command.length() > 0) {
    Serial.println("Commands: t = tare, c2.0 = calibrate with 2.0 kg, u = save upright");
  }
}

// ------------------------- SETUP AND LOOP ------------------------

// Stops here when the child can't work without a fix.
void stopWithError(const char *message) {
  while (true) {
    Serial.println(message);
    delay(3000);
  }
}

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(200);
  delay(500);
  Serial.println("\n=== LPG CHILD ===");

  const uint8_t emptyMac[6] = {0};
  if (memcmp(MOTHER_MAC, emptyMac, 6) == 0) {
    stopWithError("[ERROR] Set MOTHER_MAC at the top of child.ino");
  }

  // Load the saved tare, channel and upright position
  prefs.begin("lpg-child", false);
  tareOffset = prefs.getLong("offset", 0);
  currentChannel = prefs.getUChar("channel", 0);
  if (!prefs.isKey("offset")) {
    Serial.println("[SCALE] Not tared yet. Empty the scale, then send: t");
  }
  if (prefs.isKey("upright")) {
    hasUpright = prefs.getBytes("upright", upright, sizeof(upright)) == sizeof(upright);
  }

  scale.begin(HX711_DT_PIN, HX711_SCK_PIN);
  pinMode(HX711_DT_PIN, INPUT_PULLUP);  // Helps detect a disconnected DT wire

  pinMode(GAS_DO_PIN, INPUT);  // GPIO34 has no pull-up; the module drives DO
  Serial.printf("[GAS] Warming up for %lu seconds\n", (unsigned long)(GAS_WARMUP_MS / 1000));

  Wire.begin(TILT_SDA_PIN, TILT_SCL_PIN);
  if (startTiltSensor() && !hasUpright) {
    Serial.println("[TILT] Upright not saved. Stand the cylinder upright, then send: u");
  }

  // Start the radio in station mode, but never call WiFi.begin()
  WiFi.mode(WIFI_STA);
  delay(100);
  allowChannels1to13();

  if (esp_now_init() != ESP_OK) {
    stopWithError("[ERROR] ESP-NOW failed to start. Restart the board.");
  }
  esp_now_register_send_cb(onDataSent);

  // The mother is the child's only peer
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, MOTHER_MAC, 6);
  peer.channel = 0;  // 0 = use whichever channel the radio is on
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    stopWithError("[ERROR] Could not add the mother. Check MOTHER_MAC.");
  }

  if (currentChannel != 0 && setChannel(currentChannel)) {
    Serial.printf("[ESP-NOW] Trying saved channel %u first\n", currentChannel);
  } else {
    currentChannel = 0;  // The first loop will search
  }
}

void updateSensors() {
  if (millis() - lastSensorMs < SENSOR_CHECK_MS) return;
  lastSensorMs = millis();
  updateGas();
  updateTilt();
}

void loop() {
  handleSerialCommands();
  updateSensors();

  // Send straight away when the gas or tilt state changes,
  // otherwise every SEND_INTERVAL_MS
  bool alertChanged = gasState != packet.gas || tiltState != packet.tilt;
  if (!alertChanged && millis() - lastSendMs < SEND_INTERVAL_MS) return;
  lastSendMs = millis();

  packet.weight_kg = readWeightKg();
  packet.seq++;
  packet.uptime_ms = millis();
  packet.gas = gasState;
  packet.tilt = tiltState;
  packet.tilt_deg = tiltDeg;

  if (currentChannel == 0) {
    searchChannel();  // The search sends this reading as its probe
    return;
  }

  bool delivered = sendPacket();
  char tiltInfo[32];
  if (isnan(packet.tilt_deg)) {
    snprintf(tiltInfo, sizeof(tiltInfo), "%s", tiltText(packet.tilt));
  } else {
    snprintf(tiltInfo, sizeof(tiltInfo), "%s (%.0f deg)", tiltText(packet.tilt), packet.tilt_deg);
  }
  Serial.printf("[SEND] ch=%u seq=%lu weight=%.2f kg gas=%s tilt=%s delivery=%s\n",
                currentChannel, (unsigned long)packet.seq, packet.weight_kg,
                gasText(packet.gas), tiltInfo, delivered ? "OK" : "FAIL");

  if (delivered) {
    failCount = 0;
  } else if (++failCount >= MAX_FAILS) {
    Serial.printf("[SEND] %d failed sends in a row\n", MAX_FAILS);
    searchChannel();
  }
}
