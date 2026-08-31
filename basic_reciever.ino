// RECIEVER

#include <WiFi.h>
#include <esp_now.h>

int command_chain[5];

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len != sizeof(command_chain)) return;
  memcpy(command_chain, data, sizeof(command_chain));

  for (int i = 0; i < 5; i++) Serial.printf("[%d]", command_chain[i]);
  Serial.printf("\n");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  WiFi.mode(WIFI_STA);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    while (true) delay(1000);
  }
  esp_now_register_recv_cb(onRecv);
  Serial.println("Receiver ready");
}

void loop() {}
