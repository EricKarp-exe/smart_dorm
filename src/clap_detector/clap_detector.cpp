#include <ESP_I2S.h>

#include <WiFi.h>
#include <esp_now.h>

// SETUP CONSTANTS
#define PIN_I2S_SCK 14  // BCLK  -> mic SCK
#define PIN_I2S_WS 15   // LRCLK -> mic WS
#define PIN_I2S_SD 32   // DATA  <- mic SD

#define SAMPLE_RATE 16000
#define BUF_SAMPLES 512

#define PEER_COUNT 2

I2SClass i2s;
int32_t raw[BUF_SAMPLES];

// 8c:94:df:4d:85:48
// 8c:94:df:68:c3:08

uint8_t peer[PEER_COUNT][6] = { { 0x8c, 0x94, 0xdf, 0x4d, 0x85, 0x48 }, { 0x8c, 0x94, 0xdf, 0x68, 0xc3, 0x08 } };  // broadcast peers

void setup() {
  Serial.begin(115200);
  delay(500);

  // ESPNOW from here
  WiFi.mode(WIFI_STA);
  esp_now_init();

  esp_now_peer_info_t p = {};

  for (int i = 0; i < PEER_COUNT; i++) {
    memcpy(p.peer_addr, peer[i], 6);
    p.channel = 0;  // use current wifi channel
    p.encrypt = false;
    esp_now_add_peer(&p);
  }
  // ESPNOW till here

  // SOUND RECIEVEING from here
  i2s.setPins(PIN_I2S_SCK, PIN_I2S_WS, -1, PIN_I2S_SD);

  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE,
                 I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO,
                 I2S_STD_SLOT_LEFT)) {
    Serial.println("I2S init failed");
    while (true) delay(1000);
  }
  Serial.println("\nI2S ready");
  // SOUND RECIEVEING till here
}

// LOOP CONSTANTS
#define RMS_THRESHOLD 1000 // Threshold for clap
#define CLAP_COOLDOWN 5
#define COMMAND_WINDOW 157  // 31.25 is one second
#define LENGTH_FOR_PAUSE 31

int deaf_timer = 0;  // 0 when not skipping

// Dealing with command chaining
#define ARR_LEN   5

int window = 0;  // 0 when not recieveing commands
int command_chain[ARR_LEN];
int command_num = 0;

const char* commands[] = {
                        "hard off",

                        "lights on",
                        "lights off",

                        "turn down",
                        "turn up",

                        "normal",
                        "romantic",
                        "epilepsy"
                        };

// there has to be a first clap before all of these
const int command_patterns[][5] = {
                        {1, 1, 1, 1, 1}, // hard off
// meant to be easy to use
                        {1, 1, 0, 0, 0}, // lights on
                        {1, 0, 1, 0, 0}, // lights off
// Control once on. similar to on off commands
                        {1, 0, 1, 1, 0}, // turn down
                        {1, 1, 1, 0, 0}, // turn up
// Light modes
                        {1, 1, 0, 1, 1}, // normal
                        {1, 0, 1, 0, 1}, // romantic
                        {1, 1, 1, 0, 1}, // epilepsy
};
#define NUM_SETS (sizeof(command_patterns) / sizeof(command_patterns[0]))

/*
 * Returns 1 if a and b have zeros in exactly the same positions
 * (the non-zero values themselves don't matter), otherwise 0.
 */
int same_zero_pattern(const int a[ARR_LEN], const int b[ARR_LEN]) {
    for (int j = 0; j < ARR_LEN; j++) {
        if ((a[j] == 0) != (b[j] == 0))
            return 0;
    }
    return 1;
}
 
/*
 * Returns the index (0-19) of the first array in sets that has zeros in the
 * same positions as target, or -1 if none match.
 */
int find_zero_pattern_match(const int target[ARR_LEN], const int sets[NUM_SETS][ARR_LEN]) {
    for (int i = 0; i < NUM_SETS; i++) {
        if (same_zero_pattern(target, sets[i]))
            return i;
    }
    return -1;
}

void send(const char* message) {
  esp_err_t r = esp_now_send(peer[0], (const uint8_t *)message, strlen(message) + 1);
  if (r != ESP_OK) Serial.printf("send failed: %d\n", r);
}

void command() {
  for (int i = 0; i < ARR_LEN; i++) {
    Serial.printf("[%d]", command_chain[i]);
  }
  Serial.printf("\n");

  int idx = find_zero_pattern_match(command_chain, command_patterns);

  if (idx < 0) {
    Serial.println("unknown command, ignoring");
    return;
  }

  Serial.printf("matched: %s\n", commands[idx]);
  send(commands[idx]);
}

void loop() {

  // INPUT from here
  size_t bytesRead = i2s.readBytes((char *)raw, sizeof(raw));
  int n = bytesRead / sizeof(int32_t);
  if (n == 0) return;

  double sumSq = 0;
  for (int i = 0; i < n; i++) {
    int32_t s = raw[i] >> 8;  // 24-bit sample sits in the top of a 32-bit word
    sumSq += (double)s * s;
  }
  int32_t rms = (int32_t)sqrt(sumSq / n);
  rms = rms >> 8;
  // INPUT till here


  if (deaf_timer == 0) {
    if (rms > RMS_THRESHOLD) {
      // When CLAP logic goes here

      deaf_timer = CLAP_COOLDOWN;

      if (window == 0) {
        Serial.printf("First CLAP\n");
        // if first clap
        window = COMMAND_WINDOW;
        command_num = 0;
        memset(command_chain, 0, sizeof(command_chain));
      } else {
        if (command_num == 5) {
          Serial.printf("no more than 5 commands\n");
        } else {
          Serial.printf("Command CLAP %d\n", window);
          command_chain[command_num] = window;  // can switch later to the window value to see how close together commands were
          command_num++;
        }
      }
    }
  } else {
    deaf_timer--;
  }

  // blank logic
  if (command_num != 0 && command_num < 5) {
    if ((command_chain[command_num - 1] != 0) && (command_chain[command_num - 1] - window > LENGTH_FOR_PAUSE)) {
      Serial.printf("Command BLANK %d\n", window);
      command_num++;
    }
  } else if (command_num == 0) {
    if (COMMAND_WINDOW - window > LENGTH_FOR_PAUSE) {
      Serial.printf("Command BLANK %d\n", window);
      command_num++;
    }
  }

  // command logic is inside the command function
  if (window == 1 || (window != 0 && command_num == ARR_LEN)) {
    command();
    window = 0;
  }

  if (window != 0) {
    window--;
  }
}