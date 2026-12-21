#pragma once

// Waveshare ESP32-S3-Touch-LCD-1.46 (round 412x412 LCD). Built with -DTP_BOARD_146.
// Every pin was read off Waveshare's schematic (github.com/waveshareteam/
// ESP32-S3-Touch-LCD-1.46, hardware/schematic), not the demo code.
// The game keeps drawing its 466x466 canvas (LCD_WIDTH/HEIGHT); the flush shrinks it
// to the 412x412 glass (PANEL_W/H) and the touch driver scales taps back up.
// Nothing here has run on a board yet: see docs/BOARD-1.46.md.

// SPD2010 LCD over QSPI
#define LCD_SDIO0 46
#define LCD_SDIO1 45
#define LCD_SDIO2 42
#define LCD_SDIO3 41
#define LCD_SCLK 40
#define LCD_CS 21
#define LCD_RESET -1           // on the TCA9554 expander (P1)
#define LCD_BL 5               // backlight PWM, active high
#define LCD_WIDTH 466          // the canvas the game draws in (design coordinates)
#define LCD_HEIGHT 466
#define PANEL_W 412            // the real glass
#define PANEL_H 412
#define PANEL_COL_OFFSET 0

// One I2C bus: SPD2010 touch 0x53, TCA9554 expander 0x20, PCF85063 RTC 0x51, QMI8658 0x6B
#define IIC_SDA 11
#define IIC_SCL 10
#define TP_INT 4
#define TP_RESET -1            // on the expander (P0)
#define EXIO_ADDR 0x20
#define EXIO_TP_RST 0x01       // expander P0 ("EXIO1")
#define EXIO_LCD_RST 0x02      // expander P1 ("EXIO2")

// PCM5101 DAC, left channel only, into an always-on NS8002 amp. Its SCK pin is tied to
// ground, so it makes its own clock from BCK and needs 64 BCK per frame (32-bit slots).
#define I2S_MCK_IO -1
#define I2S_BCK_IO 48
#define I2S_DI_IO -1
#define I2S_WS_IO 38
#define I2S_DO_IO 47
#define PA -1                  // no amplifier-enable pin

// TF slot, SDMMC 1-bit. D3/CS has its own 10K pull-up.
#define SDMMC_CLK 14
#define SDMMC_CMD 17
#define SDMMC_DATA 16
#define SDMMC_CS -1

// Battery power, no PMU: PWR pulls PWR_KEY low; BAT_LATCH must stay high or the board
// turns off when on battery; the battery voltage reaches BAT_ADC through 200K/100K.
#define PWR_KEY 6
#define BAT_LATCH 7
#define BAT_ADC 8
