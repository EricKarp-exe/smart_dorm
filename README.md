# smart_dorm

Monorepo for the smart dorm project. The first piece is a clap-controlled LED strip built from ESP32 boards that talk over ESP-NOW. A microphone board listens for clap patterns and sends text commands to an LED board. A third board bridges Bluetooth to ESP-NOW, so you can send the same commands from a computer terminal.

```
 ┌──────────────┐   ESP-NOW    ┌──────────────┐
 │ clap_detector│ ───────────▶ │    lights    │
 │  (I2S mic)   │              │  (WS2812B)   │
 └──────────────┘              └──────────────┘
                                      ▲
 ┌──────────────┐   ESP-NOW           │
 │   terminal   │ ────────────────────┘
 │ (BT bridge)  │ ◀── Bluetooth serial ── your computer
 └──────────────┘
```

## Boards

Each board is its own PlatformIO environment, built from one folder in `src/`.

| Environment | Source | Role |
|---|---|---|
| `clap_detector` | [src/clap_detector/](src/clap_detector/) | Reads an I2S mic, detects clap patterns, sends commands |
| `lights` | [src/lights/](src/lights/) | Receives commands and drives a WS2812B strip |
| `terminal` | [src/terminal/](src/terminal/) | Bluetooth serial ↔ ESP-NOW bridge for manual control |

> **Note:** in `platformio.ini`, the `clap_detector` and `lights` environments currently use `build_src_filter = -<*> +<sender/>` and `+<receiver/>`. Change these to `+<clap_detector/>` and `+<lights/>` to match the folder names, or those environments build with no source files.

## Wiring

**clap_detector**: I2S MEMS microphone (24-bit, e.g. INMP441)

| Mic pin | ESP32 GPIO |
|---|---|
| SCK (BCLK) | 14 |
| WS (LRCLK) | 15 |
| SD (data) | 32 |
| L/R | GND (left channel) |

**lights**: WS2812B strip, 150 pixels

| Strip | Connection |
|---|---|
| DIN | GPIO 27 |
| 5V / GND | External 5V supply. Tie its GND to the ESP32 GND |

A full-white 150-pixel strip can draw several amps, so don't power it from the ESP32's 5V pin. To cap current, uncomment `FastLED.setMaxPowerInVoltsAndMilliamps` in `lights.cpp`.

## Build and flash

```sh
pio run -e lights -t upload
pio run -e clap_detector -t upload
pio run -e terminal -t upload

pio device monitor -e <env>     # serial output at 115200
```

All three environments upload to `/dev/cu.usbserial-0001`. Plug in one board at a time, or change `upload_port` / `monitor_port` in `platformio.ini`.

## Peer setup

ESP-NOW sends to fixed MAC addresses. They are listed in the `peer` array in both `clap_detector.cpp` and `terminal.cpp`:

```cpp
uint8_t peer[PEER_COUNT][6] = { { 0x8c, 0x94, 0xdf, 0x4d, 0x85, 0x48 },
                                { 0x8c, 0x94, 0xdf, 0x68, 0xc3, 0x08 } };
```

To find a board's MAC, flash `terminal` to it and type `/mac`, or check the line printed at boot. Update `PEER_COUNT` if you add boards. `clap_detector` sends only to `peer[0]`.

## Commands

The `lights` board accepts these text commands (31 characters max):

| Command | Effect |
|---|---|
| `lights on` | Turn on with the current mode and brightness |
| `lights off` | Turn off, keep settings |
| `hard off` | Turn off and reset to white at default brightness |
| `turn up` / `turn down` | Brightness ±20% |
| `romantic` | Slow red and orange wave |
| `epilepsy` | Fast random flashing and strobe ⚠️ photosensitivity warning |

## Clap patterns

Clap once to start a command. That opens a window of about 5 seconds. Then clap a rhythm of up to five beats, where each beat is either a **clap** (●) or a **pause of about 1 second** (○):

| Pattern | Command |
|---|---|
| ● ● ● ● ● | hard off |
| ● ● ○ ○ ○ | lights on |
| ● ○ ● ○ ○ | lights off |
| ● ○ ● ● ○ | turn down |
| ● ● ● ○ ○ | turn up |
| ● ○ ● ○ ● | romantic |
| ● ● ● ○ ● | epilepsy |

The command fires when the window closes or after the fifth beat. If you're getting false or missed claps, tune `RMS_THRESHOLD` in `clap_detector.cpp`. Watch the serial monitor to see what pattern it heard.

## Terminal bridge

`terminal` advertises a Bluetooth Classic serial port named **espnow-bridge**.

1. Pair with `espnow-bridge` from your computer's Bluetooth settings.
2. Open the port it creates:
   ```sh
   screen /dev/cu.espnow-bridge 115200     # quit: Ctrl-A, then K
   ```
3. Type a command (for example `lights on`) and press Enter.

Plain lines are sent as messages. Lines starting with `/` control the bridge:

| Command | Description |
|---|---|
| `/help` | List commands |
| `/peers` | Show peers and their numbers |
| `/target <n\|all>` | Set where plain lines go (default: all) |
| `/to <n\|all> <msg>` | Send one message to a specific peer |
| `/mac` | Show this board's MAC |

The bridge prints delivery status for each send (`delivered` / `NOT delivered`) and any ESP-NOW messages it receives. The USB serial monitor accepts the same input.

Recent macOS versions can be unreliable with Bluetooth Classic serial ports. If `/dev/cu.espnow-bridge` doesn't appear, remove the device and pair again.
