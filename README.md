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
 │ (BT bridge)  │ ◀── Bluetooth LE ───── your computer
 └──────────────┘
```

## Boards

Each board is its own PlatformIO environment, built from one folder in `src/`.

| Environment | Source | Role |
|---|---|---|
| `clap_detector` | [src/clap_detector/](src/clap_detector/) | Reads an I2S mic, detects clap patterns, sends commands |
| `lights` | [src/lights/](src/lights/) | Receives commands and drives a WS2812B strip |
| `terminal` | [src/terminal/](src/terminal/) | Bluetooth LE ↔ ESP-NOW bridge for manual control |

The `.ino` files in the repo root (`master_detector.ino`, `basic_reciever.ino`, `rms_single_detector.ino`) are older standalone Arduino sketches. PlatformIO doesn't build them.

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

All three environments upload to `/dev/cu.usbserial-0001`. Plug in one board at a time, or change `upload_port` / `monitor_port` in `platformio.ini`. On Windows the board shows up as a COM port (e.g. `COM3`), so set those lines to it or delete them so PlatformIO finds the port itself. You may also need the driver for the board's USB chip (CP210x or CH340).

## Peer setup

ESP-NOW sends to fixed MAC addresses. Each sender has its own `peer` array, in `clap_detector.cpp` and in `terminal.cpp`. The two lists are separate, so update both when a board changes. The terminal's list currently has three boards:

```cpp
uint8_t peer[PEER_COUNT][6] = { { 0x8c, 0x94, 0xdf, 0x4d, 0x85, 0x48 },
                                { 0x8c, 0x94, 0xdf, 0x68, 0xc3, 0x08 },
                                { 0xb8, 0xbb, 0x11, 0x0b, 0xdc, 0x00 } };
```

To find a board's MAC, flash `terminal` to it and type `/mac`, or check the line printed at boot. Update `PEER_COUNT` if you add boards. `clap_detector` sends only to `peer[0]`.

No board joins a Wi-Fi network, so they all use the ESP-NOW default channel (1). If you ever connect one of them to Wi-Fi, its channel changes and it stops hearing the others.

## Commands

The `lights` board accepts these text commands (31 characters max):

| Command | Effect |
|---|---|
| `lights on` | Turn on with the current mode and brightness |
| `lights off` | Turn off, keep settings |
| `hard off` | Turn off and reset to normal mode at default brightness (40%) |
| `turn up` / `turn down` | Brightness ±20% |
| `normal` | Solid white |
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
| ● ● ○ ● ● | normal |
| ● ○ ● ○ ● | romantic |
| ● ● ● ○ ● | epilepsy |

The command fires when the window closes or after the fifth beat. If you're getting false or missed claps, tune `RMS_THRESHOLD` in `clap_detector.cpp`. Watch the serial monitor to see what pattern it heard.

## Terminal bridge

`terminal` advertises a Bluetooth LE device named **espnow-bridge** using the Nordic UART Service. There's nothing to pair in your Bluetooth settings.

1. Install the client once: `pip3 install bleak`
2. Connect (macOS or Linux):
   ```sh
   python3 tools/ble_terminal.py     # quit: Ctrl-C
   ```
   The script doesn't run on Windows. There, use the USB serial monitor
   (below) instead.

   On a phone, any Nordic UART app works, e.g. Bluefruit Connect or
   nRF Connect. Make sure the app ends each send with a newline, because the
   bridge only acts on a line when it sees Enter. These apps also show the
   bridge's echo and prompt control codes as stray characters.
3. Type a command (for example `lights on`) and press Enter.

Only one Bluetooth client can connect at a time. After it disconnects, the bridge starts advertising again. The USB serial monitor (`pio device monitor -e terminal`) works at the same time. Both terminals see all output and share the same target, but each keeps its own line editing and history.

Plain lines are sent as messages. Lines starting with `/` control the bridge:

| Command | Description |
|---|---|
| `/help` | List commands |
| `/peers` | Show peers and their numbers |
| `/target <n\|all>` | Set where plain lines go (default: all) |
| `/to <n\|all> <msg>` | Send one message to a specific peer |
| `/to <mac> <msg>` | Send one message to any board by MAC, even one not in the peer list (e.g. `/to b8:bb:11:0b:dc:00 lights on`) |
| `/mac` | Show this board's MAC |

Lines are limited to 200 characters. Anything past that isn't added. Backspace works. **↑ / ↓** step through the last 5 different lines you entered. Repeating a line moves it to the top instead of adding a copy.

### Reading the output

```
> lights on
-> [0] 8c:94:df:4d:85:48: lights on
-> [1] 8c:94:df:68:c3:08: lights on
   8c:94:df:4d:85:48 delivered
   8c:94:df:68:c3:08 NOT delivered
<- b8:bb:11:0b:dc:00: hello
```

`->` lines show a message queued for a peer (`[n]` is its number from `/peers`). The indented lines report delivery. `<-` lines are messages another board sent to the bridge.

`delivered` means the receiving radio acknowledged the packet. It doesn't mean the firmware understood the command. `NOT delivered` usually means the board is off, out of range or on another channel. Bluetooth and ESP-NOW share one radio on the bridge, so an occasional failure while Bluetooth is busy is normal. Just send it again.

Incoming messages are printed above the line you're typing, and your partly typed line stays in place.

### Notes

- Messages go out as text with a trailing null byte, the same format `clap_detector` sends.
- `/to <mac>` adds that MAC as an ESP-NOW peer until the bridge reboots. ESP-NOW allows 20 peers in total, so after about 17 different ad-hoc MACs, further `/to <mac>` sends fail with an error. `/to ff:ff:ff:ff:ff:ff <msg>` broadcasts to every board in range, and broadcasts always report `delivered`.
- The Bluetooth LE and Wi-Fi stacks together don't fit in the default app partition, so the `terminal` environment uses `board_build.partitions = huge_app.csv`. That partition table leaves no room for over-the-air updates.
- If you paired the older Bluetooth Classic version of the bridge, remove `espnow-bridge` from your Bluetooth settings.
