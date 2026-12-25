# SchoolBuzzer

**An ESP32 and LED matrix display that shows how far away the school bus is.**

SchoolBuzzer polls the backend of the **Btrack Parent** app (Uffizio SmartBus)
for the bus's live location and shows the distance to your stop on a 32x8
MAX7219 display. It runs entirely on the ESP32: no phone, server or relay.

## What it shows

| Display | Meaning |
|---|---|
| `3.4km`, `850m` | Driving distance to your stop |
| `3.4KM`, `850M` | Straight-line distance (routing is off or unavailable) |
| `3.4km?`, dimmed | The last GPS fix is over 10 minutes old |
| `HERE`, flashing | The bus is within 200 m |
| `WIFI` / `AUTH` / `NOBUS` | Connecting to WiFi / login failed / no bus data |

The rightmost column is a countdown that drains until the next update.

An optional chime can play on a Bluetooth speaker when the bus comes within
1 km. It is experimental and **off by default**.

## Hardware

- An original ESP32 board (Bluetooth audio does not work on the S2, S3 or C3)
- A 4-module MAX7219 32x8 LED matrix, FC16 type
- Optional: a Bluetooth speaker

| MAX7219 | ESP32 |
|---|---|
| DIN | GPIO 23 |
| CLK | GPIO 18 |
| CS | GPIO 5 |
| VCC | 5V |
| GND | GND |

## Setup

You need your own Btrack Parent account.

1. Install the **esp32** boards package in the Arduino IDE, plus these libraries:
   - [ArduinoJson](https://arduinojson.org/) v7
   - [MD_Parola](https://github.com/MajicDesigns/MD_Parola) and [MD_MAX72XX](https://github.com/MajicDesigns/MD_MAX72XX)
   - [ESP32-A2DP](https://github.com/pschatzmann/ESP32-A2DP) (required to compile, even with the chime off)
2. Clone the repo and create your config:
   ```sh
   git clone https://github.com/anenthg/SchoolBuzzer.git
   cd SchoolBuzzer
   cp secrets.example.h secrets.h
   ```
3. Fill in `secrets.h`: WiFi, Btrack account, IDs and the coordinates of your stop.
   The app does not display the IDs or login password; they appear in the
   requests it makes for your account. See [API.md](API.md) for the fields.
4. For driving distance, add a [HERE](https://platform.here.com) API key.
   Otherwise set `USE_ROAD_DISTANCE` to `false` in `SchoolBuzzer.ino`.
5. Open `SchoolBuzzer.ino`, select your ESP32 board and the
   **Huge APP** partition scheme, then upload.

If it doesn't work, open the Serial Monitor at 115200 baud for login and HTTP errors.

## Settings

These are at the top of `SchoolBuzzer.ino`:

| Setting | Default | Purpose |
|---|---|---|
| `POLL_MS` | 10 s | Time between location updates; please don't go lower |
| `ARRIVED_KM` | 0.20 | Distance that counts as arrived |
| `STALE_SECS` | 600 | Age at which a GPS fix is marked old |
| `USE_ROAD_DISTANCE` | `true` | Use HERE driving distance |
| `ALERT_ENABLE` | `false` | Bluetooth chime |
| `ALERT_KM` | 1.0 | Chime distance |
| `SPEAKER_BT_NAME` | `T160` | Bluetooth name of your speaker |
| `HARDWARE_TYPE` | `FC16_HW` | Change this if text is mirrored or scrambled |

## Privacy and security

- **Never commit `secrets.h`.** It holds credentials that reveal a child's bus location. It is gitignored.
- With driving distance on, the bus and stop coordinates are sent to HERE.
- The firmware skips TLS certificate checks (`setInsecure()`), so use it only on a network you trust.

## Disclaimer

This is an unofficial hobby project, not affiliated with or endorsed by Uffizio,
Btrack or any school. It relies on an undocumented API that may change at any
time. Use it only with your own account, and don't rely on it as your only way
of knowing where a child or bus is.
