# Waveshare ESP32-S3-Touch-LCD-1.46

Built with `-DTP_BOARD_146` (`BOARD=146 bash tools/build_web.sh`). **Not yet confirmed on a
board**: type-checked against the ESP32 headers and the touch and power code simulated only.
Pins come from Waveshare's schematic (github.com/waveshareteam/ESP32-S3-Touch-LCD-1.46).

| Item | How it is handled |
|---|---|
| Screen | SPD2010, 412 x 412 LCD over QSPI at 40 MHz, reset on TCA9554 expander P1. The game keeps its 466 x 466 canvas; `boardPushFrame` (fbscale.h) shrinks each frame |
| Backlight | PWM on GPIO5, 0-255 from `panel->setBrightness` |
| Touch | SPD2010 at I2C 0x53, INT 4, reset on expander P0. Holds INT low until serviced, so the sketch also checks the line level (`tpTouchPending`). Taps are scaled from 412 to 466 |
| Audio | PCM5101 (no control bus, no amp-enable pin): BCK 48, WS 38, DOUT 47, 32-bit slots for its PLL |
| SD | SDMMC 1-bit, CLK 14, CMD 17, D0 16 |
| Power | No PMU. BAT_LATCH (GPIO7) must stay high on battery; PWR on GPIO6 (tap = screen, hold 3 s = save and power off); battery on GPIO8 through 200K/100K. USB is seen only from a computer, not a wall charger |
| RTC / IMU | PCF85063 and QMI8658, as on the other boards |

Files: `board_146.h`, `board146.h/.cpp`, `power146.cpp`, `fbscale.h`; `#ifdef TP_BOARD_146`
blocks in `TamaPoke.ino`, `audio.cpp`, `rtcbat.cpp/.h`, `touchdrv.h`.
