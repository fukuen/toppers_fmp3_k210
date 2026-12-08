# TOPPERS/FMP3 on Sipeed Maixduino (K210)

A single-core TOPPERS/FMP3 3.4.0 port for the Kendryte K210 on the
Sipeed Maixduino.  The onboard ESP32 runs the Arduino NINA-W102
firmware over SPI1; hart 0 runs FMP3 and hart 1 is a bare-metal
audio/I2S core.

## Features

- TOPPERS/FMP3 kernel, UARTHS console, timer, tasks, cyclic/alarm
- ST7789 LCD (SPI0 DVP), SD card (SPI1), I2C/BME280, RTC, WDT, PWM
- PT8211 I2S mono output through the NS4150 amplifier
- ESP32 NINA SPI WiFi: DNS, TCP, HTTP, HTTPS (ESP32 mbedTLS)
- WebRadio:
  - `~`: Radio Paradise MP3 128 kbps (HTTP, minimp3)
  - `{`: ListenRadio HLS + MPEG-TS + AAC-LC (Helix AAC)
- HTTPS GET/TLS stream diagnostics, ESP32 debug/time/reset helpers

This repository contains **source only**: no built binaries, no WiFi
SSID/password, and no ESP32 firmware image.

## Hardware

Maixduino (K210 + ESP32-WROOM/NINA, 4 MB ESP32 flash).  The tested
pin map:

| Function | K210 pins |
| --- | --- |
| Console (UARTHS) | IO4 RX, IO5 TX, 115200 8N1 |
| ESP32 SPI1 | SCLK=IO27, MOSI=IO28, MISO=IO26 |
| ESP32 CS / EN / READY | IO25 (GPIOHS10) / IO8 (GPIOHS11) / IO9 (GPIOHS12) |
| LCD ST7789 | CS=IO36, RST=IO37, DC=IO38, WR=IO39, BL=IO17 |
| SD (SPI1) | SCLK=27, MOSI=28, MISO=26, CS=29 |
| I2C (BME280) | SCL=IO30, SDA=IO31 |
| I2S (PT8211) | BCLK/LRCLK/DATA per the target driver |
| RGB LED | R=IO13, G=IO12, B=IO14 (active low) |

The ESP32 has its own USB serial port (the second FT2232 channel —
COM6 on the tested board) for firmware and certificate-partition
flashing.

## Build

The known-working environment is WSL Ubuntu with:

- `riscv64-unknown-elf-gcc` 13.2 at `$HOME/opt/riscv/usr/bin`
- `make`
- `ruby` (used by `fmp3_k210/cfg/cfg.rb`)

Edit `build_maixduino.sh` if your toolchain lives elsewhere, then:

```sh
./build_maixduino.sh
```

Output:

```text
fmp3_k210/build_k210/fmp.bin
```

The `build_k210/Makefile` is included because it records the
Maixduino configuration.  If you change `fmp3_k210/sample/sample1.cfg`
(tasks, priorities, stack sizes), the normal make rules regenerate
`kernel_cfg.*`; alternatively rerun `fmp3_k210/configure.rb` with the
same options.

### WiFi credentials

No SSID or password is stored in this repository.  Copy the example
and fill in your access point:

```sh
cp fmp3_k210/target/k210_gcc/drivers/k210_wifi_config.h.example \
   fmp3_k210/target/k210_gcc/drivers/k210_wifi_config.h
```

`k210_wifi_config.h` is ignored by git.  Without it the firmware
compiles with `YOUR_SSID` / `YOUR_PASSWORD` and WiFi will not connect.

## Flash the K210

Close any serial terminal that holds the K210 port, then use kflash:

```powershell
python C:\path\to\kflash.py -p COM5 -b 115200 -B maixduino `
  -n fmp3_k210\build_k210\fmp.bin
```

The console is 115200 8N1 on the K210 USB serial port (COM5 on the
tested board).

## ESP32 NINA firmware and HTTPS

The ESP32 application firmware is **not included**.  Use the Sipeed
Maixduino NINA firmware from
<https://github.com/sipeed/Maixduino_esp32_fimware>.  The only
Maixduino-specific source change is the SPIS READY pin
(`GPIO33` -> `GPIO25`).

HTTPS uses the ESP32 mbedTLS and the `certs` data partition at flash
`0x10000` (128 KiB).  The included 20-certificate
`tools/certs/roots_min.pem` works for Google, Let's Encrypt, Amazon,
SECOM/JPRS, radiko and common DigiCert/GlobalSign/GTS sites.  Build
the partition image and see the flashing procedure in
[`tools/certs/README.md`](tools/certs/README.md).

## Console commands

| Key | Action |
| --- | --- |
| `&` | Reset/init ESP32 NINA, join WiFi, print IP/RSSI |
| `*` | HTTP GET example.com |
| `#` | Plain HTTP MP3 stream test |
| `;` | HTTPS MP3 stream test (TLS data path) |
| `/` | Cycle HTTPS GET: Google, Debian, ListenRadio, JCBA, radiko |
| `[` / `]` | HTTPS GET ListenRadio / JCBA directly |
| `~` | Start/stop Radio Paradise MP3 |
| `{` | Start/stop ListenRadio HLS/AAC |
| `+` | 1 kHz I2S tone after stopping a stream |
| `!` | I2S/DMAC/PLL/ISR diagnostics |
| `?` | ESP32 SPI/GPIO diagnostics |
| `%` | ESP32 READY transition probe |
| `@` | Toggle NINA packet dumps |
| `.` | Toggle ESP32 NINA debug (logs on the ESP32 UART) |
| `,` | Print ESP32 epoch time (SNTP) |
| `:` | Pulse ESP32 EN only |
| `` ` `` | Release ESP32 EN/CS for external flashing |

## Repository layout

```text
fmp3_k210/                 TOPPERS/FMP3 source, K210 target and sample
fmp3_k210/build_k210/      generated Makefile (build outputs are ignored)
tools/certs/               ESP32 root CA bundle tooling
K210_PORT.md               design, pin map and driver notes
K210_RESULTS.md            hardware test results
build_maixduino.sh         WSL build script
```

## Licenses

- TOPPERS/FMP3: the TOPPERS license is in the source headers; see
  `fmp3_k210/README.txt` and `fmp3_k210/doc/`.
- minimp3: public domain / CC0 (`fmp3_k210/target/k210_gcc/drivers/minimp3.h`).
- Helix AAC: RealNetworks RPSL/RCSL; see
  `fmp3_k210/target/k210_gcc/drivers/helix_aac/readme.txt` and the
  license headers in those sources.  Review the license before
  redistributing binaries.
