// MOTHER (ESP32-WROOM-32): receives the weight, gas and tilt readings over
// ESP-NOW. Her 16x2 I2C LCD shows the days of gas left, the net weight, the
// child link and the cloud connection. A gas leak or a tilt sounds the buzzer
// and flashes the alarm LED. Everything also appears in Serial Monitor.
// Only the mother will ever join home WiFi. Mother publishes the readings to
// HiveMQ Cloud over MQTT.
//
// Before uploading: copy secrets.example.h to secrets.h and fill it in.
// First use: join the "LPG-Connectivity" hotspot on a phone and choose the home
// WiFi. The same page can change the hotspot name, its password and the
// device ID. To change the WiFi later, hold the reset button for 5 seconds,
// then let go. Hold it for 15 seconds to put everything back to the defaults.
// Tap the reset button to silence the buzzer for 5 minutes.
// Board: DOIT ESP32 DEVKIT V1 or ESP32 Dev Module.
// Serial Monitor: 115200 baud.

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <WiFiManager.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <WiFiClientSecure.h>
#include <MQTT.h>
#include <ArduinoJson.h>
#include <time.h>
#include <sys/time.h>
#include "secrets.h"

// ===================== CONFIG: change these =====================
// Defaults for the setup hotspot and the cloud. Users can change all three on
// the setup page, under "Device settings". Holding the reset button for 15
// seconds brings these back. The hotspot password is NOT the home WiFi one.
const char DEFAULT_HOTSPOT_NAME[] = "LPG-Connectivity";      // 1-16 characters
const char DEFAULT_HOTSPOT_PASSWORD[] = "lpg-default-2026";  // 8-63 characters
// The web app knows the mother by her device ID. Every mother starts with
// this one, so the setup page won't save until it's changed: two mothers with
// the same ID would mix their readings. Use only letters, numbers, - and _.
// A #define so the setup page's rule can include it.
#define DEFAULT_DEVICE_ID "device-setup-001"

const int RESET_BUTTON_PIN = 27;  // Push button between GPIO27 and GND
const int STATUS_LED_PIN = 2;     // Built-in LED on many ESP32 boards: WiFi status
const int ALARM_LED_PIN = 25;     // Flashes with the buzzer during an alarm, off otherwise
const int BUZZER_PIN = 19;        // Active buzzer (beeps by itself when powered)
const bool BUZZER_ACTIVE_HIGH = true;  // Set to false if it sounds when the pin is LOW

// LPG levels, in grams of gas left. Tare the child with the EMPTY cylinder
// (38 g) on the platform, so it sends the gas alone: the net weight.
// They go to the web app as weight.level. The mother doesn't beep for them.
const float LOW_LPG_G = 10;       // Low at or below this
const float CRITICAL_LPG_G = 5;   // Critical at or below this
const float NO_CYLINDER_G = -20;  // Below this, the cylinder has been lifted off

// For the LCD's "days left": the gas in a full cylinder lasts FULL_DAYS, so
// days left = net weight / FULL_LPG_G x FULL_DAYS (500 g = 30 days, 250 g = 15).
// It never shows more than FULL_DAYS. Both must be above 0.
const float FULL_LPG_G = 500;  // Net weight of a full cylinder
const int FULL_DAYS = 30;

const uint32_t SILENCE_MS = 5 * 60 * 1000UL;  // A tap on the button silences this long

const uint8_t START_CHANNEL = 1;  // Used until the mother joins a router

const int LCD_SDA_PIN = 21;
const int LCD_SCL_PIN = 22;
// The LCD has its own power supply. Wait this long at startup so it's fully
// powered before we start it, or it can show random symbols.
const uint32_t LCD_POWER_UP_MS = 4000;

const uint32_t STALE_AFTER_MS = 15000;  // Flag a lost signal after this long

const uint32_t CLOUD_INTERVAL_MS = 300000;  // How often a reading goes to the cloud when nothing changes
// ================================================================

const uint32_t WIFI_ATTEMPT_MS = 10000;  // Give up on a WiFi attempt after 10 s
const uint32_t WIFI_RETRY_MS = 60000;    // Start a new attempt every 60 s
const uint32_t SETUP_CONNECT_SECONDS = 15;  // Time to test the details entered
const uint32_t RESET_HOLD_MS = 5000;   // Hold this long, then let go: erase the saved WiFi
const uint32_t FULL_RESET_MS = 15000;  // Hold this long: also restore the defaults above
const uint32_t TAP_MIN_MS = 50;     // Shorter presses are just contact bounce
const uint32_t TAP_MAX_MS = 1000;   // Longer presses aren't a tap
const uint32_t LCD_SWAP_MS = 2000;  // Line 2 of the LCD switches this often

const uint16_t MQTT_PORT = 8883;
const int MQTT_KEEP_ALIVE_S = 60;
const uint32_t MQTT_RETRY_MS = 10000;
const int MQTT_TIMEOUT_MS = 5000;  // HiveMQ Cloud is overseas: the 1 s default can miss a QoS 1 ack
const uint32_t TLS_HANDSHAKE_TIMEOUT_S = 15;  // The library's 120 s default could freeze loop() for 2 minutes
const time_t JAN_1_2024 = 1704067200;  // Any earlier clock means NTP hasn't synced yet
const char CONNECTION_TOPIC[] = "connection";
const char TELEMETRY_TOPIC[] = "telemetry";

// A low or critical level ends only once the gas is 25 g above its limit,
// so a reading that wobbles around the limit doesn't switch it on and off.
const float LOW_CLEAR_G = LOW_LPG_G + 25;            // 35 g
const float CRITICAL_CLEAR_G = CRITICAL_LPG_G + 25;  // 30 g

// Limits for the Device settings on the setup page
const size_t HOTSPOT_NAME_MAX = 16;  // Fits on the LCD
const size_t HOTSPOT_PASSWORD_MIN = 8;  // WPA2 needs 8-63 characters
const size_t HOTSPOT_PASSWORD_MAX = 63;
const size_t DEVICE_ID_MAX = 32;

// Stops the build if a default breaks those limits
static_assert(sizeof(DEFAULT_HOTSPOT_NAME) >= 2 && sizeof(DEFAULT_HOTSPOT_NAME) <= HOTSPOT_NAME_MAX + 1,
              "DEFAULT_HOTSPOT_NAME must be 1-16 characters");
static_assert(sizeof(DEFAULT_HOTSPOT_PASSWORD) >= HOTSPOT_PASSWORD_MIN + 1 &&
              sizeof(DEFAULT_HOTSPOT_PASSWORD) <= HOTSPOT_PASSWORD_MAX + 1,
              "DEFAULT_HOTSPOT_PASSWORD must be 8-63 characters");
static_assert(sizeof(DEFAULT_DEVICE_ID) >= 2 && sizeof(DEFAULT_DEVICE_ID) <= DEVICE_ID_MAX + 1,
              "DEFAULT_DEVICE_ID must be 1-32 characters");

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

enum LpgLevel : uint8_t { LPG_NORMAL, LPG_LOW, LPG_CRITICAL };

// Ordered from least to most serious. Only the most serious one sounds.
enum Alarm : uint8_t { ALARM_NONE, ALARM_TILT, ALARM_GAS };

// How each alarm sounds. `steps` are times in ms: on, off, on.
// They play at the start of every cycleMs, then it's quiet until the next
// cycle. The alarm LED flashes the same way.
struct BeepPattern {
  uint8_t count;       // How many steps are used
  uint16_t steps[3];
  uint32_t cycleMs;
};
const BeepPattern PATTERNS[] = {
  {0, {}, 1},                  // ALARM_NONE
  {3, {150, 150, 150}, 1000},  // ALARM_TILT: beep-beep every second
  {1, {100}, 200},             // ALARM_GAS: fast and nonstop
};

// Created in setupDisplay() once we know the LCD's address.
// Stays nullptr if there's no LCD, and Serial Monitor still works.
LiquidCrystal_I2C *lcd = nullptr;

// The receive callback runs in the WiFi task and loop() runs in another.
// The lock stops them from using the shared packet at the same time.
portMUX_TYPE packetLock = portMUX_INITIALIZER_UNLOCKED;
LpgPacket incoming;
bool hasIncoming = false;
volatile int wrongSizeLength = 0;  // Size of a packet that didn't match LpgPacket

LpgPacket latest;  // Last reading handled by loop()
bool hasReading = false;
bool isStale = false;
uint32_t lastReceivedMs = 0;
bool displayChanged = false;  // The LCD needs redrawing

uint8_t lpgLevel = LPG_NORMAL;
bool hasCylinder = true;
uint8_t activeAlarm = ALARM_NONE;
uint32_t alarmStartMs = 0;  // When the current alarm's pattern started
bool silenced = false;
uint32_t silencedMs = 0;

uint8_t espNowChannel = START_CHANNEL;  // Last known good channel
bool wifiConnecting = false;
bool wifiWasConnected = false;
uint32_t wifiAttemptMs = 0;

WiFiManager wifiManager;  // Runs the setup hotspot and page
Preferences prefs;        // Flash storage: its values survive a power cycle
String wifiSsid;          // Saved home WiFi. Empty = setup needed
String wifiPassword;
bool setupMode = false;       // True while the setup hotspot is open
bool setupAttempted = false;  // The user just submitted the setup page

// Device settings: saved on the setup page, or the defaults from CONFIG
String hotspotName;
String hotspotPassword;
// Typed on the setup page. Saved only once the WiFi on the same page works.
String pendingName;
String pendingPassword;
String pendingDeviceId;

WiFiClientSecure secureClient;
MQTTClient mqttClient(512);
String deviceId;  // Device setting: the web app knows the mother by this
bool clockStarted = false;
bool clockWaitShown = false;
bool mqttWasConnected = false;
bool mqttTried = false;
uint32_t mqttAttemptMs = 0;
uint64_t lastSentAtMs = 0;

bool hasPublishedReading = false;
uint32_t lastPublishedMs = 0;
uint8_t lastPublishedGas = ALERT_CLEAR;
uint8_t lastPublishedTilt = ALERT_CLEAR;
uint8_t lastPublishedLevel = LPG_NORMAL;

bool buttonReady = false;  // True once the button has been seen released
bool buttonPressed = false;
bool holdHintShown = false;
bool resetPromptShown = false;  // The LCD is asking to let go (5-15 s hold)
uint32_t buttonPressedMs = 0;

// ---------------------------- ESP-NOW ----------------------------

// Keep this callback short: it only copies the packet. loop() does the rest.
// The callback's first parameter changed in ESP32 core 3.x.
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onDataReceived(const esp_now_recv_info_t *info, const uint8_t *data, int length) {
#else
void onDataReceived(const uint8_t *mac, const uint8_t *data, int length) {
#endif
  if (length != sizeof(LpgPacket)) {  // Old firmware, or not one of our packets
    wrongSizeLength = length;
    return;
  }
  portENTER_CRITICAL(&packetLock);
  memcpy(&incoming, data, sizeof(incoming));
  hasIncoming = true;
  portEXIT_CRITICAL(&packetLock);
}

// Newer cores allow only channels 1-11 by default, so ask for 1-13.
void allowChannels1to13() {
  wifi_country_t country = {};
  memcpy(country.cc, "01", 2);  // "01" = no specific country
  country.schan = 1;
  country.nchan = 13;
  country.policy = WIFI_COUNTRY_POLICY_MANUAL;
  if (esp_wifi_set_country(&country) != ESP_OK) {
    Serial.println("[WIFI] WARNING: could not enable channels 1-13");
  }
}

uint8_t getChannel() {
  uint8_t channel = 0;
  wifi_second_chan_t second;
  esp_wifi_get_channel(&channel, &second);
  return channel;
}

// ------------------------- SETUP HOTSPOT -------------------------

// Rules for the Device settings. WiFiManager puts the saved name and ID
// straight into the page, and the ID goes into MQTT topics, so they only
// allow letters, numbers and a few safe symbols.
bool hasOnly(const String &text, size_t minLength, size_t maxLength, const char *symbols) {
  if (text.length() < minLength || text.length() > maxLength) return false;
  for (size_t i = 0; i < text.length(); i++) {
    char c = text[i];
    if (!isalnum((unsigned char)c) && (c == '\0' || strchr(symbols, c) == nullptr)) return false;
  }
  return true;
}

bool isValidHotspotName(const String &name) {
  return hasOnly(name, 1, HOTSPOT_NAME_MAX, " -_.");
}

bool isValidDeviceId(const String &id) {
  return hasOnly(id, 1, DEVICE_ID_MAX, "-_");
}

// 8-63 printable characters, as WPA2 needs
bool isValidHotspotPassword(const String &password) {
  if (password.length() < HOTSPOT_PASSWORD_MIN || password.length() > HOTSPOT_PASSWORD_MAX) {
    return false;
  }
  for (size_t i = 0; i < password.length(); i++) {
    if (password[i] < ' ' || password[i] > '~') return false;
  }
  return true;
}

// Reads the Device settings. Anything missing or broken uses the default.
void loadDeviceSettings() {
  hotspotName = prefs.getString("apName", DEFAULT_HOTSPOT_NAME);
  if (!isValidHotspotName(hotspotName)) hotspotName = DEFAULT_HOTSPOT_NAME;
  hotspotPassword = prefs.getString("apPass", DEFAULT_HOTSPOT_PASSWORD);
  if (!isValidHotspotPassword(hotspotPassword)) hotspotPassword = DEFAULT_HOTSPOT_PASSWORD;
  deviceId = prefs.getString("devId", DEFAULT_DEVICE_ID);
  if (!isValidDeviceId(deviceId)) deviceId = DEFAULT_DEVICE_ID;
}

bool hotspotUsesDefaults() {
  return hotspotName == DEFAULT_HOTSPOT_NAME || hotspotPassword == DEFAULT_HOTSPOT_PASSWORD;
}

// The Device settings, under the WiFi fields on the setup page. The section
// is open while the device ID is still the default, because it must be
// changed, and folded after that. WiFiManager draws each field as a label and
// an input box. The phone checks the rules before sending, and
// saveDeviceSettings() checks them again. oninvalid unfolds the section, so
// the phone can show which field is wrong even if it was folded. Otherwise
// Save would silently do nothing.
WiFiManagerParameter idReminder(
    "<p class='devnote'>Give this monitor its own <b>device ID</b> below before saving. "
    "Every new monitor starts with the same one.</p>");
WiFiManagerParameter hotspotReminder(
    "<p class='devnote opt'>The hotspot name or password is still the default. Changing them "
    "under <b>Device settings</b> is recommended.</p>");
WiFiManagerParameter settingsStartOpen("<details open><summary>Device settings</summary>");
WiFiManagerParameter settingsStart("<details><summary>Device settings</summary>");
WiFiManagerParameter hotspotNameField("apname", "Hotspot name", "", HOTSPOT_NAME_MAX,
    "required pattern='[A-Za-z0-9 _.\\-]+' title='Letters, numbers, spaces, - _ and . only' "
    "oninvalid='this.parentNode.open=true'");
WiFiManagerParameter hotspotPasswordField("appass", "Hotspot password", "", HOTSPOT_PASSWORD_MAX,
    "type='password' pattern='[ -~]{8,63}' title='8-63 characters' "
    "placeholder='Leave blank to keep it' autocomplete='new-password' "
    "oninvalid='this.parentNode.open=true'");
// (?!...) refuses the default ID
WiFiManagerParameter deviceIdField("devid", "Device ID", "", DEVICE_ID_MAX,
    "required pattern='(?!" DEFAULT_DEVICE_ID "$)[A-Za-z0-9_\\-]+' "
    "title='Your own ID, not " DEFAULT_DEVICE_ID ". Letters, numbers, - and _ only' "
    "autocapitalize='none' autocorrect='off' oninvalid='this.parentNode.open=true'");
WiFiManagerParameter settingsEnd(
    "<p class='hint'>A new hotspot name and password work from the next time the hotspot "
    "opens. After changing the device ID, link this monitor again in the web app.</p></details>");

// WiFiManager calls this when the setup page is sent, before testing the WiFi.
// Keep what was typed until the WiFi works, and empty the password box so the
// page never shows a password.
void onSetupFieldsSent() {
  pendingName = hotspotNameField.getValue();
  pendingPassword = hotspotPasswordField.getValue();
  pendingDeviceId = deviceIdField.getValue();
  hotspotPasswordField.setValue("", HOTSPOT_PASSWORD_MAX);
}

// Called once the WiFi from the same page works. A field that breaks the
// rules keeps its old value. Never print the password.
void saveDeviceSettings() {
  pendingName.trim();
  pendingDeviceId.trim();

  if (pendingName != hotspotName) {
    if (isValidHotspotName(pendingName) && prefs.putString("apName", pendingName) > 0) {
      hotspotName = pendingName;
      Serial.printf("[SETUP] Hotspot name: %s\n", hotspotName.c_str());
    } else {
      Serial.println("[SETUP] Hotspot name NOT changed: use 1-16 letters, numbers, spaces, - _ or .");
    }
  }

  if (pendingPassword.length() > 0) {  // Blank keeps the current password
    if (isValidHotspotPassword(pendingPassword) && prefs.putString("apPass", pendingPassword) > 0) {
      hotspotPassword = pendingPassword;
      Serial.println("[SETUP] Hotspot password changed");
    } else {
      Serial.println("[SETUP] Hotspot password NOT changed: use 8-63 characters");
    }
  }

  if (pendingDeviceId != deviceId) {
    if (pendingDeviceId != DEFAULT_DEVICE_ID && isValidDeviceId(pendingDeviceId) &&
        prefs.putString("devId", pendingDeviceId) > 0) {
      deviceId = pendingDeviceId;
      setCloudWill();  // So "offline" is reported for the new ID
      Serial.printf("[SETUP] Device ID: %s. Link it again in the web app.\n", deviceId.c_str());
    } else {
      Serial.println("[SETUP] Device ID NOT changed: use 1-32 letters, numbers, - or _, "
                     "and not the default");
    }
  }
  warnIfDefaultDeviceId();
  pendingPassword = "";
}

// The phone won't save the setup page with the default device ID, but a
// mother updated from older code keeps it until someone opens the page.
void warnIfDefaultDeviceId() {
  if (deviceId != DEFAULT_DEVICE_ID) return;
  Serial.println("[INFO] WARNING: still using the default device ID " DEFAULT_DEVICE_ID
                 ". Hold the reset button for 5 seconds and set her own on the setup page.");
}

// WiFiManager calls this when the user submits the setup page.
void onSetupSubmitted() {
  setupAttempted = true;
  Serial.println("[SETUP] Testing the WiFi details...");
}

// WiFiManager calls this ONLY after the new WiFi details work, so a mistyped
// password is never saved. Never print the password.
void onSetupConnected() {
  // Read the details that just worked. A name or password that fills its whole
  // field has no end marker (\0), so copy each one into a slightly bigger buffer.
  wifi_config_t config = {};
  esp_wifi_get_config(WIFI_IF_STA, &config);
  char ssid[sizeof(config.sta.ssid) + 1] = {};
  char password[sizeof(config.sta.password) + 1] = {};
  memcpy(ssid, config.sta.ssid, sizeof(config.sta.ssid));
  memcpy(password, config.sta.password, sizeof(config.sta.password));
  wifiSsid = ssid;
  wifiPassword = password;

  // Save the name last, and only if the password was saved. Open networks have
  // no password.
  bool passwordSaved = prefs.putString("pass", wifiPassword) > 0 || wifiPassword.length() == 0;
  if (!passwordSaved || prefs.putString("ssid", wifiSsid) == 0) {
    Serial.println("[SETUP] ERROR: could not save. Setup will be needed after a restart.");
  } else {
    Serial.printf("[SETUP] Connected. Saved WiFi: %s\n", wifiSsid.c_str());
  }
  saveDeviceSettings();
}

// WiFiManager also has pages for uploading firmware, erasing settings and more.
// Hiding their buttons isn't enough, so we block the addresses too.
// WiFiManager calls this before adding its own pages, so our rules come first.
void blockExtraPages() {
  const char *pages[] = {"/update", "/u", "/erase", "/restart", "/exit",
                         "/close", "/info", "/param", "/paramsave"};
  for (const char *page : pages) {
    wifiManager.server->on(page, []() {
      wifiManager.server->send(404, "text/plain", "Not found");
    });
  }
}

// The setup page's look (SETUP_PAGE_STYLE and SETUP_PAGE_INTRO) is at the
// end of this file. Arduino's automatic function declarations get lost
// inside raw strings like those, so they must stay below every function.
extern const char SETUP_PAGE_STYLE[];
extern const char SETUP_PAGE_INTRO[];

// Must run BEFORE esp_now_init(), because WiFiManager changes the radio mode.
void startSetupHotspot() {
  // Device settings under the WiFi fields, filled in with the current values.
  // The password box stays empty: blank keeps the current password.
  hotspotNameField.setValue(hotspotName.c_str(), HOTSPOT_NAME_MAX);
  deviceIdField.setValue(deviceId.c_str(), DEVICE_ID_MAX);
  bool idIsDefault = deviceId == DEFAULT_DEVICE_ID;  // Must be changed
  if (idIsDefault) wifiManager.addParameter(&idReminder);
  if (hotspotUsesDefaults()) wifiManager.addParameter(&hotspotReminder);  // Optional
  wifiManager.addParameter(idIsDefault ? &settingsStartOpen : &settingsStart);
  wifiManager.addParameter(&hotspotNameField);
  wifiManager.addParameter(&hotspotPasswordField);
  wifiManager.addParameter(&deviceIdField);
  wifiManager.addParameter(&settingsEnd);
  wifiManager.setSaveParamsCallback(onSetupFieldsSent);

  const char *menu[] = {"custom", "wifi"};  // Our intro, then only the WiFi button
  wifiManager.setMenu(menu, 2);
  wifiManager.setCustomMenuHTML(SETUP_PAGE_INTRO);
  wifiManager.setCustomHeadElement(SETUP_PAGE_STYLE);  // Red and white design, at the end of this file
  wifiManager.setTitle("LPG Monitoring System");
  wifiManager.setDebugOutput(false);  // Keep WiFi details out of the log
  wifiManager.setConfigPortalBlocking(false);  // Let loop() keep running
  wifiManager.setSaveConnectTimeout(SETUP_CONNECT_SECONDS);
  wifiManager.setWiFiAPChannel(START_CHANNEL);
  wifiManager.setPreSaveConfigCallback(onSetupSubmitted);
  wifiManager.setSaveConfigCallback(onSetupConnected);
  wifiManager.setWebServerCallback(blockExtraPages);

  WiFi.mode(WIFI_AP_STA);
  wifiManager.startConfigPortal(hotspotName.c_str(), hotspotPassword.c_str());

  // WiFiManager turns station mode off here. Turn it back on, because the
  // child sends to the mother's STATION MAC.
  bool stationOn = WiFi.mode(WIFI_AP_STA);
  delay(100);
  allowChannels1to13();

  if (!stationOn || !wifiManager.getConfigPortalActive() || WiFi.softAPSSID() != hotspotName) {
    Serial.println("[SETUP] ERROR: the hotspot failed to start. Restarting...");
    delay(3000);
    ESP.restart();
  }

  setupMode = true;
  if (hotspotPassword == DEFAULT_HOTSPOT_PASSWORD) {  // The default is no secret
    Serial.printf("[SETUP] Join the hotspot \"%s\", password %s\n", hotspotName.c_str(),
                  DEFAULT_HOTSPOT_PASSWORD);
  } else {
    Serial.printf("[SETUP] Join the hotspot \"%s\" with the password set on its setup page\n",
                  hotspotName.c_str());
  }
  Serial.println("[SETUP] If no page opens, go to http://192.168.4.1");
  showLines("Set up WiFi:", hotspotName.c_str());
}

void updateSetupHotspot() {
  // This can pause loop() while scanning or testing WiFi. The ESP-NOW callback
  // still runs, but readings may be missed when the radio changes channel.
  bool connected = wifiManager.process();

  if (connected) {
    setupMode = false;  // WiFiManager has closed the hotspot
    Serial.println("[SETUP] Done. Hotspot closed.");
  } else if (!wifiManager.getConfigPortalActive()) {
    Serial.println("[SETUP] The hotspot closed early. Restarting...");
    delay(500);
    ESP.restart();
  } else if (setupAttempted) {
    WiFi.disconnect();  // Stop trying. The hotspot stays open.
    Serial.println("[SETUP] Could not connect. Check the details and try again.");
  }
  setupAttempted = false;
}

// ----------------------------- WIFI ------------------------------

void startWifiAttempt() {
  Serial.printf("[WIFI] Connecting to %s...\n", wifiSsid.c_str());
  WiFi.begin(wifiSsid.c_str(), wifiPassword.c_str());
  wifiConnecting = true;
  wifiAttemptMs = millis();
}

// After setup, this never waits for WiFi, so readings still work when the
// router is off. We handle retries ourselves because constant scanning keeps
// changing the channel, which would interrupt ESP-NOW.
void updateWifi() {
  if (setupMode) {
    updateSetupHotspot();
    return;
  }

  if (WiFi.status() == WL_CONNECTED) {
    uint8_t channel = getChannel();
    if (!wifiWasConnected || channel != espNowChannel) {
      Serial.printf("[WIFI] Connected, IP %s, channel %u\n",
                    WiFi.localIP().toString().c_str(), channel);
    }
    espNowChannel = channel;  // The router decides the channel
    wifiWasConnected = true;
    wifiConnecting = false;
    return;
  }

  if (wifiWasConnected) {
    wifiWasConnected = false;
    Serial.println("[WIFI] Connection lost");
    startWifiAttempt();
  } else if (wifiConnecting && millis() - wifiAttemptMs >= WIFI_ATTEMPT_MS) {
    WiFi.disconnect();  // Stop scanning so ESP-NOW can use one channel
    wifiConnecting = false;
    Serial.printf("[WIFI] Not connected. ESP-NOW stays on channel %u. Will retry.\n",
                  espNowChannel);
  } else if (!wifiConnecting && millis() - wifiAttemptMs >= WIFI_RETRY_MS) {
    startWifiAttempt();
  }

  // Between attempts, stay on the last known good channel
  if (!wifiConnecting && getChannel() != espNowChannel) {
    esp_wifi_set_channel(espNowChannel, WIFI_SECOND_CHAN_NONE);
  }
}

// ----------------------------- CLOUD -----------------------------

String topicPath(const char *name) {
  return "smartlpg/v1/devices/" + deviceId + "/" + name;
}

bool isClockSynced() {
  return time(nullptr) >= JAN_1_2024;
}

bool publishJson(const char *topicName, const JsonDocument &payload, bool retained) {
  String message;
  serializeJson(payload, message);
  bool sent = mqttClient.publish(topicPath(topicName), message, retained, 1);
  Serial.printf("[MQTT] %s %s: %s\n", sent ? "Published" : "Could not publish", topicName,
                message.c_str());
  return sent;
}

// If the mother drops off without saying goodbye, the broker reports her
// offline. Set again when the device ID changes on the setup page.
void setCloudWill() {
  mqttClient.setWill(topicPath(CONNECTION_TOPIC).c_str(), "{\"connection\":\"offline\"}", true, 1);
}

void setupCloud() {
  Serial.printf("[INFO] Device ID: %s\n", deviceId.c_str());
  if (!setupMode) warnIfDefaultDeviceId();  // In setup, the page asks for a new one

  secureClient.setInsecure();  // No root certificate: still encrypted, but the broker isn't verified
  secureClient.setConnectionTimeout(MQTT_TIMEOUT_MS);  // The 30 s default would freeze loop() while the internet is down
  secureClient.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
  mqttClient.begin(MQTT_HOST, MQTT_PORT, secureClient);
  mqttClient.setKeepAlive(MQTT_KEEP_ALIVE_S);
  mqttClient.setTimeout(MQTT_TIMEOUT_MS);
  setCloudWill();
}

void connectMqtt() {
  mqttTried = true;
  mqttAttemptMs = millis();
  if (!mqttClient.connect(deviceId.c_str(), MQTT_USERNAME, MQTT_PASSWORD)) {
    mqttAttemptMs = millis();  // Count the wait from the end, so loop() runs freely between slow attempts
    Serial.printf("[MQTT] Could not connect to %s:%u (error %d, return code %d). Will retry.\n",
                  MQTT_HOST, MQTT_PORT, (int)mqttClient.lastError(), (int)mqttClient.returnCode());
    return;
  }
  mqttWasConnected = true;
  Serial.printf("[MQTT] Connected as %s\n", deviceId.c_str());

  JsonDocument online;
  online["connection"] = "online";
  publishJson(CONNECTION_TOPIC, online, true);
}

// Waits while the setup hotspot is open, so a slow connect can't stall the setup page.
void updateCloud() {
  if (setupMode || WiFi.status() != WL_CONNECTED) return;

  if (!clockStarted) {
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    clockStarted = true;
  }
  if (!isClockSynced()) {
    if (!clockWaitShown) {
      Serial.println("[TIME] Waiting for NTP...");
      clockWaitShown = true;
    }
    return;
  }

  if (mqttClient.connected()) {
    mqttClient.loop();
    return;
  }

  if (mqttWasConnected) {
    mqttWasConnected = false;
    Serial.println("[MQTT] Connection lost");
  }
  if (!mqttTried || millis() - mqttAttemptMs >= MQTT_RETRY_MS) connectMqtt();
}

const char *gasStatus(uint8_t state) {
  switch (state) {
    case ALERT_CLEAR: return "normal";
    case ALERT_ALARM: return "alarm";
    default: return "unknown";
  }
}

const char *levelName(uint8_t level) {
  switch (level) {
    case LPG_LOW: return "low";
    case LPG_CRITICAL: return "critical";
    default: return "normal";
  }
}

bool hasTiltAngle(uint8_t state) {
  return state == ALERT_CLEAR || state == ALERT_ALARM;
}

// Always later than the last one, so sentAt can identify each message
String nextSentAt() {
  timeval now;
  gettimeofday(&now, nullptr);
  uint64_t nowMs = (uint64_t)now.tv_sec * 1000 + now.tv_usec / 1000;
  lastSentAtMs = max(nowMs, lastSentAtMs + 1);

  time_t seconds = lastSentAtMs / 1000;
  tm utc;
  gmtime_r(&seconds, &utc);
  char text[32];
  size_t length = strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S", &utc);
  snprintf(text + length, sizeof(text) - length, ".%03dZ", (int)(lastSentAtMs % 1000));
  return text;
}

double roundTo(double value, int decimals) {
  double scale = pow(10, decimals);
  return round(value * scale) / scale;
}

void buildPayload(const LpgPacket &packet, JsonDocument &payload) {
  payload["sentAt"] = nextSentAt();
  if (!isnan(packet.weight_kg) && hasCylinder) {  // A lifted cylinder isn't an empty one
    payload["weight"]["totalKg"] = roundTo(max(0.0f, packet.weight_kg), 3);
  }
  payload["weight"]["level"] = levelName(lpgLevel);
  payload["gas"]["status"] = gasStatus(packet.gas);
  if (hasTiltAngle(packet.tilt)) {
    payload["tilt"]["angleDeg"] = roundTo(packet.tilt_deg, 1);
    payload["tilt"]["status"] = packet.tilt == ALERT_ALARM ? "tilted" : "flat";
  }
}

// A reading that can't be sent stays due, so the next one (about 3 s later) tries again.
void publishReadingIfDue(const LpgPacket &packet) {
  bool changed = packet.gas != lastPublishedGas || packet.tilt != lastPublishedTilt ||
                 lpgLevel != lastPublishedLevel;
  bool due = !hasPublishedReading || changed || millis() - lastPublishedMs >= CLOUD_INTERVAL_MS;
  if (!due || !mqttClient.connected() || !isClockSynced()) return;

  JsonDocument payload;
  buildPayload(packet, payload);
  if (!publishJson(TELEMETRY_TOPIC, payload, false)) return;

  hasPublishedReading = true;
  lastPublishedMs = millis();
  lastPublishedGas = packet.gas;
  lastPublishedTilt = packet.tilt;
  lastPublishedLevel = lpgLevel;
}

// ----------------------------- ALARMS ----------------------------

const char *alarmText(uint8_t alarm) {
  switch (alarm) {
    case ALARM_GAS: return "GAS LEAK!";
    case ALARM_TILT: return "TILTED!";
    default: return "none";
  }
}

void setBuzzer(bool on) {
  digitalWrite(BUZZER_PIN, on == BUZZER_ACTIVE_HIGH ? HIGH : LOW);
}

// True while the alarm's pattern is in an "on" step.
bool patternOn(uint8_t alarm, uint32_t elapsedMs) {
  const BeepPattern &pattern = PATTERNS[alarm];
  uint32_t position = elapsedMs % pattern.cycleMs;
  for (uint8_t i = 0; i < pattern.count; i++) {
    if (position < pattern.steps[i]) return i % 2 == 0;  // Even steps are "on"
    position -= pattern.steps[i];
  }
  return false;  // Quiet for the rest of the cycle
}

// The most serious alarm in the latest reading. If the child stops sending,
// its last alarms stay on, so a gas leak isn't hidden by a lost signal.
// Low and critical LPG don't sound: the LCD's days left and the web app show them.
uint8_t findAlarm() {
  if (!hasReading) return ALARM_NONE;
  if (latest.gas == ALERT_ALARM) return ALARM_GAS;
  if (latest.tilt == ALERT_ALARM) return ALARM_TILT;
  return ALARM_NONE;
}

void updateAlarm() {
  uint8_t alarm = findAlarm();
  if (alarm != activeAlarm) {
    if (alarm == ALARM_NONE) {
      Serial.println("[ALARM] All clear");
    } else {
      Serial.printf("[ALARM] %s\n", alarmText(alarm));
    }
    activeAlarm = alarm;
    alarmStartMs = millis();  // Start the new pattern with a beep
    silenced = false;         // A different alarm always sounds
    displayChanged = true;
  }

  if (silenced && millis() - silencedMs >= SILENCE_MS) {
    silenced = false;
    alarmStartMs = millis();
    Serial.println("[ALARM] Silence over: still active");
  }
  setBuzzer(!silenced && patternOn(activeAlarm, millis() - alarmStartMs));
}

void silenceAlarm() {
  if (activeAlarm == ALARM_NONE) {
    Serial.println("[BUTTON] No alarm to silence. Hold 5 seconds, then let go, to reset the WiFi.");
    return;
  }
  silenced = true;
  silencedMs = millis();
  Serial.printf("[BUTTON] %s silenced for %lu minutes\n", alarmText(activeAlarm),
                (unsigned long)(SILENCE_MS / 60000));
}

// ------------------------- BUTTON AND LEDS -----------------------

// Erases the saved WiFi, or everything she saved, then restarts. With no
// saved WiFi, she opens the setup hotspot.
void resetAndRestart(bool everything) {
  setBuzzer(false);
  if (everything) {
    Serial.println("[BUTTON] Restoring the default hotspot name, password and device ID, "
                   "erasing the saved WiFi and restarting...");
    showLines("Reset all", "Restarting...");
    prefs.clear();  // WiFi and Device settings. The child keeps its own settings.
  } else {
    Serial.println("[BUTTON] Erasing the saved WiFi and restarting...");
    showLines("WiFi reset", "Restarting...");
    prefs.remove("ssid");
    prefs.remove("pass");
  }
  delay(1000);
  ESP.restart();
}

// Tap to silence the buzzer. Hold for 5 seconds, then let go, to erase the
// saved WiFi and open the setup hotspot. Keep holding until 15 seconds to also
// restore the default hotspot name, password and device ID.
void checkResetButton() {
  if (digitalRead(RESET_BUTTON_PIN) == HIGH) {  // Released
    if (buttonPressed) {
      uint32_t heldMs = millis() - buttonPressedMs;
      if (heldMs >= TAP_MIN_MS && heldMs < TAP_MAX_MS) silenceAlarm();
      if (heldMs >= RESET_HOLD_MS) resetAndRestart(false);
    }
    buttonReady = true;
    buttonPressed = false;
    return;
  }
  // Ignore a button held since startup, so it can't cause repeated resets
  if (!buttonReady) return;

  if (!buttonPressed) {
    buttonPressed = true;
    buttonPressedMs = millis();
    holdHintShown = false;
    resetPromptShown = false;
    return;
  }

  uint32_t heldMs = millis() - buttonPressedMs;
  if (heldMs >= FULL_RESET_MS) resetAndRestart(true);
  if (heldMs >= RESET_HOLD_MS && !resetPromptShown) {
    resetPromptShown = true;  // Also stops refreshDisplay() from drawing over it
    Serial.println("[BUTTON] Let go now to reset the WiFi, or keep holding until "
                   "15 seconds to reset everything");
    showLines("Release: WiFi", "15 s: reset all");
  } else if (heldMs >= TAP_MAX_MS && !holdHintShown) {
    holdHintShown = true;
    Serial.println("[BUTTON] Keep holding for 5 seconds to reset the WiFi");
  }
}

// Status LED (GPIO2) shows the WiFi: fast blink = setup hotspot open,
// slow blink = no WiFi, on = connected.
// Alarm LED (GPIO25) flashes in time with the buzzer during a gas or tilt
// alarm, and keeps flashing while the buzzer is silenced. Otherwise it's off.
void updateLeds() {
  bool wifiOn;
  if (setupMode) {
    wifiOn = (millis() / 200) % 2;
  } else if (WiFi.status() == WL_CONNECTED) {
    wifiOn = true;
  } else {
    wifiOn = (millis() / 1000) % 2;
  }
  digitalWrite(STATUS_LED_PIN, wifiOn ? HIGH : LOW);

  bool alarmLedOn = patternOn(activeAlarm, millis() - alarmStartMs);  // Off for ALARM_NONE
  digitalWrite(ALARM_LED_PIN, alarmLedOn ? HIGH : LOW);
}

// ---------------------------- DISPLAY ----------------------------

// Returns the LCD's I2C address, or 0 if none is found. LCD backpacks use
// 0x20-0x27 or 0x38-0x3F, so we don't need to hard-code the address.
uint8_t findLcdAddress() {
  for (uint8_t address = 0x20; address <= 0x3F; address++) {
    if (address == 0x28) address = 0x38;  // Skip addresses LCDs don't use
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) return address;
  }
  return 0;
}

// Pads each line to 16 characters so old text doesn't stay on screen.
void showLines(const char *line1, const char *line2) {
  if (lcd == nullptr) return;  // No LCD: use Serial Monitor only
  char padded[17];
  snprintf(padded, sizeof(padded), "%-16s", line1);
  lcd->setCursor(0, 0);
  lcd->print(padded);
  snprintf(padded, sizeof(padded), "%-16s", line2);
  lcd->setCursor(0, 1);
  lcd->print(padded);
}

void setupDisplay() {
  Wire.begin(LCD_SDA_PIN, LCD_SCL_PIN);
  uint8_t address = findLcdAddress();
  if (address == 0) {
    Serial.println("[LCD] Not found. Check the wiring, then restart. Using Serial only.");
    return;
  }
  Serial.printf("[LCD] Found at 0x%02X\n", address);
  lcd = new LiquidCrystal_I2C(address, 16, 2);
  lcd->init();
  lcd->backlight();
  showLines("LPG Monitor", "Waiting...");
}

// ---------------------------- READINGS ---------------------------

const char *gasText(uint8_t state) {
  switch (state) {
    case ALERT_CLEAR: return "ok";
    case ALERT_ALARM: return "ALARM";
    case ALERT_NOT_READY: return "warming up";
    default: return "unknown";
  }
}

const char *tiltText(uint8_t state) {
  switch (state) {
    case ALERT_CLEAR: return "ok";
    case ALERT_ALARM: return "ALARM";
    case ALERT_NOT_READY: return "upright not saved";
    case ALERT_NO_SENSOR: return "no sensor";
    default: return "unknown";
  }
}

// Moves between normal, low and critical. A level ends only once the gas is
// clearly above its limit.
uint8_t nextLpgLevel(uint8_t level, float grams) {
  if (grams <= CRITICAL_LPG_G) return LPG_CRITICAL;
  if (level == LPG_CRITICAL && grams < CRITICAL_CLEAR_G) return LPG_CRITICAL;
  if (grams <= LOW_LPG_G) return LPG_LOW;
  if (level != LPG_NORMAL && grams < LOW_CLEAR_G) return LPG_LOW;
  return LPG_NORMAL;
}

void updateLpgLevel(const LpgPacket &packet) {
  // A scale error or a tilted cylinder gives a wrong weight: keep the last level
  if (isnan(packet.weight_kg) || packet.tilt == ALERT_ALARM) return;

  float grams = packet.weight_kg * 1000;
  bool cylinder = grams >= NO_CYLINDER_G;
  if (cylinder != hasCylinder) {
    Serial.println(cylinder ? "[LPG] Cylinder is back on the scale"
                            : "[LPG] No cylinder on the scale");
    hasCylinder = cylinder;
  }

  // A lifted cylinder isn't an empty one, so it doesn't count as low
  uint8_t level = cylinder ? nextLpgLevel(lpgLevel, grams) : (uint8_t)LPG_NORMAL;
  if (level == lpgLevel) return;
  if (level == LPG_CRITICAL) {
    Serial.printf("[LPG] CRITICAL: %.0f g left\n", grams);
  } else if (level == LPG_LOW) {
    Serial.printf("[LPG] LOW: %.0f g left\n", grams);
  } else if (cylinder) {
    Serial.printf("[LPG] Level OK: %.0f g\n", grams);
  }
  lpgLevel = level;
}

// True while readings can reach the web app
bool isOnline() {
  return WiFi.status() == WL_CONNECTED && mqttClient.connected();
}

// Line 1: the days of gas left, centred. Line 2 switches every LCD_SWAP_MS
// between the net weight, the child link and the cloud connection. During an
// alarm, every other turn shows the alarm: alarm, weight, alarm, child,
// alarm, WiFi.
void refreshDisplay() {
  if (!hasReading && !isStale) return;  // Keep the startup or setup message
  if (resetPromptShown) return;  // Keep the reset button's prompt until it's let go

  // Whole grams, as shown. While the child is disconnected, the weight and
  // days use the last weight it sent.
  bool hasWeight = hasReading && !isnan(latest.weight_kg) && hasCylinder;
  long grams = hasWeight ? min(9999L, lroundf(max(0.0f, latest.weight_kg * 1000))) : 0;

  char text[17];
  if (!hasReading) {
    snprintf(text, sizeof(text), "No reading yet");
  } else if (isnan(latest.weight_kg)) {
    snprintf(text, sizeof(text), "Scale error");
  } else if (!hasCylinder) {
    snprintf(text, sizeof(text), "No cylinder");
  } else {
    int days = min(FULL_DAYS, (int)floorf(grams * FULL_DAYS / FULL_LPG_G));
    snprintf(text, sizeof(text), days == 1 ? "%d day left" : "%d days left", days);
  }
  char line1[17];
  snprintf(line1, sizeof(line1), "%*s%s", (16 - (int)strlen(text)) / 2, "", text);

  char weight[17];  // Exactly 16 characters, e.g. "NET WEIGHT: 500g"
  if (hasWeight) {
    snprintf(weight, sizeof(weight), "NET WEIGHT:%4ldg", grams);
  } else {
    snprintf(weight, sizeof(weight), "NET WEIGHT:  --");
  }

  uint32_t turn = millis() / LCD_SWAP_MS;
  uint32_t item = (activeAlarm != ALARM_NONE ? turn / 2 : turn) % 3;
  const char *line2;
  if (activeAlarm != ALARM_NONE && turn % 2 == 0) {
    line2 = alarmText(activeAlarm);
  } else if (item == 0) {
    line2 = weight;
  } else if (item == 1) {
    line2 = isStale ? "Child:Disconnect" : "Child: Connected";
  } else {
    line2 = isOnline() ? "WiFi: Online" : "WiFi: Offline";
  }
  showLines(line1, line2);
}

void handleReading(const LpgPacket &packet) {
  lastReceivedMs = millis();

  // The child's channel search can send the same reading more than once
  bool duplicate = hasReading && packet.seq == latest.seq &&
                   packet.uptime_ms == latest.uptime_ms;
  if (duplicate && !isStale) return;

  if (isStale && hasReading) Serial.println("[DATA] Readings are arriving again");
  if (hasReading && packet.uptime_ms < latest.uptime_ms) {
    Serial.println("[DATA] The child restarted");
  } else if (hasReading && packet.seq > latest.seq + 1) {
    Serial.printf("[DATA] Missed %lu reading(s)\n",
                  (unsigned long)(packet.seq - latest.seq - 1));
  }

  latest = packet;
  hasReading = true;
  isStale = false;
  updateLpgLevel(packet);
  displayChanged = true;

  char tiltInfo[32];
  if (isnan(packet.tilt_deg)) {
    snprintf(tiltInfo, sizeof(tiltInfo), "%s", tiltText(packet.tilt));
  } else {
    snprintf(tiltInfo, sizeof(tiltInfo), "%s (%.0f deg)", tiltText(packet.tilt), packet.tilt_deg);
  }
  Serial.printf("[RECV] ch=%u seq=%lu weight=%.3f kg gas=%s tilt=%s child_uptime=%lu ms\n",
                getChannel(), (unsigned long)packet.seq, packet.weight_kg,
                gasText(packet.gas), tiltInfo, (unsigned long)packet.uptime_ms);

  publishReadingIfDue(packet);
}

void checkForStaleData() {
  if (isStale || millis() - lastReceivedMs < STALE_AFTER_MS) return;
  isStale = true;
  Serial.printf("[DATA] WARNING: no readings for %lu seconds\n",
                (unsigned long)(STALE_AFTER_MS / 1000));
  displayChanged = true;
}

// ------------------------- SETUP AND LOOP ------------------------

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== LPG MOTHER ===");
  pinMode(BUZZER_PIN, OUTPUT);
  setBuzzer(false);
  pinMode(ALARM_LED_PIN, OUTPUT);
  digitalWrite(ALARM_LED_PIN, LOW);
  pinMode(RESET_BUTTON_PIN, INPUT_PULLUP);
  pinMode(STATUS_LED_PIN, OUTPUT);

  // Let the LCD's separate power supply settle before starting the LCD
  Serial.printf("[LCD] Waiting %lu ms for the LCD to power up...\n",
                (unsigned long)LCD_POWER_UP_MS);
  delay(LCD_POWER_UP_MS);
  setupDisplay();

  // A short beep at startup shows that the buzzer works
  setBuzzer(true);
  delay(100);
  setBuzzer(false);

  // Load the saved home WiFi, if there is one, and the Device settings
  if (!prefs.begin("lpg-mother", false)) {
    Serial.println("[ERROR] Could not open the saved settings");
  }
  if (prefs.isKey("ssid")) {
    wifiSsid = prefs.getString("ssid", "");
    wifiPassword = prefs.getString("pass", "");
  }
  loadDeviceSettings();

  // Must come before WiFi.mode(). It stops the WiFi library from saving
  // untested details to flash. onSetupConnected() saves them once they work.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);  // updateWifi() handles retries
  WiFi.setSleep(false);          // WiFi power saving can make us miss packets
  delay(100);
  allowChannels1to13();
  esp_wifi_set_channel(START_CHANNEL, WIFI_SECOND_CHAN_NONE);

  Serial.printf("[INFO] Station MAC: %s\n", WiFi.macAddress().c_str());
  Serial.printf("[INFO] Channel: %u, saved WiFi: %s\n", getChannel(),
                wifiSsid.length() > 0 ? wifiSsid.c_str() : "none");

  if (wifiSsid.length() == 0) startSetupHotspot();  // Must be before ESP-NOW

  if (esp_now_init() != ESP_OK) {
    showLines("ESP-NOW ERROR", "Restart mother");
    while (true) {
      Serial.println("[ERROR] ESP-NOW failed to start. Restart the board.");
      delay(3000);
    }
  }
  esp_now_register_recv_cb(onDataReceived);
  setupCloud();

  lastReceivedMs = millis();
  if (!setupMode) startWifiAttempt();
}

void loop() {
  updateWifi();
  updateCloud();
  checkResetButton();

  // Copy the packet inside the lock, then handle it outside the lock
  LpgPacket packet;
  bool received = false;
  portENTER_CRITICAL(&packetLock);
  if (hasIncoming) {
    packet = incoming;
    hasIncoming = false;
    received = true;
  }
  portEXIT_CRITICAL(&packetLock);

  if (received) handleReading(packet);

  int wrongSize = wrongSizeLength;
  if (wrongSize != 0) {
    wrongSizeLength = 0;
    Serial.printf("[DATA] Ignored a %d-byte packet (expected %u). Upload the latest "
                  "child.ino and mother.ino.\n", wrongSize, (unsigned)sizeof(LpgPacket));
  }
  checkForStaleData();

  updateAlarm();
  updateLeds();

  // Redraw every LCD_SWAP_MS so line 2 switches
  static uint32_t lcdTurn = 0;
  uint32_t turn = millis() / LCD_SWAP_MS;
  if (turn != lcdTurn) {
    lcdTurn = turn;
    displayChanged = true;
  }
  if (displayChanged) {
    displayChanged = false;
    refreshDisplay();
  }
  delay(10);
}

// ------------------------ SETUP PAGE LOOK ------------------------
// Keep this section LAST. Arduino's automatic function declarations get lost
// inside raw strings, which would break any function placed after them.
// Look of the WiFi setup page (the "LPG-Connectivity" hotspot). WiFiManager
// builds the page; these only restyle it and add an intro. The phone on the
// hotspot has no internet, so everything must be in here: no online fonts,
// images or frameworks. Keep it small: the mother is near her memory limit.

// Added to the <head> of every setup page, after WiFiManager's own style,
// so these rules win. The gas tank logo is an SVG drawn inside the CSS
// (%23 is "#" in a data URL). Main colours: --r red, --rl light red.
// The script at the end makes the WiFi name required: with it blank,
// WiFiManager skips the WiFi but still shows "Saved", and nothing is saved.
const char SETUP_PAGE_STYLE[] = R"rawliteral(<style>
:root{--r:#c62828;--rl:#fdecea}
body{margin:0;background:#f6f1f1;color:#333;font-family:-apple-system,'Segoe UI',Roboto,Arial,sans-serif}
button,input{font-family:inherit}
body::before{content:'LPG Monitoring System';display:block;padding:86px 16px 46px;color:#fff;font-size:1.35rem;font-weight:700;letter-spacing:.3px;
background:url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 40 56'><g fill='%23fff'><rect x='13' width='14' height='5' rx='1.5'/><rect x='17' y='5' width='6' height='4'/><path d='M10 9h20a8 8 0 0 1 8 8v31H2V17a8 8 0 0 1 8-8z'/><path d='M6 50h28v6H6z'/></g><path d='M2 22h36M2 42h36' stroke='%23c62828' stroke-width='2'/><text x='20' y='36' text-anchor='middle' font-family='Arial' font-weight='700' font-size='9' fill='%23c62828'>LPG</text></svg>") no-repeat 50% 18px/40px 56px,linear-gradient(135deg,#d32f2f,#8e1b1b)}
body::after{content:'Mother unit \00B7  WiFi setup';display:block;padding:4px 0 24px;color:#aaa;font-size:.75rem}
.wrap{display:block;box-sizing:border-box;width:calc(100% - 24px);min-width:0;max-width:420px;margin:-30px auto 14px;padding:22px 20px;background:#fff;border-radius:14px;box-shadow:0 6px 24px rgba(0,0,0,.1)}
.wrap:has(#s)::before{content:'Choose your WiFi network';display:block;margin-bottom:6px;font-size:1.1rem;font-weight:700}
h1{display:none}
h3{display:inline-block;margin:0 0 12px;padding:5px 12px;border-radius:20px;background:var(--rl);color:var(--r);font-size:.85rem}
h3::before{content:'Hotspot: ';font-weight:400}
.intro{margin:0;color:#555;line-height:1.5}
.steps{list-style:none;counter-reset:s;margin:14px 0 18px;padding:0}
.steps li{counter-increment:s;position:relative;margin:8px 0;padding:4px 0 4px 38px}
.steps li::before{content:counter(s);position:absolute;left:0;top:1px;width:26px;height:26px;line-height:26px;border-radius:50%;background:var(--r);color:#fff;text-align:center;font-size:.85rem;font-weight:700}
.note{margin:0 0 16px;color:#888;font-size:.8rem}
.wrap>div:not(.msg){display:flex;align-items:center;margin:8px 0;padding:0 8px 0 0;border:1px solid #eee;border-radius:10px}
.wrap>div:not(.msg):hover{border-color:var(--r);background:var(--rl)}
.wrap>div>a{flex:1;padding:13px 14px;color:#333;font-weight:600}
a:hover{color:var(--r);text-decoration:none}
.q{float:none}
label{display:block;margin:16px 0 6px;color:#555;font-size:.85rem;font-weight:600}
label[for=s]{font-size:0}
label[for=s]::after{content:'WiFi name';font-size:.85rem}
label[for=showpass]{display:inline;margin:0;font-weight:400;vertical-align:middle}
input{margin:0;padding:12px 14px;border:1px solid #ddd;border-radius:10px;background:#fafafa;font-size:1rem}
input:focus{outline:0;border-color:var(--r);background:#fff;box-shadow:0 0 0 3px rgba(198,40,40,.15)}
#p{margin-bottom:12px}
input[type=checkbox]{width:auto;margin:0 8px 0 2px;vertical-align:middle;accent-color:var(--r)}
button{background:var(--r);border-radius:10px;font-size:1.05rem;font-weight:600;line-height:2.8rem;box-shadow:0 3px 10px rgba(198,40,40,.3)}
button[name=refresh]{background:#fff;color:var(--r);border:2px solid var(--r);box-shadow:none;line-height:2.5rem}
hr{border:0;border-top:1px solid #eee;margin:18px 0}
hr+br,details br{display:none}
.devnote{margin:0 0 12px;padding:10px 12px;border-radius:10px;background:var(--rl);color:#8e1b1b;font-size:.85rem;line-height:1.4}
.devnote.opt{background:#f6f6f6;color:#555}
details{padding:0 14px;border:1px solid #eee;border-radius:10px}
details[open]{padding-bottom:14px}
summary{padding:13px 0;font-weight:600;cursor:pointer}
summary::marker{color:var(--r)}
details label{margin:12px 0 6px}
.hint{margin:12px 0 0;color:#888;font-size:.78rem;line-height:1.4}
.msg{margin:18px 0 4px;padding:14px 16px;border:0;border-left:4px solid #999;border-radius:10px;background:#f6f6f6;color:#444;line-height:1.5}
.msg.D{border-left-color:var(--r);background:var(--rl)}
.msg.S{border-left-color:#2e7d32;background:#eef7ee}
.wrap>.msg:first-child{margin-top:0}
</style>
<script>addEventListener('DOMContentLoaded',function(){var s=document.getElementById('s');if(s)s.required=true})</script>)rawliteral";

// Shown on the first page, above the "Configure WiFi" button.
const char SETUP_PAGE_INTRO[] = R"rawliteral(<p class='intro'>Connect this monitor to your home WiFi so its readings reach the web app.</p>
<ol class='steps'><li>Tap <b>Configure WiFi</b></li><li>Choose your home network</li><li>Enter its password, then tap <b>Save</b></li></ol>
<p class='note'>Only 2.4 GHz WiFi works. 5 GHz networks won't appear.</p>
)rawliteral";
