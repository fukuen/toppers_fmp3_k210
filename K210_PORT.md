# TOPPERS/FMP3 on Kendryte K210 (Maixduino)

This repository contains the **Maixduino** port of TOPPERS/FMP3 3.4.0:
the onboard ESP32 runs the Arduino NINA-W102 firmware over SPI1.

The port is **single-core** (FMP3 `TNUM_PRCID=1`; hart 0 runs the
kernel, hart 1 is a bare-metal audio/I2S core).  SMP is not used
because the K210's uncached SRAM atomics and cross-core cache
coherency are broken.  The Maix Go variant and the Phase 0 probe tree
are not part of this public repository.

## Status

- New chip layer: `fmp3_k210/arch/riscv_gcc/k210`
- New target layer: `fmp3_k210/target/k210_gcc`
- Configuration: `TNUM_PRCID=1`, PRC1 = hart 0; hart 1 runs a
  bare-metal AMP monitor (see the AMP section below).
- Console: UARTHS on IO4 (RX) / IO5 (TX), 115200 8N1.
- TX is polled; RX uses PLIC source 33 and the FMP3 serial driver.
- Current Maixduino image: `k210_fmp3.bin` (148,880 bytes, SHA-256
  `B023EC53F0B7D12DA12EB093D4EE62EBA5B3D705543788BCE5312BEE954E3E62`),
  linked at `0x80000000`.  The image is a build output and is not
  committed to this repository.
- Timer correction: measured CLINT mtime is about 7.75 MHz (CPU 390 MHz
  / 50); `mtimer.h` uses the exact 39/5 (7.8 MHz) rational conversion for
  K210.
- Trap entry uses `mtvec` **direct mode** with `core_int_entry` (same as
  the K210 SDK), not the optional vectored mode.
- Kernel/SIL locks use plain load/store in this single-core build
  (`TOPPERS_K210_SINGLE_CORE`), so the image contains no AMO/LR-SC at
  all.
- The FMP3/LCD/SD/I2C/RTC/WDT/AMP/I2S paths were verified on a
  Maixduino before the move to Maix Go.  The Maix Go build keeps the
  same pin map for those peripherals and adds the ESP8285 UART WiFi
  driver.  See `K210_RESULTS.md` for the logs.

## Build

The build was done in WSL Ubuntu with Ruby 3.2 and
`riscv64-unknown-elf-gcc` 13.2.  From `fmp3_k210`:

```sh
rm -rf build_k210
mkdir build_k210
cd build_k210
ruby ../configure.rb -T k210_gcc -w PRC_NUM=1 \
  -S "syslog.o banner.o serial.o serial_cfg.o logtask.o chip_serial.o"
make -j4
make fmp.bin
```

The linker script is `target/k210_gcc/k210.ld`.

## Flash

Use the PlatformIO kflash:

```powershell
python C:\Users\tie608400\.platformio\packages\tool-kflash-kendryte210\kflash.py `
  -p COM4 -b 115200 -B goE `
  C:\projects\toppers_fmp3_k210\k210_fmp3.bin
```

Replace `COM4` with the Maix Go's USB serial port.  Use `-B goE`
(openec) or `-B goD` (CMSIS-DAP) for the Maix Go's onboard STM32
debugger.  The board must be in ISP mode (hold BOOT while resetting,
or use the kflash reset flow).

## Expected output

At 115200 on the Maix Go USB serial port:

```text
TOPPERS/FMP3 ...
...
Sample program starts (exinf = 1).
...
```

The exact banner version/copyright comes from FMP3 3.4.0.

The sample's `q` command only changes the system-log mask; it does not
terminate the program.  Use `Q` (uppercase) or Ctrl-C to exit.

## Known limitations / notes

- **Single core only.**  FMP3 SMP cannot work on K210 because cached
  atomics are not coherent and uncached AMO/LR-SC are broken.
- The K210 CLINT mtime measured about 7.75 MHz on the Maixduino
  (CPU 390 MHz / 50).  `mtimer.h` now uses a 39/5 rational conversion;
  nominal FMP3 times should be within a fraction of a percent of real
  time.
- The UARTHS divisor is computed from the boot clock; Phase 0 confirmed
  224 is correct for 26 MHz.  If output is garbled, rebuild with
  `-DUARTHS_DIV=224` or the appropriate divisor.
- Serial RX uses the PLIC/UARTHS interrupt path.  TX deliberately does
  not depend on the TX watermark interrupt because the Phase 0 PLIC
  test of that trigger failed.  Output is verified; keyboard input
  (e.g. `1`/`2`/`c`/`b`) has not yet been exercised on hardware.
- The early bring-up UART banner was removed.  It was printed before
  the kernel UART initialization and could appear garbled; the TOPPERS
  banner is the reliable boot indicator.
- The sample's `q` command is a log-mask operation, not an exit
  command.  Use `Q` or Ctrl-C to terminate.
- On termination, `sio_terminate()` keeps UARTHS TX enabled so the
  final bytes in the FIFO drain; `target_exit()` then loops forever.
  This avoids truncating the last `global_terrtn` line.
- `__global_pointer$` is defined for ABI compatibility, but the port is
  built with `-msmall-data-limit=0`.

## Additional drivers

- **GPIO/FPIOA** (`target/k210_gcc/drivers/k210_gpio.c`)
  - Maix Go RGB LED (active low): IO14=R, IO12=G, IO13=B
  - KEY0: IO16 / GPIOHS3 (active low, pull-up); KEY1=IO15,
    KEY2=IO17
  - Sample command: `L` cycles red/green/blue/white/off and prints
    the key state
- **SPI0** (`target/k210_gcc/drivers/k210_spi.c`)
  - Shared by LCD (SS3 / FPIOA 36, SCLK 39, MOSI 28) and SD
    (SS0 / FPIOA 29, SCLK 27, MISO 26, MOSI 28)
  - Polled 8-bit mode 0, direct baud divisor
- **ST7789V LCD** (`target/k210_gcc/drivers/k210_lcd.c`)
  - Maix Go 2.4" 320x240 panel; the Linux Maix Go DTS identifies it
    as `sitronix,st7789v`
  - CS=IO36, RST=IO37, DC=IO38, WR=IO39; data = IO40-IO47 (SPI0 DVP
    8-bit bus)
  - DC = FPIOA 38 / GPIO0 bit7, RST = FPIOA 37 / GPIO0 bit6
  - SPI TX DMA (DMAC channel 3)
  - Sample command: `M` initializes the panel and fills red, green,
    blue, white, black in sequence
  - Default rotation is landscape 320x240 (`MADCTL=0xA0`);
    `k210_lcd_set_rotation()` supports landscape/portrait/mirrored
  - Sample command: `N` cycles rotation 0-3 with a border, colored
    corner markers (TL=red, TR=green, BL=blue, BR=yellow), and a
    large center **L** (landscape) or **P** (portrait) letter
  - Sample command: `$` toggles display inversion (INVON/INVOFF) for
    IPS panels whose colors look inverted
- **OV2640 camera → LCD** (`target/k210_gcc/drivers/k210_dvp.c`,
  `k210_ov2640.c`, `k210_camera.c`)
  - DVP: IO40=SCCB SDA, IO41=SCCB SCLK, IO42=RST, IO43=VSYNC,
    IO44=PWDN, IO45=HREF, IO46=XCLK, IO47=PCLK
  - 320x240 RGB565, 24 MHz XCLK, double frame buffers
  - LCD frame transfer uses SPI0 DVP 8-bit DMA at about 19.5 MHz
  - Sample command `~` previews 100 frames
  - Hardware test pending
- **SD card** (`target/k210_gcc/drivers/k210_sd.c`)
  - SPI1: SCLK 27, MOSI 28, MISO 26, hardware CS3 on FPIOA 29
  - Polled SPI mode, CMD0/CMD8/ACMD41/CMD58/CMD10
  - Sample command: `D` initializes the card and prints type + CID
  - Hardware verified: SDHC (type 2), CID read successfully
- **I2C + BME280** (`target/k210_gcc/drivers/k210_i2c.c`,
  `k210_bme280.c`)
  - Hardware I2C1 controller (0x50290000), SCL=IO30, SDA=IO31
  - I2C1 clock = PLL0 / 8, ~50-100 kHz
  - BME280 at 0x76/0x77, chip ID 0x60
  - Sample command: `J` probes 0x76/0x77 and prints the chip ID,
    `P` prints temperature, pressure, humidity
  - Pressure uses the Bosch 64-bit compensation; humidity is
    converted from the sensor's 1/1024 %RH units
  - Verified on hardware (0x76, ID 0x60):
    T=27.05 C, P=102361 Pa, H=48.35 %
- **RTC** (`target/k210_gcc/drivers/k210_rtc.c`)
  - Base 0x50460000, IN0 prescaler 26 MHz
  - `register_ctrl` unprotect = timer/alarm mask `0xFE` +
    initial/interrupt mask (0x7FDFC000)
  - Sample commands: `R` reads date/time (split into two log lines
    because syslog supports at most 5 conversions per call), `X` sets
    2026-12-02 12:34:56
  - Verified on hardware: date/time set and 1 Hz progression
- **WDT0** (`target/k210_gcc/drivers/k210_wdt.c`)
  - Base 0x50400000, clock IN0 / 2, TOP derived from the requested ms
  - The CRR key (0x76) is written before each CR change and again
    after enabling, to reload the counter
  - CCVR decrements at half the WDT clock; the remaining-ms
    conversion uses that rate
  - Sample commands: `T` starts 8 s reset-mode watchdog, `F` feeds,
    `U` stops
  - Default state: FMP3 does not enable or feed WDT0.  It is disabled
    after reset; no kernel task clears it automatically
  - Verified: 8 s request gives a ~10.3 s timeout and resets the
    board; `F` now reports the full remaining time
- **PWM backlight** (`target/k210_gcc/drivers/k210_pwm.c`)
  - Maixduino-only; **not built for Maix Go**.  On Maix Go IO17 is
    KEY2 and the LCD backlight is not controlled by the K210, so the
    `O` command now only prints a note.
  - The older Maixduino driver used IO17 / TIMER0 channel 0 at
    20 kHz, active low.
- **AMP** (`target/k210_gcc/drivers/k210_amp.c`)
  - The K210 Boot ROM starts both harts at `0x80000000`
  - `start.S` switches hart1 to a dedicated 16 KiB stack
    (`_amp_stack_top`) before `hardware_init_hook()`
  - hart0 runs FMP3; hart1 runs a bare-metal monitor that polls a
    shared mailbox (`amp_mb`) with a heartbeat counter
  - The port runs with the data cache disabled, so SRAM is coherent;
    `fence rw, rw` orders mailbox accesses
  - Sample commands: `H` starts/stops the heartbeat, `K` sends a
    ping and prints heartbeat/ack/status
  - Hardware test pending
  - Next options: CLINT MSIP wakeup instead of polling, and the
    actual hart1 workload (AI, audio, second OS, ...)
- **I2S tone output** (`target/k210_gcc/drivers/k210_i2s.c`)
  - I2S0: SCLK=IO35, WS=IO33, DA=IO34; audio PA enable = IO32
    (GPIOHS16, active high)
  - Maix Go uses a PT8211 16-bit DAC + PAM8403 stereo amplifier;
    the Maixduino used a PT8211 + NS4150 mono PA
  - 44.1 kHz, 16-bit, 32 SCLK per frame, RIGHT_JUSTIFYING_MODE
  - PLL2 is configured to 45.066 MHz (26 MHz x 26 / 15) for the
    audio clock, with the ASP power/reset/lock sequence
  - hart1 generates a 1 kHz sine into a 1.5 s buffer and sends it
    with DMAC channel 4; two 32-bit words per frame, each carrying
    one 16-bit channel sample in its lower half, TX FIFO trigger 6
  - Linear interpolation of the sine table reduces quantization
    noise; `K` reports written/pll2_lock/overrun/pll2_hz/i2s_thr
  - PLL2 frequency is computed from its actual input select
    (IN0/PLL0/PLL1), so the I2S threshold adapts
  - Verified on hardware: clean low-volume 1 kHz tone from the
    onboard speaker (`+` command)
- **ESP32 NINA WiFi (Maixduino)**
  (`target/k210_gcc/drivers/k210_esp32.c`)
  - The onboard ESP32 runs the Arduino NINA-W102 firmware from
    `https://github.com/sipeed/Maixduino_esp32_fimware`
  - K210 SPI1: SCLK=IO27, MOSI=IO28, MISO=IO26; CS=IO25
    (GPIOHS10); EN=IO8 (GPIOHS11); READY=IO9 (GPIOHS12)
  - NINA handshake: wait READY low, drive CS low, wait READY high,
    clock the packet, drive CS high; the ESP32 then queues the
    response and drives READY low again
  - READY is active low and is high while the ESP32 boots or is
    busy.  `dly_tsk()` is in microseconds on this port, so all waits
    go through `esp32_delay_ms()` (the old driver used `dly_tsk(1000)`
    as "1 second" and only waited about 1 ms after reset)
  - The DesignWare SSI needs `SER` (SS0) set for the whole transfer,
    including the response read; without it MISO reads back as
    `0xFF`
  - SPI mode 0, 8-bit, about 4.5 MHz.  9 MHz produced corrupted MISO
    data on the Maixduino wiring, so 4.5 MHz is the reliable value.
  - Commands implemented: `AT`-free NINA `GET_FW_VERSION`,
    `SET_PASSPHRASE`, `GET_CONN_STATUS`, `GET_IPADDR`,
    `GET_CURR_RSSI`, `REQ_HOST_BY_NAME`, `GET_HOST_BY_NAME`,
    `GET_SOCKET`, `START_CLIENT_TCP`, `SEND_DATA_TCP`,
    `AVAIL_DATA_TCP`, `GET_DATABUF_TCP`, `STOP_CLIENT_TCP`
  - Sample command `&`: reset, wait for NINA, print the firmware
    version, join `<SSID>`, print IP/GW/mask/RSSI
  - Sample command `*`: DNS + TCP + HTTP GET to `example.com:80`,
    print the first response line
  - Sample command `#`: read `http://icecast.omroep.nl/radio1-bb-mp3`
    for 5 s, print the header and throughput (verified 16,004
    bytes/s with RSSI -59 dBm)
  - Sample commands `?` (SPI/GPIO diagnostics) and `%` (READY
    transition probe for 10 s); `@` toggles NINA packet dumps
  - Verified on hardware: `ready after 447 ms`, firmware 1.4.0,
    IP <IP>, `HTTP/1.1 200 OK`, and a continuous MP3
    stream at about 16 KB/s
  - If READY stays high, the ESP32 NINA firmware may not be running.
    The Sipeed Maixduino NINA firmware is **not included** in this
    repository; build/flash it separately (see `README.md` and
    `tools/certs/README.md`).  The known recovery image SHA-256 is
    `055AE96ADC845317A5CDB00D8DA5545F0D52194836945FC820951A22BCF1F1AE`.
    Flash it on the ESP32 USB serial port at address `0x0` with
    DIO / 40 MHz / 4 MB; see `K210_RESULTS.md`.
  - The Maix Go tree (ESP8285/UART1) is not part of this repository.
- **ESP32 HTTPS / TLS** (`k210_esp32.c`)
  - TLS is done entirely by the ESP32 NINA firmware's mbedTLS; the
    K210 does not link mbedTLS or wolfSSL.  NINA `START_CLIENT_TCP`
    type 2 uses the 5-parameter hostname form so SNI and certificate
    CN/SAN verification work.  Port 443 is sent big-endian.
  - Root CAs live in the ESP32 `certs` data partition at flash
    `0x10000` (128 KB).  The NINA firmware mmaps it and calls
    `mbedtls_x509_crt_parse()` for every TLS connection.
  - **RAM is the limiting factor, not flash.**  The original
    60,260-byte / 45-cert bundle works.  Adding 9 roots (73,624 bytes,
    54 certs) made every handshake fail, including Google, even though
    the bundle was valid and OpenSSL verified the chain.  A minimal
    20-cert / 29,742-byte bundle works for all tested services:
    GTS, ISRG Root X1/X2, Amazon Root CA 1-4, Starfield Services G2,
    SECOM RootCA2, USERTrust RSA/ECC, DigiCert G2/G3/G4,
    GlobalSign R3/R6/R4/R5, Sectigo R46.
  - Bundle files:
    `tools/certs/roots_min.pem` (29,742 bytes, included) and a
    generated `tools/certs/certs_min.bin` (128 KB image, SHA-256
    `D904EE4C8BC50EF67E7385551DC715576571F1A00CDC4C0A9613CD8A8725AD78`).
    Run `python tools/certs/build_certs.py` to create the image from
    the included PEM.  The 20-cert selection was produced from the
    Mozilla CA bundle.
  - Flashing the certs partition from the K210 console:
    1. `` ` `` releases ESP32 EN/CS to high impedance.
    2. On COM6 (ESP32 UART), run esptool:
       `esptool.py --chip esp32 -p COM6 -b 460800 write_flash -z
       --flash_mode dio --flash_freq 40m --flash_size 4MB
       0x10000 tools/certs/certs_min.bin`
    3. `&` on the K210 re-initialises the NINA link.
    Windows esptool 5.x needs `PYTHONUTF8=1` or the progress bar
    raises a cp932 `UnicodeEncodeError`.
  - Sample commands:
    - `/`: cycle HTTPS GET through `www.google.com`,
      `www.debian.org`, `listenradio.jp`, `www.jcbasimul.com`,
      `radiko.jp`
    - `[` / `]`: ListenRadio / JCBA HTTPS GET directly
    - `.`: toggle NINA `SET_DEBUG` (ESP32 TLS logs on COM6 115200)
    - `,`: print ESP32 epoch time (SNTP; 2026-12-06 verified)
    - `:`: pulse ESP32 EN only; `` ` ``: release EN/CS for esptool
    - `;`: read `https://stream.radioparadise.com/mp3-128` for 5 s
      through the TLS socket (71,073 bytes / 5,265 ms = 13,497 B/s,
      HTTP/1.1 200 OK)
  - Verified: Google 200, Debian 200 (ISRG Root X1 via new
    "Root YR" cross-sign), ListenRadio 403 (TLS verified), JCBA 200
    (SECOM), radiko 200 (Sectigo → USERTrust RSA).
  - The Sipeed fork differs from upstream nina-fw by more than ADC:
    `SPIS(VSPI_HOST, 1, 14, 23, 18, 5, 33)` was changed to READY
    GPIO **25** for the Maixduino wiring.  The ADC and UDP changes
    are optional.  The latest upstream nina-fw uses the ESP-IDF
    certificate bundle and newer mbedTLS; porting it would need that
    READY pin change (and a new ESP-IDF build).

## WebRadio (Maixduino)

- **MP3 decoder** (`target/k210_gcc/drivers/k210_mp3.c`,
  `minimp3.h`)
  - minimp3 (public domain / CC0), fixed-point decoder with
    `MINIMP3_NO_STDLIB`
  - The bare-metal port has no libc, so `memset`, `memcpy`,
    `memmove`, and `memcmp` are provided in `k210_mp3.c`
  - `k210_mp3_decode()` decodes one frame; `K210_MP3_INFO` reports
    frame bytes, channels, sample rate, and bitrate
- **Stream task** (`target/k210_gcc/drivers/k210_webradio.c`)
  - `~` toggles Radio Paradise
    `http://stream.radioparadise.com/mp3-128` (HTTP, 44.1 kHz,
    stereo, 128 kbps)
  - Parses the HTTP header (`icy-metaint`, `ice-audio-info`),
    strips ICY metadata, decodes MP3, converts to interleaved
    stereo, and writes to the shared PCM ring
  - Prefills about 0.5 s of PCM before starting I2S, so the first
    DMA buffers do not underrun
  - Volume is `K210_WEBRADIO_VOLUME` (32/256 = 1/8, low volume)
  - Verified on hardware: 44,006 frames/s sustained, 0 underruns
    over multiple 5 s intervals
- **WebRadio and console logging**
  - `LOGTASK` has priority 3 and `sio_snd_chr()` polls the UARTHS TX
    FIFO one character at a time.  A 50-byte line at 115200 bps
    occupies the log task for about 4.3 ms, and the old audio task
    priority 6 was lower than the log task.
  - The WebRadio `AUDIO_TASK` priority is now 2 (above the log task),
    and the per-second `TASK1_1 is running...` NOTICE output is
    suppressed while the stream is active.
  - The very slow UART polling is still present, but it no longer
    preempts the audio task.
- **ICY metadata**
  - The HTTP request no longer sends `Icy-MetaData: 1`.  Radio
    Paradise's metadata blocks were consuming audio bandwidth
    (a 10 KB raw/audio gap in one 5 s interval) and causing PCM
    underruns.  With metadata disabled, `metaint=0` and raw/audio
    byte counts match.
  - The ICY state machine remains for streams that send metadata
    without a request; it is simply inactive for `metaint=0`.
- **PCM ring and AMP** (`target/k210_gcc/drivers/k210_amp.c`)
  - 131,072 stereo frames (about 3.0 s at 44.1 kHz) in shared SRAM
  - hart0 writes, hart1 reads; free-running 32-bit indices and
    `fence` ordering (D-cache is disabled)
  - `K210_AMP_CMD_STREAM_START/STOP` commands; hart1 runs the
    playback loop and reports `pcm_frames`, `pcm_underrun`, and the
    minimum ring level (`pcm_min_level`)
- **I2S streaming** (`target/k210_gcc/drivers/k210_i2s.c`)
  - `k210_i2s_stream_start/write/stop`
  - The TX FIFO is fed **directly by the CPU**, not by DMA.  The
    old DMA ping-pong stopped at every buffer boundary and waited
    for the previous transfer, which produced periodic clicks.
  - `k210_i2s_stream_write()` waits for `ISR.TXFE` and writes the
    left/right words.  hart1 is dedicated to audio and has
    `mie = 0`, so no FMP3 task can preempt it; the busy-wait does
    not steal cycles from hart0.
  - TX FIFO trigger level 16 words (about 0.18 ms of margin at
    44.1 kHz) to absorb memory-bus contention.
  - `CCR.DMA_TX_EN` is cleared for the CPU FIFO path; the tone
    path still uses DMA and sets it.
  - Mono mix for the Maixduino NS4150; 16-bit sample in the lower
    half of each 32-bit PT8211 word
  - I2S0 frame clock follows the Kendryte SDK formula:
    `PLL2 / ((threshold + 1) * 128)`, so the threshold denominator
    is `fs * 128` (not `fs * 32` or `fs * 64`).
  - 44.1 kHz uses PLL2 45.066 MHz; 48 kHz uses 49.111 MHz
  - `!` prints I2S/DMAC/PLL/ISR/TOR diagnostics
- **Network buffering** (`k210_webradio.c`, `k210_esp32.c`)
  - HTTP/ICY receive buffer 3,800 bytes, MP3 buffer 32 KB
  - The NINA `GET_DATABUF_TCP` request is sized to the currently
    available bytes; do **not** wait for a large chunk, because the
    NINA/lwip receive window is only 5,744 bytes.  Waiting for 512+
    bytes fills the window and stalls the sender.
  - PCM is prefilled to about 1.5 s before starting I2S.
  - 60 s hardware run: 0 underruns, minimum ring level 64,256
    frames, 349 reads, 76..3,800 bytes per read.
- **Note**: while `~` is streaming, `+` (tone) is refused because
  the I2S stream owns the audio path.  Stop with `~` first.
- **WebRadio_Japan service notes** (the reference implementation is
  not included)
  - ListenRadio: HLS `playlist.m3u8` / chunklist + MPEG-TS
    (PID 0x101) + **AAC**; implemented below.
  - radiko: `auth1`/`auth2` (X-Radiko-AuthToken, partial key,
    Set-Cookie) + HLS + AAC.
  - JCBA: HTTPS JSON API (`location`, `token`) → **WebSocket +
    Opus**.
  - FM++: WebSocket + AAC.
  - Recommended order: ListenRadio (HLS/TS/AAC) → radiko (auth) →
    JCBA/FM++ (WebSocket/Opus).
- **ListenRadio (HLS + MPEG-TS + AAC)** (`k210_listenradio.c`,
  `k210_aac.c`, `drivers/helix_aac/`)
  - Key `{`: start/stop ListenRadio (the same `AUDIO_TASK` as
    `~`; only one runs at a time).
  - Station 30005 (三角山放送局) is hard-coded for now.  The HLS URL
    is `http://mtist.as.smartstream.ne.jp/30005/livestream/`.
  - Requests need `Origin: https://listenradio.jp` and
    `Referer: https://listenradio.jp/`; without them nginx returns
    403.  Plain HTTP is fine (no TLS).
  - `chunklist.m3u8` lists 25 s MPEG-TS segments
    (`media_<seq>.ts`, 3 entries).  The player starts at the
    second-newest entry and follows the chunklist as it rotates.
  - TS demux: 188-byte packets, audio PID **0x101**, stream type
    0x0F (ADTS AAC), video PID 0x100 (H.264) is discarded.  PES
    headers are stripped at PUSI; complete ADTS frames are fed to
    the decoder.
  - AAC: Helix AAC-LC, fixed-point, `AACInitDecoderPre()` with a
    64 KiB static arena (no heap).  The stream is AAC-LC
    44.1 kHz stereo, ~99 kbps audio in a 128 kbps TS.
  - PCM: decoded frames are duplicated/mixed to stereo and written
    to the existing 131,072-frame PCM ring; I2S starts after about
    1.5 s of prefill at 44.1 kHz.
  - Verified: 4 consecutive 25 s segments, 4,308 AAC frames,
    `err=0`, `under=0`, `level_min=32,000` (0.73 s), 4,411,392 PCM
    frames.  The first segment starts after about 2 s.
  - Helix AAC is under the RealNetworks RPSL/RCSL license; see
    `drivers/helix_aac/readme.txt` and the license headers in the
    sources.
  - The session's final `next=??_?` log line is cosmetic (the
    `current` name is printed while stopping); the stream itself
    stops cleanly.

## DMA usage

- SPI0 LCD: DMAC channel 3 (commands and pixel fills)
- I2S0 audio: DMAC channel 4 for the tone path; the streaming path
  feeds the TX FIFO from the CPU, not DMA
- SD card (SPI1): polled `spi1_xfer`, not DMA (candidate for
  conversion when file/stream buffers are added)
- I2C/BME280, UART console, ESP32 SPI WiFi, RTC, WDT, GPIO: no DMA
  needed
- FFT: use DMA when implemented

## Source layout

```text
fmp3_k210/arch/riscv_gcc/k210/   K210 chip layer
fmp3_k210/target/k210_gcc/       Maixduino target layer
fmp3_k210/build_k210/Makefile    generated build Makefile
tools/certs/                     ESP32 CA bundle tooling
k210_fmp3.bin                    build output (not included)
```
