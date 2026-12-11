// TERMINAL: Bluetooth LE (Nordic UART Service) -> ESP-NOW bridge
//
// Advertises as "espnow-bridge". Connect with tools/ble_terminal.py, or any app
// that speaks the Nordic UART Service (Bluefruit Connect, nRF Connect).
// The USB serial monitor accepts the same input.
//
// Plain lines are sent as ESP-NOW messages to the current target.
// Lines starting with '/' are bridge commands (type /help).

#include <WiFi.h>
#include <esp_now.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>
#include <freertos/stream_buffer.h>

#define PEER_COUNT 3
#define LINE_MAX 200      // ESP-NOW payload limit is 250 bytes
#define ALL_PEERS -1
#define HIST_SIZE 5       // lines remembered for the up/down arrows

#define BLE_NAME "espnow-bridge"
#define NUS_SERVICE "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define NUS_RX "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"  // client writes here
#define NUS_TX "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"  // we notify here

// 8c:94:df:4d:85:48
// 8c:94:df:68:c3:08
// b8:bb:11:0b:dc:00
uint8_t peer[PEER_COUNT][6] = { { 0x8c, 0x94, 0xdf, 0x4d, 0x85, 0x48 },
                                { 0x8c, 0x94, 0xdf, 0x68, 0xc3, 0x08 },
                                { 0xb8, 0xbb, 0x11, 0x0b, 0xdc, 0x00 } };

int target = ALL_PEERS;  // index into peer[], or ALL_PEERS

// Stream over the Nordic UART Service. BLE callbacks run in the Bluetooth task,
// so incoming bytes go through a stream buffer. Output is buffered and sent as
// notifications from flush(), which loop() calls.
class BleUart : public Stream, BLEServerCallbacks, BLECharacteristicCallbacks {
  BLEServer *server;
  BLECharacteristic *tx;
  BLE2902 *txCccd;
  StreamBufferHandle_t rx;
  int peeked = -1;
  uint8_t out[512];
  size_t outLen = 0;
  volatile bool linked = false;

  void onConnect(BLEServer *) override { linked = true; }
  // The CCCD isn't cleared by the library on disconnect, so do it here. Otherwise
  // the next client looks subscribed before it actually is.
  void onDisconnect(BLEServer *) override {
    linked = false;
    txCccd->setNotifications(false);
  }
  void onWrite(BLECharacteristic *c) override {
    String v = c->getValue();
    xStreamBufferSend(rx, v.c_str(), v.length(), 0);
  }

public:
  void begin(const char *name) {
    rx = xStreamBufferCreate(512, 1);
    BLEDevice::init(name);
    BLEDevice::setMTU(247);
    server = BLEDevice::createServer();
    server->setCallbacks(this);
    server->advertiseOnDisconnect(true);
    BLEService *service = server->createService(NUS_SERVICE);
    tx = service->createCharacteristic(NUS_TX, BLECharacteristic::PROPERTY_NOTIFY);
    txCccd = new BLE2902();
    tx->addDescriptor(txCccd);
    BLECharacteristic *rxChar = service->createCharacteristic(
        NUS_RX, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    rxChar->setCallbacks(this);
    service->start();
    BLEAdvertising *adv = BLEDevice::getAdvertising();
    adv->addServiceUUID(NUS_SERVICE);
    adv->setScanResponse(true);
    BLEDevice::startAdvertising();
  }

  // True once a client has connected and subscribed to output.
  bool connected() { return linked && txCccd->getNotifications(); }

  // Drops buffered input and output, e.g. after a disconnect.
  void reset() {
    xStreamBufferReset(rx);
    peeked = -1;
    outLen = 0;
  }

  int available() override { return xStreamBufferBytesAvailable(rx) + (peeked >= 0); }
  int read() override {
    if (peeked >= 0) {
      int c = peeked;
      peeked = -1;
      return c;
    }
    uint8_t c;
    return xStreamBufferReceive(rx, &c, 1, 0) == 1 ? c : -1;
  }
  int peek() override {
    if (peeked < 0) peeked = read();
    return peeked;
  }

  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *data, size_t n) override {
    if (!connected()) return n;
    for (size_t i = 0; i < n; i++) {
      if (outLen == sizeof(out)) flush();
      out[outLen++] = data[i];
    }
    return n;
  }

  void flush() override {
    if (!connected()) {
      outLen = 0;
      return;
    }
    size_t chunk = server->getPeerMTU(server->getConnId()) - 3;
    for (size_t i = 0; i < outLen; i += chunk) {
      tx->setValue(out + i, min(chunk, outLen - i));
      tx->notify();
    }
    outLen = 0;
  }
};

BleUart BT;

// ESP-NOW callbacks run in the WiFi task, so they only queue events.
// Printing happens in loop().
enum EventType { EV_SENT, EV_RECV };
struct Event {
  EventType type;
  bool ok;
  uint8_t mac[6];
  char text[LINE_MAX + 1];
};
QueueHandle_t eventQueue;

void handleLine(char *line);

// Line editor and prompt for one input stream. Terminals like `screen` send '\r'
// on Enter and don't echo locally, so this handles both line endings and echoes
// input. Output from out() clears the prompt line; showPrompt() redraws it.
struct Console {
  enum { ESC_NONE, ESC_START, ESC_CSI, ESC_SS3 };

  Stream &s;
  bool isBT;
  char buf[LINE_MAX + 1];
  int len = 0;
  char hist[HIST_SIZE][LINE_MAX + 1];  // unique past lines, hist[0] is the newest
  int histCount = 0;
  int histPos = -1;  // entry shown by the arrows, -1 = the line being typed
  bool lastWasCR = false;
  bool promptShown = false;
  int esc = ESC_NONE;
  bool escParams = false;

  Console(Stream &s, bool isBT) : s(s), isBT(isBT) {}

  bool connected() { return !isBT || BT.connected(); }

  void showPrompt() {
    if (promptShown || !connected()) return;
    s.print("> ");
    s.write((const uint8_t *)buf, len);
    promptShown = true;
  }

  void clearPrompt() {
    if (!promptShown) return;
    s.print("\r\x1b[K");
    promptShown = false;
  }

  // Moves line to the front of the history, dropping any older copy of it.
  void addHistory(const char *line) {
    int i = 0;
    while (i < histCount && strcmp(hist[i], line) != 0) i++;
    if (i == histCount && histCount < HIST_SIZE) histCount++;
    if (i == HIST_SIZE) i--;  // full and not found: drop the oldest
    memmove(hist[1], hist[0], i * sizeof(hist[0]));
    strcpy(hist[0], line);
  }

  // Steps through history: +1 = older (up arrow), -1 = newer (down arrow).
  // Stepping past the newest entry leaves an empty line.
  void recallHistory(int step) {
    int pos = histPos + step;
    if (pos < -1 || pos >= histCount) return;
    histPos = pos;
    if (pos == -1) buf[0] = '\0';
    else strcpy(buf, hist[pos]);
    len = strlen(buf);
    s.print("\r\x1b[K> ");
    s.write((const uint8_t *)buf, len);
  }

  void arrow(char c) {
    if (c == 'A') recallHistory(1);
    else if (c == 'B') recallHistory(-1);
  }

  // Swallows terminal escape sequences (arrow keys etc). Returns true if c was consumed.
  bool handleEscape(char c) {
    switch (esc) {
      case ESC_NONE:
        if (c != 0x1b) return false;
        esc = ESC_START;
        return true;
      case ESC_START:
        if (c == '[') {
          esc = ESC_CSI;
          escParams = false;
        } else if (c == 'O') {
          esc = ESC_SS3;
        } else {
          esc = ESC_NONE;  // ESC + key (e.g. Option-key): drop both
        }
        return true;
      case ESC_CSI:
        if (c >= 0x30 && c <= 0x3f) {  // parameter bytes like "1;5"
          escParams = true;
          return true;
        }
        if (c >= 0x20 && c <= 0x2f) return true;  // intermediate bytes
        esc = ESC_NONE;
        if (!escParams) arrow(c);
        return true;
      case ESC_SS3:  // ESC O A/B: arrows in application cursor mode
        esc = ESC_NONE;
        arrow(c);
        return true;
    }
    return false;
  }

  void feed() {
    while (s.available()) {
      char c = s.read();
      showPrompt();

      if (handleEscape(c)) continue;

      if (c == '\r' || c == '\n') {
        bool isCRLF = (c == '\n' && lastWasCR);
        lastWasCR = (c == '\r');
        if (isCRLF) continue;  // second half of "\r\n"
        s.print("\r\n");
        promptShown = false;
        buf[len] = '\0';
        if (len > 0) addHistory(buf);
        histPos = -1;
        len = 0;
        handleLine(buf);
        continue;
      }
      lastWasCR = false;

      if (c == '\b' || c == 0x7f) {  // backspace / delete
        if (len > 0) {
          len--;
          s.print("\b \b");
        }
      } else if (isprint((unsigned char)c) && len < LINE_MAX) {
        buf[len++] = c;
        s.print(c);
      }
    }
  }
};

Console usbConsole(Serial, false);
Console btConsole(BT, true);

// Writes to both the Bluetooth terminal and USB serial, clearing any prompt first.
void outStr(const char *str) {
  for (Console *c : { &usbConsole, &btConsole }) {
    if (!c->connected()) continue;
    c->clearPrompt();
    c->s.print(str);
  }
}

// printf-style outStr(). Output is limited to 299 characters.
void out(const char *fmt, ...) {
  char buf[300];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  outStr(buf);
}

void macToStr(const uint8_t *mac, char *str) {
  sprintf(str, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void onSent(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  Event e = {};
  e.type = EV_SENT;
  e.ok = (status == ESP_NOW_SEND_SUCCESS);
  memcpy(e.mac, info->des_addr, 6);
  xQueueSend(eventQueue, &e, 0);
}

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  Event e = {};
  e.type = EV_RECV;
  memcpy(e.mac, info->src_addr, 6);
  int n = min(len, LINE_MAX);
  memcpy(e.text, data, n);
  e.text[n] = '\0';
  xQueueSend(eventQueue, &e, 0);
}

void sendTo(int idx, const char *message) {
  char mac[18];
  macToStr(peer[idx], mac);
  esp_err_t r = esp_now_send(peer[idx], (const uint8_t *)message, strlen(message) + 1);
  if (r == ESP_OK) out("-> [%d] %s: %s\r\n", idx, mac, message);
  else out("send to [%d] failed: %s\r\n", idx, esp_err_to_name(r));
}

// Sends to any MAC, registering it as an ESP-NOW peer first if needed.
void sendToMac(const uint8_t *addr, const char *message) {
  char mac[18];
  macToStr(addr, mac);
  if (!esp_now_is_peer_exist(addr)) {
    esp_now_peer_info_t p = {};
    memcpy(p.peer_addr, addr, 6);
    esp_err_t r = esp_now_add_peer(&p);
    if (r != ESP_OK) {
      out("can't add %s as a peer: %s\r\n", mac, esp_err_to_name(r));
      return;
    }
  }
  esp_err_t r = esp_now_send(addr, (const uint8_t *)message, strlen(message) + 1);
  if (r == ESP_OK) out("-> %s: %s\r\n", mac, message);
  else out("send to %s failed: %s\r\n", mac, esp_err_to_name(r));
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
  outStr("Type a message and press Enter to send it to the target.\r\n"
      "  /help              this text\r\n"
      "  /peers             list peers\r\n"
      "  /target <n|all>    set the default target\r\n"
      "  /to <n|all> <msg>  send once to a specific peer\r\n"
      "  /to <mac> <msg>    send once to any board, e.g. /to b8:bb:11:0b:dc:00 hi\r\n"
      "  /mac               show this board's MAC\r\n");
  out("Up/down arrows step through the last %d different lines.\r\n", HIST_SIZE);
}

// Parses "aa:bb:cc:dd:ee:ff" at the start of args. Returns false if it isn't a MAC.
bool parseMac(const char *args, uint8_t *mac, const char **rest) {
  while (*args == ' ') args++;
  int n = 0;
  if (sscanf(args, "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx%n", &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5], &n) != 6 ||
      n != 17 || (args[n] != ' ' && args[n] != '\0'))
    return false;
  args += n;
  while (*args == ' ') args++;
  *rest = args;
  return true;
}

// Parses "<n|all>" at the start of args. Returns false if it isn't valid.
bool parseTarget(const char *args, int &result, const char **rest) {
  while (*args == ' ') args++;
  if (strncmp(args, "all", 3) == 0 && (args[3] == ' ' || args[3] == '\0')) {
    result = ALL_PEERS;
    args += 3;
  } else if (isdigit((unsigned char)*args)) {
    char *end;
    long n = strtol(args, &end, 10);
    if ((*end != ' ' && *end != '\0') || n < 0 || n >= PEER_COUNT) return false;
    result = n;
    args = end;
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
    uint8_t mac[6];
    const char *msg;
    if (parseMac(args, mac, &msg) && *msg != '\0') {
      sendToMac(mac, msg);
      return;
    }
    if (!parseTarget(args, t, &msg) || *msg == '\0') {
      out("usage: /to <0-%d|all|mac> <message>\r\n", PEER_COUNT - 1);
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

  BT.begin(BLE_NAME);

  Serial.printf("bridge ready, MAC %s\n", WiFi.macAddress().c_str());
}

void loop() {
  btConsole.feed();
  usbConsole.feed();

  Event e;
  char mac[18];
  while (xQueueReceive(eventQueue, &e, 0) == pdTRUE) {
    macToStr(e.mac, mac);
    switch (e.type) {
      case EV_RECV: out("<- %s: %s\r\n", mac, e.text); break;
      case EV_SENT: out("   %s %s\r\n", mac, e.ok ? "delivered" : "NOT delivered"); break;
    }
  }

  static bool btWasConnected = false;
  bool btConnected = BT.connected();
  if (btConnected != btWasConnected) {
    btWasConnected = btConnected;
    if (!btConnected) {
      BT.reset();
      btConsole.len = 0;
      btConsole.histPos = -1;
      btConsole.promptShown = false;
      btConsole.esc = Console::ESC_NONE;
    }
    out(btConnected ? "BT client connected\r\n" : "BT client disconnected\r\n");
  }

  btConsole.showPrompt();
  usbConsole.showPrompt();
  BT.flush();
  delay(5);
}
