// TERMINAL: Bluetooth (Classic SPP) -> ESP-NOW bridge
//
// Pair with "espnow-bridge" from your computer, then open the serial port it creates,
// e.g. on macOS:  screen /dev/cu.espnow-bridge 115200
// The USB serial monitor accepts the same input.
//
// Plain lines are sent as ESP-NOW messages to the current target.
// Lines starting with '/' are bridge commands (type /help).

#include <WiFi.h>
#include <esp_now.h>
#include <BluetoothSerial.h>
#include <esp_spp_api.h>

#define PEER_COUNT 2
#define LINE_MAX 200      // ESP-NOW payload limit is 250 bytes
#define ALL_PEERS -1

BluetoothSerial BT;

// 8c:94:df:4d:85:48
// 8c:94:df:68:c3:08
uint8_t peer[PEER_COUNT][6] = { { 0x8c, 0x94, 0xdf, 0x4d, 0x85, 0x48 }, { 0x8c, 0x94, 0xdf, 0x68, 0xc3, 0x08 } };

int target = ALL_PEERS;  // index into peer[], or ALL_PEERS

// ESP-NOW callbacks run in the WiFi task, so they only queue events.
// Printing happens in loop().
struct Event {
  bool isRecv;           // true = incoming message, false = send status
  bool ok;
  uint8_t mac[6];
  char text[LINE_MAX + 1];
};
QueueHandle_t eventQueue;

// Writes to both the Bluetooth terminal and USB serial.
void out(const char *fmt, ...) {
  char buf[300];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  Serial.print(buf);
  if (BT.hasClient()) BT.print(buf);
}

void macToStr(const uint8_t *mac, char *str) {
  sprintf(str, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void onSent(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  Event e = {};
  e.isRecv = false;
  e.ok = (status == ESP_NOW_SEND_SUCCESS);
  memcpy(e.mac, info->des_addr, 6);
  xQueueSend(eventQueue, &e, 0);
}

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  Event e = {};
  e.isRecv = true;
  memcpy(e.mac, info->src_addr, 6);
  int n = min(len, LINE_MAX);
  memcpy(e.text, data, n);
  e.text[n] = '\0';
  xQueueSend(eventQueue, &e, 0);
}

void btCallback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param) {
  if (event == ESP_SPP_SRV_OPEN_EVT) Serial.println("BT client connected");
  if (event == ESP_SPP_CLOSE_EVT) Serial.println("BT client disconnected");
}

void sendTo(int idx, const char *message) {
  char mac[18];
  macToStr(peer[idx], mac);
  esp_err_t r = esp_now_send(peer[idx], (const uint8_t *)message, strlen(message) + 1);
  if (r == ESP_OK) out("-> [%d] %s: %s\r\n", idx, mac, message);
  else out("send to [%d] failed: %s\r\n", idx, esp_err_to_name(r));
}

void sendMessage(const char *message) {
  if (target == ALL_PEERS) {
    for (int i = 0; i < PEER_COUNT; i++) sendTo(i, message);
  } else {
    sendTo(target, message);
  }
}

void printTarget() {
  if (target == ALL_PEERS) out("target: all\r\n");
  else out("target: [%d]\r\n", target);
}

void printHelp() {
  out("Type a message and press Enter to send it to the target.\r\n"
      "  /help              this text\r\n"
      "  /peers             list peers\r\n"
      "  /target <n|all>    set the default target\r\n"
      "  /to <n|all> <msg>  send once to a specific peer\r\n"
      "  /mac               show this board's MAC\r\n");
}

// Parses "<n|all>" at the start of args. Returns false if it isn't valid.
bool parseTarget(const char *args, int &result, const char **rest) {
  while (*args == ' ') args++;
  if (strncmp(args, "all", 3) == 0 && (args[3] == ' ' || args[3] == '\0')) {
    result = ALL_PEERS;
    args += 3;
  } else if (isdigit((unsigned char)*args)) {
    int n = atoi(args);
    if (n < 0 || n >= PEER_COUNT) return false;
    result = n;
    while (isdigit((unsigned char)*args)) args++;
  } else {
    return false;
  }
  while (*args == ' ') args++;
  if (rest) *rest = args;
  return true;
}

void handleCommand(const char *line) {
  const char *args = strchr(line, ' ');
  if (!args) args = "";
  size_t nameLen = *args ? args - line : strlen(line);

  auto is = [&](const char *name) { return strlen(name) == nameLen && strncmp(line, name, nameLen) == 0; };

  if (is("/help")) {
    printHelp();

  } else if (is("/peers")) {
    char mac[18];
    for (int i = 0; i < PEER_COUNT; i++) {
      macToStr(peer[i], mac);
      out("  [%d] %s%s\r\n", i, mac, target == i ? "  <- target" : "");
    }
    if (target == ALL_PEERS) out("  (target: all)\r\n");

  } else if (is("/target")) {
    int t;
    if (parseTarget(args, t, nullptr)) {
      target = t;
      printTarget();
    } else {
      out("usage: /target <0-%d|all>\r\n", PEER_COUNT - 1);
    }

  } else if (is("/to")) {
    int t;
    const char *msg;
    if (!parseTarget(args, t, &msg) || *msg == '\0') {
      out("usage: /to <0-%d|all> <message>\r\n", PEER_COUNT - 1);
      return;
    }
    int saved = target;
    target = t;
    sendMessage(msg);
    target = saved;

  } else if (is("/mac")) {
    out("this board: %s\r\n", WiFi.macAddress().c_str());

  } else {
    out("unknown command, try /help\r\n");
  }
}

void handleLine(char *line) {
  // trim surrounding whitespace
  while (*line == ' ') line++;
  int len = strlen(line);
  while (len > 0 && line[len - 1] == ' ') line[--len] = '\0';
  if (len == 0) return;

  if (line[0] == '/') handleCommand(line);
  else sendMessage(line);
}

// Line editor for one input stream. Terminals like `screen` send '\r' on Enter
// and don't echo locally, so this handles both line endings and echoes input.
struct LineReader {
  char buf[LINE_MAX + 1];
  int len = 0;
  bool lastWasCR = false;

  void feed(Stream &s, bool echo) {
    while (s.available()) {
      char c = s.read();

      if (c == '\r' || c == '\n') {
        bool isCRLF = (c == '\n' && lastWasCR);
        lastWasCR = (c == '\r');
        if (isCRLF) continue;  // second half of "\r\n"
        if (echo) s.print("\r\n");
        buf[len] = '\0';
        handleLine(buf);
        len = 0;
        continue;
      }
      lastWasCR = false;

      if (c == '\b' || c == 0x7f) {  // backspace / delete
        if (len > 0) {
          len--;
          if (echo) s.print("\b \b");
        }
      } else if (isprint((unsigned char)c) && len < LINE_MAX) {
        buf[len++] = c;
        if (echo) s.print(c);
      }
    }
  }
};

LineReader btReader;
LineReader usbReader;

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("terminal connection starting");

  eventQueue = xQueueCreate(16, sizeof(Event));

  WiFi.mode(WIFI_STA);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    while (true) delay(1000);
  }
  esp_now_register_send_cb(onSent);
  esp_now_register_recv_cb(onRecv);

  esp_now_peer_info_t p = {};
  for (int i = 0; i < PEER_COUNT; i++) {
    memcpy(p.peer_addr, peer[i], 6);
    p.channel = 0;  // use current wifi channel
    p.encrypt = false;
    if (esp_now_add_peer(&p) != ESP_OK) Serial.printf("add peer %d failed\n", i);
  }

  BT.register_callback(btCallback);
  if (!BT.begin("espnow-bridge")) Serial.println("Bluetooth start failed");

  Serial.printf("bridge ready, MAC %s\n", WiFi.macAddress().c_str());
}

void loop() {
  btReader.feed(BT, true);
  usbReader.feed(Serial, false);  // the PlatformIO monitor echoes locally

  Event e;
  char mac[18];
  while (xQueueReceive(eventQueue, &e, 0) == pdTRUE) {
    macToStr(e.mac, mac);
    if (e.isRecv) out("<- %s: %s\r\n", mac, e.text);
    else out("   %s %s\r\n", mac, e.ok ? "delivered" : "NOT delivered");
  }

  delay(5);
}
