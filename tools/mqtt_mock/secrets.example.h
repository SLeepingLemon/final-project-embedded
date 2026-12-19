// Copy this file to secrets.h, fill it in, and never commit secrets.h (it's in .gitignore).
#pragma once

const char WIFI_SSID[] = "CHANGE-ME";      // 2.4 GHz only: the C3 can't join 5 GHz
const char WIFI_PASSWORD[] = "CHANGE-ME";

const char MQTT_HOST[] = "CHANGE-ME";      // EMQX Cloud deployment Overview: address, e.g. xxxx.ala.asia-southeast1.emqxsl.com
const char MQTT_USERNAME[] = "CHANGE-ME";  // EMQX Cloud Access Control > Authentication
const char MQTT_PASSWORD[] = "CHANGE-ME";
