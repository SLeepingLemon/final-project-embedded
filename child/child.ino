// CHILD (ESP32-S): reads the load cell and sends the weight to the mother
// over ESP-NOW. The child never joins home WiFi.
//
// Serial Monitor commands (115200 baud):
//   t      = tare: save the current load as zero
//   c2.0   = calibrate using a known 2.0 kg weight (tare first)

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <HX711.h>

// ===================== CONFIG: change these =====================
// REQUIRED: the mother's Station MAC, from her startup log or mac_printer.ino.
// Put 0x before each pair. Example: 24:6F:28:AA:BB:CC becomes
// {0x24, 0x6F, 0x28, 0xAA, 0xBB, 0xCC}. All zeros = not set yet.
const uint8_t MOTHER_MAC[6] = {0xD0, 0xEF, 0x76, 0x5D, 0x76, 0x48};

const int HX711_DT_PIN  = 16;
const int HX711_SCK_PIN = 17;

// HX711 counts per kg. This is only a starting estimate: calibrate it (README).
const float CALIBRATION_FACTOR = 215000.0;

// Rated capacity printed on the load cell. Never load it beyond this.
const float LOAD_CELL_MAX_KG = 10.0;

const uint32_t SEND_INTERVAL_MS = 3000;  // Keep between 2000 and 5000
// ================================================================

const uint8_t FIRST_CHANNEL = 1;
const uint8_t LAST_CHANNEL = 13;
const int PROBES_PER_CHANNEL = 3;
const int MAX_FAILS = 3;  // Failed sends in a row before searching again
const int SAMPLES_PER_READING = 5;

// Must be IDENTICAL in child.ino and mother.ino.
typedef struct __attribute__((packed)) {
  float weight_kg;     // NAN means the load cell could not be read
  uint32_t seq;        // Goes up by 1 with every new reading
  uint32_t uptime_ms;  // Time since the child started
} LpgPacket;

HX711 scale;
Preferences prefs;  // Flash storage: its values survive a power cycle
LpgPacket packet = {0, 0, 0};

uint8_t currentChannel = 0;  // 0 = no known channel yet
int failCount = 0;
long tareOffset = 0;
uint32_t lastSendMs = 0;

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

void handleSerialCommands() {
  if (!Serial.available()) return;
  String command = Serial.readStringUntil('\n');
  command.trim();
  if (command == "t") {
    tareScale();
  } else if (command.startsWith("c")) {
    calibrateScale(command.substring(1).toFloat());
  } else if (command.length() > 0) {
    Serial.println("Commands: t = tare, c2.0 = calibrate with 2.0 kg");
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

  // Load the saved tare and channel
  prefs.begin("lpg-child", false);
  tareOffset = prefs.getLong("offset", 0);
  currentChannel = prefs.getUChar("channel", 0);
  if (!prefs.isKey("offset")) {
    Serial.println("[SCALE] Not tared yet. Empty the scale, then send: t");
  }

  scale.begin(HX711_DT_PIN, HX711_SCK_PIN);
  pinMode(HX711_DT_PIN, INPUT_PULLUP);  // Helps detect a disconnected DT wire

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

void loop() {
  handleSerialCommands();

  if (millis() - lastSendMs < SEND_INTERVAL_MS) return;
  lastSendMs = millis();

  packet.weight_kg = readWeightKg();
  packet.seq++;
  packet.uptime_ms = millis();

  if (currentChannel == 0) {
    searchChannel();  // The search sends this reading as its probe
    return;
  }

  bool delivered = sendPacket();
  Serial.printf("[SEND] ch=%u seq=%lu weight=%.2f kg delivery=%s\n",
                currentChannel, (unsigned long)packet.seq, packet.weight_kg,
                delivered ? "OK" : "FAIL");

  if (delivered) {
    failCount = 0;
  } else if (++failCount >= MAX_FAILS) {
    Serial.printf("[SEND] %d failed sends in a row\n", MAX_FAILS);
    searchChannel();
  }
}
