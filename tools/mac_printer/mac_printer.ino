// MAC PRINTER - flash this on the MOTHER once.
// It prints the mother's STATION MAC, ready to paste into child.ino.

#include <WiFi.h>

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);  // Station mode: the same mode mother.ino uses
  delay(500);           // Give the radio time to start
}

void loop() {
  uint8_t mac[6];
  WiFi.macAddress(mac);  // Station MAC (NOT softAPmacAddress)

  Serial.println();
  Serial.print("Mother station MAC: ");
  Serial.println(WiFi.macAddress());
  Serial.println("Paste this line into child.ino:");
  Serial.printf("const uint8_t MOTHER_MAC[6] = {0x%02X, 0x%02X, 0x%02X, 0x%02X, 0x%02X, 0x%02X};\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  delay(3000);
}
