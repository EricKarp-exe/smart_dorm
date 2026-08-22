#include <ESP_I2S.h>

// SETUP CONSTANTS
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
  Serial.println("\nI2S ready");
}

// LOOP CONSTANTS
#define RMS_THRESHOLD 1000
#define CLAP_COOLDOWN 5
#define COMMAND_WINDOW 310 // 31.25 is one second
#define LENGTH_FOR_PAUSE 60

int deaf_timer = 0; // 0 when not skipping

// Dealing with command chaining
int window = 0; // 0 when not recieveing commands
int command_chain[5];
int command_num = 0;

void loop() {

  // INPUT from here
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
          command_chain[command_num] = window; // can switch later to the window value to see how close together commands were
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



  if (window == 1) {
    // after command is inputed
    for (int i = 0; i < 5; i++) {
      Serial.printf("[%d]", command_chain[i]);
    }
    Serial.printf("\n");
  }

  if (window != 0) {
    window--;
  } 
}
