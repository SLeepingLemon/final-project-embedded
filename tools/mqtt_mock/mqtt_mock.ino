// MOCK DEVICE (ESP32-C3): stands in for the real LPG device while it isn't here.
// Publishes to HiveMQ Cloud over TLS. MOCK DATA ONLY: never real readings.
//
// Before uploading: copy secrets.example.h to secrets.h and fill it in.
// Board: ESP32C3 Dev Module, USB CDC On Boot: Enabled.
// Serial Monitor: 115200 baud.

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <MQTT.h>
#include <ArduinoJson.h>
#include <time.h>
#include <sys/time.h>
#include "secrets.h"

// ===================== CONFIG: change these =====================
const char DEVICE_ID_OVERRIDE[] = "";  // e.g. "device-001". Empty = lpg-<this board's MAC>
// ================================================================

const uint16_t MQTT_PORT = 8883;
const int MQTT_KEEP_ALIVE_S = 60;
const uint32_t MQTT_RETRY_MS = 10000;
const uint32_t WIFI_DOT_MS = 500;
const uint32_t WIFI_RETRY_MS = 15000;  // Start a fresh attempt if not connected by then
const int MQTT_TIMEOUT_MS = 5000;  // HiveMQ Cloud is overseas: the 1 s default can miss a QoS 1 ack
const time_t JAN_1_2024 = 1704067200;

const char CONNECTION_TOPIC[] = "connection";
const char TELEMETRY_TOPIC[] = "telemetry";

const uint32_t READING_INTERVAL_MS = 5000;  // The real device sends every 300 s
const uint32_t GAS_WARMUP_MS = 60000;        // Same as the real child

// Mock values from the mother's Serial Monitor and README (LCD "320 g", test 17's 40 g = LOW)
const float NORMAL_KG = 0.320;
const float LOW_KG = 0.040;
const float FLAT_DEG = 1.6;
const float TILTED_DEG = 20.4;
const uint32_t MOCK_STEPS = 9;

// Same values as the mother's AlertState
enum AlertState : uint8_t {
  ALERT_CLEAR = 0,
  ALERT_ALARM = 1,
  ALERT_NOT_READY = 2,
  ALERT_NO_SENSOR = 3
};

struct MockReading {
  uint32_t seq;
  float weightKg;
  const char *level;
  uint8_t gas;   // AlertState
  uint8_t tilt;  // AlertState
  float tiltDeg;
};

// ISRG Root X1 (Let's Encrypt): the root HiveMQ Cloud's certificate chains to. Valid until 2035.
const char ROOT_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
)PEM";

WiFiClientSecure secureClient;
MQTTClient mqttClient(512);
String deviceId;

bool wifiWasConnected = false;
uint32_t wifiAttemptMs = 0;
uint32_t wifiDotMs = 0;
bool clockStarted = false;
bool clockWaitShown = false;
bool mqttWasConnected = false;
bool mqttTried = false;
uint32_t mqttAttemptMs = 0;

uint32_t lastSeq = 0;
bool hasPublishedReading = false;
uint32_t lastReadingMs = 0;
uint64_t lastSentAtMs = 0;

// ----------------------------- MQTT ------------------------------

String macDeviceId() {
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  mac.toLowerCase();
  return "lpg-" + mac;
}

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

void connectMqtt() {
  mqttTried = true;
  mqttAttemptMs = millis();
  if (!mqttClient.connect(deviceId.c_str(), MQTT_USERNAME, MQTT_PASSWORD)) {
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

void updateMqtt() {
  if (WiFi.status() != WL_CONNECTED) return;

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

// ----------------------------- WIFI ------------------------------

void startWifiAttempt() {
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  delay(3000);
  wifiAttemptMs = millis();
}

const char *wifiProblemText(wl_status_t status) {
  switch (status) {
    case WL_NO_SSID_AVAIL: return "network not found: check WIFI_SSID, 2.4 GHz only";
    case WL_CONNECT_FAILED: return "connect failed: check WIFI_PASSWORD";
    default: return "no answer yet";
  }
}

void showWifiProgress() {
  if (millis() - wifiDotMs >= WIFI_DOT_MS) {
    Serial.print(".");
    wifiDotMs = millis();
  }
  if (millis() - wifiAttemptMs >= WIFI_RETRY_MS) {
    Serial.printf("\n[WIFI] Not connected after %lu s (%s). Retrying", (unsigned long)(WIFI_RETRY_MS / 1000),
                  wifiProblemText(WiFi.status()));
    startWifiAttempt();
  }
}

void onWifiConnected() {
  Serial.printf("\n[WIFI] Connected, IP %s, channel %ld\n", WiFi.localIP().toString().c_str(),
                (long)WiFi.channel());
  if (!clockStarted) {
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    clockStarted = true;
  }
}

void updateWifi() {
  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected != wifiWasConnected) {
    wifiWasConnected = connected;
    if (connected) {
      onWifiConnected();
      return;
    }
    Serial.print("[WIFI] Connection lost. Reconnecting");
    wifiAttemptMs = millis();  // Gives the WiFi library's own reconnect the first chance
  }
  if (!connected) showWifiProgress();
}

// ------------------------- MOCK READINGS -------------------------

// The design's mock loop: steps 0-2 normal, 3-4 low, 5-6 gas alarm, 7-8 tilted
MockReading nextMockReading() {
  MockReading reading = {++lastSeq, NORMAL_KG, "normal", ALERT_CLEAR, ALERT_CLEAR, FLAT_DEG};
  uint32_t step = (reading.seq - 1) % MOCK_STEPS;
  if (step <= 2) {
    reading.weightKg += random(-5, 6) / 1000.0f;
  } else if (step <= 4) {
    reading.weightKg = LOW_KG;
    reading.level = "low";
  } else if (step <= 6) {
    reading.gas = ALERT_ALARM;
  } else {
    reading.tilt = ALERT_ALARM;
    reading.tiltDeg = TILTED_DEG;
  }
  if (millis() < GAS_WARMUP_MS) reading.gas = ALERT_NOT_READY;
  return reading;
}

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

const char *gasStatus(uint8_t state) {
  switch (state) {
    case ALERT_CLEAR: return "normal";
    case ALERT_ALARM: return "alarm";
    default: return "unknown";
  }
}

bool hasTiltAngle(uint8_t state) {
  return state == ALERT_CLEAR || state == ALERT_ALARM;
}

void printRecvLine(const MockReading &reading) {
  char tiltInfo[32];
  if (hasTiltAngle(reading.tilt)) {
    snprintf(tiltInfo, sizeof(tiltInfo), "%s (%.0f deg)", tiltText(reading.tilt), reading.tiltDeg);
  } else {
    snprintf(tiltInfo, sizeof(tiltInfo), "%s", tiltText(reading.tilt));
  }
  Serial.printf("[RECV] ch=%u seq=%lu weight=%.3f kg gas=%s tilt=%s child_uptime=%lu ms\n",
                (unsigned)WiFi.channel(), (unsigned long)reading.seq, reading.weightKg,
                gasText(reading.gas), tiltInfo, (unsigned long)millis());
}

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

// Rounded as a double, so the JSON shows 0.32 and not float noise like 0.319999993
double roundTo(double value, int decimals) {
  double scale = pow(10, decimals);
  return round(value * scale) / scale;
}

void buildPayload(const MockReading &reading, JsonDocument &payload) {
  payload["sentAt"] = nextSentAt();
  if (!isnan(reading.weightKg)) {
    payload["weight"]["totalKg"] = roundTo(max(0.0f, reading.weightKg), 3);
  }
  payload["weight"]["level"] = reading.level;
  payload["gas"]["status"] = gasStatus(reading.gas);
  if (hasTiltAngle(reading.tilt)) {
    payload["tilt"]["angleDeg"] = roundTo(reading.tiltDeg, 1);
    payload["tilt"]["status"] = reading.tilt == ALERT_ALARM ? "tilted" : "flat";
  }
}

void publishReading() {
  MockReading reading = nextMockReading();
  printRecvLine(reading);
  JsonDocument payload;
  buildPayload(reading, payload);
  publishJson(TELEMETRY_TOPIC, payload, false);
}

// ------------------------- SETUP AND LOOP ------------------------

// A reset drops the USB serial port, so its cause is only visible on the next boot
const char *lastResetText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_USB: return "USB (upload or reset button)";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "CRASH (panic)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "WATCHDOG (code stuck)";
    case ESP_RST_BROWNOUT: return "BROWNOUT (power dip)";
    default: return "other";
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);  // Lets USB CDC attach, so the first lines aren't lost
  Serial.println("\n=== LPG MOCK DEVICE (ESP32-C3): MOCK DATA ONLY ===");
  Serial.printf("[INFO] Last reset: %s (code %d)\n", lastResetText(), (int)esp_reset_reason());

  WiFi.mode(WIFI_STA);  // Before reading the MAC, so it isn't all zeros
  // The C3 Super Mini browns out or drops WiFi at full transmit power
  if (!WiFi.setTxPower(WIFI_POWER_8_5dBm)) Serial.println("[WIFI] WARNING: could not lower TX power");
  deviceId = strlen(DEVICE_ID_OVERRIDE) > 0 ? String(DEVICE_ID_OVERRIDE) : macDeviceId();
  Serial.printf("[INFO] Device ID: %s\n", deviceId.c_str());
  Serial.printf("[WIFI] Connecting to %s", WIFI_SSID);
  startWifiAttempt();

  secureClient.setCACert(ROOT_CA);
  mqttClient.begin(MQTT_HOST, MQTT_PORT, secureClient);
  mqttClient.setKeepAlive(MQTT_KEEP_ALIVE_S);
  mqttClient.setTimeout(MQTT_TIMEOUT_MS);
  mqttClient.setWill(topicPath(CONNECTION_TOPIC).c_str(), "{\"connection\":\"offline\"}", true, 1);
}

void loop() {
  updateWifi();
  updateMqtt();

  bool readingDue = !hasPublishedReading || millis() - lastReadingMs >= READING_INTERVAL_MS;
  if (readingDue && mqttClient.connected() && isClockSynced()) {
    hasPublishedReading = true;
    lastReadingMs = millis();
    publishReading();
  }
  delay(10);
}
