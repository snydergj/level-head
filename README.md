# Level Head

A blade-angle gauge, digital level and rough distance meter for the shop. It runs on a
Waveshare ESP32-S3-LCD-1.3 board with a VL53L1X distance sensor and two buttons, and any
phone can control it from its browser.

![Tool screens](docs/screens.png)
![Phone app](docs/phone.png)

**Status: 0.2.1.** It compiles and passes its tests on a PC. Testing on a real board has just
started, and the touch screws have not been tried on one yet, so expect to fix a thing or two. The pictures come from the simulator.

## What it can and cannot do

- **Blade bevel:** the main job. Zero it on the saw table, then hold it against the blade.
  It reads 0.1° steps. After calibration, about ±0.2° is a reasonable hope, to be checked
  against a known square.
- **Level:** a round vial when lying flat, a tube vial when standing on edge. Shows degrees,
  percent, inches per foot or mm per meter.
- **Distance:** the VL53L1X datasheet gives an error of about ±20 to 25 mm (±1 in), a minimum of
  40 mm, and it sees a 27° cone, not a dot. Good for rough layout. Do not set a fence with it.
- **Miter angle:** not possible. The motion sensor feels gravity, and turning flat on a table
  does not change which way is down.

Always unplug the saw before touching the blade.

## Wiring

The motion sensor is already on the board. Pin names are printed on the board.

| Part | Pin on part | Pin on board |
|---|---|---|
| VL53L1X (TOF400C) | VIN | 3V3 |
| | GND | GND |
| | SDA | IO1 |
| | SCL | IO2 |
| | INT, SHUT | leave open |
| Button A, touch screw | screw | IO4, through 470 ohm to 1k |
| Button B, touch screw | screw | IO5, through 470 ohm to 1k |

The buttons are countersunk screws set flush in the plastic case and sensed by touch. Keep each
wire short, and keep the screws clear of the magnets, battery and any other metal. Put them on
the screen face, so they do not rest on the saw. Contact that lasts over 3 seconds, or that hits
both screws at once, is ignored. A quick brush against steel can still count as a press.

Push buttons work too: wire each from its pin to GND and pick Push buttons in the phone app under
Setup. The board has no buttons of its own, so it starts on the Wi-Fi code until a phone has opened
the app once. After that, the app can do everything the buttons do.

Leave IO3 alone, because the chip reads it at power-up. Peel the film off the sensor window.
If you add a battery, check its plug polarity against the board first. Battery plugs are not
standardized and a reversed one can destroy the board.

## Install

1. Open the web flasher, <https://snydergj.github.io/level-head/>, in Chrome or Edge on a
   computer. Phones cannot do the first install.
2. After that, update from the phone app under Setup, over Wi-Fi.

A new version is kept only if it starts properly. Otherwise the tool goes back to the old one
at the next restart. Updates are fetched over HTTPS but are not separately signed, so anyone
who can publish to this repository can update the tool.

## Buttons

| Screen | A press | B press | B hold |
|---|---|---|---|
| Angle | next screen | zero | clear zero |
| Level | next screen | hold reading | level setup |
| Distance | next screen | hold reading | distance setup |
| Phone | next screen | join code / app code | sensor setup |

Hold A to save a measurement. With touch screws, a hold acts when you let go. During setup, B means ready and A cancels.

## Calibrate, in this order

1. **Sensor setup**, once, with the tool in its case. Six positions, roughly square is fine.
   It also learns how the sensor is mounted, so it corrects any wrong guess about its direction.
2. **Level setup.** Two readings on the same spot, turned end for end. Repeat for each edge
   you use as a level.
3. **Distance setup.** One reading at a known distance, 12 in unless you change it.

## Phone app

Go to the Phone screen, scan the first code to join the tool's Wi-Fi, then scan the second to
open the app. It has the live gauge, target angles with a beep, box and frame angles, a slope
converter, measurement history with notes and CSV export, and all settings.

The tool can also join your shop Wi-Fi. Anyone on that network can then use the app, as it has
no login of its own.

## Working on it

```
pip install platformio
pio run -t upload          # build and install over USB
make test                  # math, buttons, calibration and phone API on a PC
make && python tools/simulate.py   # phone app at http://localhost:8080, no board needed
```

- `lib/core` is everything that does not touch hardware
- `src` is drivers, Wi-Fi and updates; pins are in `src/board.h`
- `web` is the phone app, `flasher` is the install page

To publish an update, raise the number in `VERSION` and push to `main`.

## Pin sources

Screen, motion sensor and power pins come from
[Waveshare's schematic](https://files.waveshare.com/wiki/ESP32-S3-LCD-1.3/ESP32S3_1.3inch.pdf)
and were compared with other published firmware for this board. The
[board page](https://www.waveshare.com/wiki/ESP32-S3-LCD-1.3) lists its features. Still a guess
until tried: which way round the motion sensor sits. Sensor setup measures it. There is no battery gauge yet,
because sources disagree on how the board measures it.

## Other people's work in here

Barlow Semi Condensed font (SIL Open Font License 1.1), Nayuki QR Code generator (MIT),
Pololu VL53L1X and Arduino_GFX (BSD), ArduinoJson (MIT), ESP Web Tools (Apache 2.0).
