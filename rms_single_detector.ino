#include <ESP_I2S.h>

#define PIN_I2S_SCK  14   // BCLK  -> mic SCK
#define PIN_I2S_WS   15   // LRCLK -> mic WS
#define PIN_I2S_SD   32   // DATA  <- mic SD

#define SAMPLE_RATE  16000
#define BUF_SAMPLES  512

I2SClass i2s;
int32_t raw[BUF_SAMPLES];

void setup() {
  Serial.begin(115200);
  delay(500);

  // setPins(bclk, ws, dout, din)  — dout is -1 because we only receive
  i2s.setPins(PIN_I2S_SCK, PIN_I2S_WS, -1, PIN_I2S_SD);

  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE,
                 I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO,
                 I2S_STD_SLOT_LEFT)) {
    Serial.println("I2S init failed");
    while (true) delay(1000);
  }
  Serial.println("I2S ready");
}

void loop() {
  size_t bytesRead = i2s.readBytes((char *)raw, sizeof(raw));
  int n = bytesRead / sizeof(int32_t);
  if (n == 0) return;

  double sumSq = 0;
  for (int i = 0; i < n; i++) {
    int32_t s = raw[i] >> 8;        // 24-bit sample sits in the top of a 32-bit word
    sumSq += (double)s * s;
  }
  int32_t rms = (int32_t)sqrt(sumSq / n);
  rms = rms >> 8;

  Serial.println(rms);
}
