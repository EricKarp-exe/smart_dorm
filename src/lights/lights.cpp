// RECEIVER

#include <WiFi.h>
#include <esp_now.h>
#include <FastLED.h>

#define PIN_WS2812B 27   // The ESP32 pin GPIO27 connected to WS2812B
#define NUM_PIXELS 150   // The number of LEDs (pixels) on WS2812B LED strip

#define DEFAULT_BRIGHTNESS 102   // ~40% of 255
#define BRIGHTNESS_STEP 51       // ~20% of 255

// --- Epilepsy mode tuning ---
#define FLASH_INTERVAL_MS 70     // time between flashes (lower = faster)
#define SEGMENT_SIZE 5           // pixels per color block (1 = every pixel different)
#define STROBE_CHANCE 25         // % chance a frame goes fully black for a strobe hit

// --- Romantic mode tuning ---
#define ROMANTIC_INTERVAL_MS 30  // time between steps (higher = slower)
#define BAND_SCALE 8             // higher = narrower bands (256 / BAND_SCALE = pixels per red+orange pair)


CRGB leds[NUM_PIXELS];

enum Mode { NORMAL, ROMANTIC, EPILEPSY };

struct Settings {
  Mode mode;
  uint8_t brightness;
};

Settings setting = { NORMAL, DEFAULT_BRIGHTNESS };
bool lightsOn = false;
bool needsRedraw = false;

// The ESP-NOW callback runs in the WiFi task, so it only queues the command.
// All the real work happens in loop().
struct Command { char text[32]; };
QueueHandle_t cmdQueue;

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  Command cmd;
  int n = min(len, (int)sizeof(cmd.text) - 1);
  memcpy(cmd.text, data, n);
  cmd.text[n] = '\0';
  xQueueSend(cmdQueue, &cmd, 0);  // never block the WiFi task
}

void handleCommand(const char *text) {
  Serial.println(text);

  if (strcmp(text, "hard off") == 0) {
    // turns everything off and clears settings
    setting = { NORMAL, DEFAULT_BRIGHTNESS };
    lightsOn = false;

  } else if (strcmp(text, "lights on") == 0) {
    lightsOn = true;

  } else if (strcmp(text, "lights off") == 0) {
    // turns lights off but keeps settings
    lightsOn = false;

  } else if (strcmp(text, "turn down") == 0) {
    setting.brightness = qsub8(setting.brightness, BRIGHTNESS_STEP);  // stops at 0
    FastLED.setBrightness(setting.brightness);

  } else if (strcmp(text, "turn up") == 0) {
    setting.brightness = qadd8(setting.brightness, BRIGHTNESS_STEP);  // stops at 255
    FastLED.setBrightness(setting.brightness);
  
  } else if (strcmp(text, "normal") == 0) {
    setting.mode = NORMAL;
    lightsOn = true;

  } else if (strcmp(text, "romantic") == 0) {
    setting.mode = ROMANTIC;
    lightsOn = true;

  } else if (strcmp(text, "epilepsy") == 0) {
    setting.mode = EPILEPSY;
    lightsOn = true;

  } else {
    Serial.printf("unknown command: %s\n", text);
    return;
  }

  needsRedraw = true;
}

void drawNormal() {
  fill_solid(leds, NUM_PIXELS, CRGB::White);

  FastLED.show();
}

void drawRomantic() {
  static uint32_t lastStep = 0;
  static uint8_t offset = 0;
  if (millis() - lastStep < ROMANTIC_INTERVAL_MS) return;
  lastStep = millis();
  offset++;  // wraps 255 -> 0 automatically, which keeps the wave seamless

  const CRGB deepRed = CRGB(255, 0, 10);
  const CRGB warmOrange = CRGB(255, 90, 0);

  for (int i = 0; i < NUM_PIXELS; i++) {
    // sin8 returns 0-255 in a smooth wave; subtracting offset moves it up the strip
    uint8_t wave = sin8(i * BAND_SCALE - offset);
    leds[i] = blend(deepRed, warmOrange, wave);
  }
  FastLED.show();
}

void drawEpilepsy() {
  static uint32_t lastFlash = 0;
  if (millis() - lastFlash < FLASH_INTERVAL_MS) return;
  lastFlash = millis();

  if (random8(100) < STROBE_CHANCE) {
    // occasional blackout frame makes it feel like a strobe
    FastLED.clear();
  } else {
    // blocks of random bright colors in varied shades
    for (int i = 0; i < NUM_PIXELS; i += SEGMENT_SIZE) {
      CRGB color = CHSV(random8(),          // any hue
                        random8(170, 255),  // mostly vivid, some paler shades
                        random8(140, 255)); // varied intensity
      fill_solid(&leds[i], min(SEGMENT_SIZE, NUM_PIXELS - i), color);
    }
  }
  FastLED.show();
}

void setup() {
  Serial.begin(115200);
  delay(500);

  // NEO_GRB -> GRB color order; 800 kHz is implied by WS2812B
  FastLED.addLeds<WS2812B, PIN_WS2812B, GRB>(leds, NUM_PIXELS);
  FastLED.setBrightness(setting.brightness);
  // FastLED.setMaxPowerInVoltsAndMilliamps(5, 6000);  // optional: match your supply
  FastLED.clear(true);
  random16_add_entropy(esp_random());  // different flash pattern each boot

  cmdQueue = xQueueCreate(8, sizeof(Command));

  WiFi.mode(WIFI_STA);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    while (true) delay(1000);
  }
  esp_now_register_recv_cb(onRecv);

  Serial.println("Receiver ready");
}

void loop() {
  Command cmd;
  while (xQueueReceive(cmdQueue, &cmd, 0) == pdTRUE) {
    handleCommand(cmd.text);
  }

  if (!lightsOn) {
    if (needsRedraw) {
      FastLED.clear(true);
      needsRedraw = false;
    }
    return;
  }

  switch (setting.mode) {
    case NORMAL:
      // static: only redraw when a command changed something
      if (needsRedraw) {
        drawNormal();
      }
      break;

    // animated modes run every loop and redraw on their own timers;
    // brightness changes get picked up on their next frame
    case ROMANTIC:
      drawRomantic();
      break;

    case EPILEPSY:
      drawEpilepsy();
      break;
  }

  needsRedraw = false;
}