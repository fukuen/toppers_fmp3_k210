# K210 hardware results (Maixduino)

Date: 2026-12-06 (Maixduino ESP32 SPI WiFi + WebRadio + HTTPS + ListenRadio)
Image: `k210_fmp3.bin` (148,880 bytes,
SHA-256 `B023EC53F0B7D12DA12EB093D4EE62EBA5B3D705543788BCE5312BEE954E3E62`)

The Maix Go tree and its previous image are not part of this public
repository.  The results below are for the Maixduino.

## Maixduino ESP32 NINA SPI (2026-12-05)

The project returned to the Maixduino.  The onboard ESP32 was not
dead: it runs the Arduino NINA-W102 firmware and its READY line does
go low about 450 ms after reset.  The old K210 driver never saw it
because of three bugs:

1. **Time unit**: FMP3 `dly_tsk()` is in microseconds.  The old
   driver used `dly_tsk(1000)` as if it were one second, so it waited
   about 1 ms after reset instead of 500 ms + boot time.
2. **Chip select**: the old driver released CS before clocking the
   request and asserted it after the transfer.  NINA requires CS low
   for the whole packet.
3. **Slave select**: the response was clocked without setting the
   DesignWare `SER` (SS0) bit, so MISO read back as `0xFF`.

The corrected driver follows the NINA server state machine
(`SPIS.cpp`): READY low -> CS low -> READY high -> clock -> CS high;
the ESP32 then processes the command, queues the response, and drives
READY low again.

Pin map (Maixduino):

| Function | K210 pins |
| --- | --- |
| ESP32 SPI1 | SCLK=IO27, MOSI=IO28, MISO=IO26 |
| ESP32 CS | IO25 / GPIOHS10, active low |
| ESP32 EN | IO8 / GPIOHS11, active high |
| ESP32 READY | IO9 / GPIOHS12, active low |

Verified with `&`:

```text
ESP32 RDY before boot wait=1
ESP32 ready after 446 ms
ESP32 firmware=1.4.0
ESP32 joining WiFi...
ESP32 WiFi status=1
...
ESP32 WiFi status=3
ESP32 WiFi connected
ESP32 WiFi IP=<IP>
ESP32 WiFi GW=<gateway>
ESP32 WiFi mask=255.255.255.0
ESP32 WiFi test OK
```

Verified with `*` (DNS + TCP + HTTP GET):

```text
ESP32 DNS example.com=172.66.147.243
ESP32 TCP connect example.com:80 socket=0
ESP32 TCP established socket=0
ESP32 HTTP: HTTP/1.1 200 OK
ESP32 HTTP test OK
```

Verified with `#` (continuous MP3 stream):

```text
ESP32 WiFi RSSI=-59 dBm
ESP32 DNS icecast.omroep.nl=145.58.50.39
ESP32 TCP connect icecast.omroep.nl:80 socket=0
ESP32 TCP established socket=0
ESP32 stream header: HTTP/1.0 200 OK
ESP32 stream header bytes=414
ESP32 stream bytes=81946 time_ms=5120
ESP32 stream rate=16004 bytes/s
ESP32 stream test OK
```

16,004 bytes/s is a 128 kbps stream.  The 192 kbps stream from the
same Icecast server was not sustained at 4.5 MHz SPI; 9 MHz produced
corrupted MISO data on this board.  Keeping 4.5 MHz and reading
`GET_DATABUF_TCP` directly in 3.8 KB chunks is the reliable
configuration.

## WebRadio playback (2026-12-05)

`~` starts `http://stream.radioparadise.com/mp3-128`
(44.1 kHz stereo, 128 kbps) and `~` again stops it.  The stream task
parses the HTTP/ICY header, removes the `icy-metaint` metadata
blocks, decodes with minimp3, prefills the shared PCM ring, and
hands playback to the hart1 I2S DMA loop.

Captured log:

```text
WebRadio header metaint=16000 rate=44100
WebRadio I2S start rate=44100
WebRadio frames=200 pcm=228096 under=0
WebRadio in=86664 dec_us=335879 buf=3832
WebRadio rate=44100 ch=2 br=128
...
WebRadio frames=391 pcm=448128 under=0
WebRadio in=168232 dec_us=654069 buf=5565
WebRadio rate=44100 ch=2 br=128
...
WebRadio frames=582 pcm=668160 under=0
WebRadio in=247752 dec_us=972669 buf=5250
WebRadio rate=44100 ch=2 br=128
WebRadio stop requested
WebRadio stopped frames=634 pcm=728064
```

The PCM frame rate is 44,006 frames/s (220,032 frames per 5 s
interval), matching 44.1 kHz.  Underruns are zero after the prefill.
Decode time is about 0.34 s per 5 s interval (about 7% of one hart).

Key fixes for playback:

- **I2S0 frame clock**: the threshold denominator must be `fs * 32`,
  not `fs * 64`.  With 64 the stream played at 2x speed
  (92k frames/s) and underran constantly.
- **PCM prefill**: decode about 0.5 s before starting I2S; otherwise
  the first DMA buffers are followed by silence.
- **PCM ring**: 32,768 stereo frames (0.74 s) to absorb network jitter.
- **ESP32 low-power mode**: disabled with NINA `SET_POWER_MODE=0`
  after joining.
- **ICY metadata**: after a metadata block, `audio_left` must be
  reset to `metaint`; otherwise the following audio bytes are
  misread as another metadata length.

After stopping the stream, `+` still plays the 1 kHz tone
(`tone written=66150`, `pll2_hz=45066666`, `i2s_thr=31`).
`!` prints I2S/DMAC/PLL diagnostics.

### Stutter diagnosis and buffering (2026-12-05)

The first WebRadio build stuttered even though the 5 s underrun count
was low.  Instrumentation showed:

- NINA `GET_DATABUF_TCP` reads as small as 12/64 bytes
- the NINA `sdkconfig` has `CONFIG_TCP_WND_DEFAULT=5744` (about
  0.36 s at 128 kbps)
- the PCM ring minimum level reached 0, so the producer fell behind

Increasing only the K210 request size was not enough.  Waiting for
512+ bytes before reading actually filled the small NINA/lwip
receive window and stalled the sender.  The final policy is:

- read whatever `AVAIL_DATA_TCP` reports immediately (read-any)
- use the available size as the `GET_DATABUF_TCP` request size
  (up to 3,800 bytes)
- MP3 buffer 32 KB, PCM ring 131,072 frames (3 s), I2S DMA buffers
  2,048 frames
- prefill about 1.5 s of PCM before starting I2S
- if the ESP32 READY/firmware response is corrupted, reset and retry

60 s capture:

```text
WebRadio frames=210 pcm=240768 under=0
WebRadio tcp reads=44 bytes=96604 zero=1414
WebRadio tcp min=440 max=2904 level_min=64256
WebRadio in=96604 dec_us=351682 buf=9607
WebRadio rate=44100 ch=2 br=128 tor=0
...
WebRadio frames=2203 pcm=2536704 under=0
WebRadio tcp reads=349 bytes=913104 zero=2408
WebRadio tcp min=76 max=3800 level_min=64256
WebRadio in=913104 dec_us=3718159 buf=10200
WebRadio rate=44100 ch=2 br=128 tor=0
```

`under=0` for the whole run, and `level_min=64256` is the initial
prefill level (the ring never dropped below about 1.46 s).
`tcp min` is a cumulative startup value; steady-state reads reach
3,800 bytes.  This is sufficient for 128 kbps MP3 without changing
the ESP32 NINA firmware.

If a longer run or a higher-bitrate stream still stalls, the next
step is to rebuild the NINA firmware with a larger
`CONFIG_TCP_WND_DEFAULT` (16 KB/32 KB) and `CONFIG_TCP_RECVMBOX_SIZE`.

### Periodic clicks: DMA boundary removed (2026-12-05)

After the network buffering fixes, a periodic click remained.  The
I2S streaming originally used a DMA ping-pong: at every 46 ms buffer
boundary it waited for the previous DMA to complete before starting
the next buffer.  That wait was the click source.  hart1 is a
bare-metal amp core with `mie = 0`, so FMP3 tasks cannot preempt it;
the problem was the DMA boundary itself, not task scheduling.

The streaming path now feeds the I2S TX FIFO directly from the CPU:

- wait for `ISR.TXFE` and write `LEFT_RXTX` / `RIGHT_RXTX`
- no DMAC channel for WebRadio; no buffer-boundary wait
- `CCR.DMA_TX_EN = 0` for the CPU FIFO path
- TX FIFO trigger level 16 words (about 0.18 ms of margin)
- I2S0 threshold restored to the SDK formula `PLL2/((thr+1)*128)`
  (`fs * 128`); the earlier `fs * 32` value was 1/4 rate

20 s capture:

```text
WebRadio frames=224 pcm=255744 under=0
WebRadio tcp reads=47 bytes=100864 zero=1462
WebRadio tcp min=376 max=2904 level_min=66560
WebRadio in=100864 audio=101511 dec_us=375205
WebRadio rate=44100 ch=2 br=128 buf=7888
WebRadio tor=0
...
WebRadio frames=440 pcm=504576 under=0
WebRadio tcp min=120 max=2904 level_min=66560
WebRadio in=191744 audio=192385 dec_us=738125
WebRadio rate=44100 ch=2 br=128 buf=8483
WebRadio tor=0
```

`under=0`, `tor=0`, and the PCM ring never dropped below the
1.5 s prefill.  The tone path (`+`) still uses DMA and continues to
work after the stream stops.

### Console logging and ICY metadata (2026-12-05)

Two more sources of audio disturbance were found:

- `LOGTASK` priority 3 was higher than the old WebRadio task
  priority 6, and `sio_snd_chr()` polls the UART TX FIFO per
  character (about 4.3 ms for a 50-byte line at 115200 bps).
- `TASK1_1 is running...` is a **NOTICE** message, so the `q`
  command (mask NOTICE) did not suppress it.
- The HTTP request asked for `Icy-MetaData: 1`.  Radio Paradise's
  metadata blocks consumed enough bandwidth that a 5 s interval
  could lose about 10 KB of audio and underrun.

Changes:

- WebRadio task priority is now **2**, above `LOGTASK` (3).
- The periodic `TASK1_1` NOTICE log is skipped while the WebRadio
  stream is running; it resumes after `~` stops.
- The HTTP request no longer sends `Icy-MetaData: 1`; the server
  returns `metaint=0`, so all received bytes are audio.
- The ICY extractor remains for servers that send metadata anyway.

60 s capture with the final configuration:

```text
WebRadio header metaint=0 rate=44100
WebRadio frames=211 pcm=240768 under=0
WebRadio in=97648 audio=98561 dec_us=350252
WebRadio rate=44100 ch=2 br=128 buf=10372
WebRadio tor=0
...
WebRadio frames=2351 pcm=2706048 under=0
WebRadio in=989784 audio=990697 dec_us=3941490
WebRadio rate=44100 ch=2 br=128 buf=8075
WebRadio tor=0
WebRadio stop requested
WebRadio stopped frames=2395 pcm=2756736
```

Twelve consecutive 5 s intervals show `under=0`, `level_min=66560`
(the 1.5 s prefill), `tor=0`, and steady 44 k PCM frames/s.  Raw and
audio byte counts match, confirming the metadata overhead is gone.
The UART log task still runs at low priority, but it cannot preempt
the audio task; the remaining UART polling is effectively hidden.

The Maixduino is a mono NS4150 path, so the decoder mixes L+R and
uses a volume of 32/256.  The Maix Go tree keeps a stereo PAM8403
path and can use the same PCM ring with a different I2S writer.

The driver implements the NINA commands `GET_FW_VERSION`,
`SET_PASSPHRASE`, `GET_CONN_STATUS`, `GET_IPADDR`,
`REQ_HOST_BY_NAME`, `GET_HOST_BY_NAME`, `GET_SOCKET`,
`START_CLIENT_TCP`, `SEND_DATA_TCP`, `AVAIL_DATA_TCP`,
`GET_DATABUF_TCP`, and `STOP_CLIENT_TCP`.  The 16-bit parameter
length encoding used by `SEND_DATA_TCP` and `GET_DATABUF_TCP` is
supported.

Diagnostics:

- `?` prints FPIOA/GPIO/SPI state and the current READY level.
- `%` resets the ESP32 and logs every READY transition for 10 s.
- `@` toggles NINA request hex dumps.

### ESP32 NINA firmware recovery

The recovery image is **not included** in this repository.  Use the
Sipeed Maixduino NINA firmware from
<https://github.com/sipeed/Maixduino_esp32_fimware> (the
Maixduino-specific change is the SPIS READY pin, GPIO33 -> GPIO25).

```text
Sipeed Maixduino NINA firmware (not included)
SHA-256 055AE96ADC845317A5CDB00D8DA5545F0D52194836945FC820951A22BCF1F1AE
```

Flash it on the **ESP32 USB serial port** (the second COM port, not
the K210 console) with Espressif Flash Download Tools or esptool.py:

```text
address 0x0
SPI mode DIO
SPI speed 40 MHz
flash size 32 Mbit (4 MB)
baud 115200
```

Example with the PlatformIO esptool:

```powershell
python C:\Users\user\.platformio\packages\tool-esptoolpy\esptool.py `
  --chip esp32 --port COMx --baud 115200 erase_flash
python C:\Users\user\.platformio\packages\tool-esptoolpy\esptool.py `
  --chip esp32 --port COMx --baud 115200 write_flash -z `
  --flash_mode dio --flash_freq 40m --flash_size 4MB `
  0x0 (Sipeed Maixduino NINA firmware, not included)
```

After flashing, the ESP32 boot log on its own USB serial port prints
the AP/STA MAC addresses at 115200.  The K210 `%` command should then
show READY going high -> low after the reset.

### ESP32 HTTPS / TLS (2026-12-06)

TLS runs on the ESP32 NINA firmware's mbedTLS; the K210 only uses the
NINA TLS socket (`START_CLIENT_TCP` type 2, hostname form).  No K210
mbedTLS/wolfSSL is linked.  Verified with `/`:

```text
HTTPS test host=www.google.com
ESP32 time=1796484647
ESP32 TLS connect www.google.com:443 socket=0
ESP32 TLS established socket=0
ESP32 HTTPS: HTTP/1.0 200 OK
ESP32 HTTPS test OK
```

Other hosts:

| Host | Chain | Result |
| --- | --- | --- |
| www.debian.org | Let's Encrypt Root YR -> ISRG Root X1 | HTTP/1.1 200 OK |
| listenradio.jp | Amazon RSA 2048 S25 -> Amazon Root CA 1 | HTTP/1.1 403 (TLS OK) |
| www.jcbasimul.com | JPRS DV RSA CA 2024 G1 -> SECOM TLS RSA Root CA 2024 -> Security Communication RootCA2 | HTTP/1.1 200 OK |
| radiko.jp | Sectigo DV R36 -> Sectigo R46 -> USERTrust RSA | HTTP/1.1 200 OK |

The root CA bundle is the ESP32 `certs` partition at flash `0x10000`
(128 KB).  The original 45-cert / 60,260-byte bundle worked.  Adding
9 roots (54 certs / 73,624 bytes) made **every** TLS handshake fail,
including Google; the chains verified with OpenSSL, so this was an
ESP32 mbedTLS RAM limit, not a bad certificate.  The final bundle is
20 certs / 29,742 bytes and supports GTS, ISRG Root X1/X2, Amazon,
SECOM, USERTrust, DigiCert, GlobalSign and Sectigo.

Files:

```text
tools/certs/roots_min.pem   29,742 bytes
tools/certs/certs_min.bin  128 KB, SHA-256
  D904EE4C8BC50EF67E7385551DC715576571F1A00CDC4C0A9613CD8A8725AD78
```

Flashing the partition (K210 console `` ` `` releases EN/CS first):

```powershell
$env:PYTHONUTF8='1'
python C:\Users\user\.platformio\packages\tool-esptoolpy\esptool.py `
  --chip esp32 -p COM6 -b 460800 write_flash -z `
  --flash_mode dio --flash_freq 40m --flash_size 4MB `
  0x10000 tools\certs\certs_min.bin
```

Diagnostics: `.` toggles NINA `SET_DEBUG` (COM6, 115200), `,` prints
the ESP32 epoch time, `:` pulses ESP32 EN, `` ` `` releases EN/CS for
esptool.  `;` reads `https://stream.radioparadise.com/mp3-128` for 5 s
through the TLS socket:

```text
ESP32 TLS established socket=0
ESP32 stream header: HTTP/1.1 200 OK
ESP32 stream bytes=71073 time_ms=5265
ESP32 stream rate=13497 bytes/s
ESP32 TLS stream test OK
```

The Sipeed fork's Maixduino-specific change is only the SPIS
READY pin (GPIO33 -> GPIO25); the ADC/UDP changes are optional.

### ListenRadio: HLS + MPEG-TS + AAC (2026-12-06)

`{` starts ListenRadio (station 30005, 三角山放送局) through the
same `AUDIO_TASK` as `~`.  The URL is plain HTTP:

```text
http://mtist.as.smartstream.ne.jp/30005/livestream/chunklist.m3u8
```

The smartstream server returns 403 unless the request carries
`Origin: https://listenradio.jp` and
`Referer: https://listenradio.jp/`.  The chunklist contains three
25 s MPEG-TS segments.  The TS audio PID is **0x101** (stream type
0x0F, ADTS AAC-LC 44.1 kHz stereo); video PID 0x100 is discarded.
Helix AAC-LC decodes the ADTS frames into the existing PCM ring.

Captured log:

```text
ListenRadio start requested
AAC decoder ready (arena 65536 bytes)
ListenRadio chunklist seq=113335 count=3
ListenRadio start media_113336.ts
ListenRadio segment media_113336.ts len=399876
ListenRadio I2S start rate=44100
ListenRadio seg=1 bytes=399876 ts=399876 frames=1077 err=0
ListenRadio pcm=1102848 under=0 level_min=35328 next=media_113337.ts
ListenRadio seg=2 bytes=797872 ts=797872 frames=2154 err=0
ListenRadio pcm=2205696 under=0 level_min=32256 next=media_113338.ts
...
ListenRadio seg=4 bytes=1600444 ts=1600444 frames=4308 err=0
ListenRadio pcm=4411392 under=0 level_min=32000
ListenRadio stopped seg=4 ts=1600444 frames=4308 err=0
```

Four consecutive 25 s segments played with **0 AAC decode errors**
and **0 PCM underruns**; the ring minimum was 32,000 frames
(0.73 s).  The audio starts about 2 s after `{`.  The final
`next=??_?` line is cosmetic (the name is printed while stopping).

## Maix Go migration (2026-12-03)

> Historical note: the Maix Go tree (`fmp3_k210.go/`) is not part of
> this public repository.  This section is kept for project history.

The Maixduino's onboard ESP32 failed (`RDY` stayed high, no SPI
response), so the project moved to a Maix Go.  The Maix Go uses the
M1W core module with an **ESP8285** on UART1 (AT firmware), not the
ESP32 WiFi-shield SPI bridge.

Pin map used by the Maix Go build:

| Function | K210 pins |
| --- | --- |
| Console (UARTHS) | IO4 RX, IO5 TX |
| ESP8285 UART1 | IO6 RX, IO7 TX, IO8 EN |
| SD card (SPI1) | IO26 MISO, IO27 SCLK, IO28 MOSI, IO29 CS |
| I2C1 (BME280/touch) | IO30 SCL, IO31 SDA |
| I2S0 DAC (PT8211) | IO35 SCLK, IO33 WS, IO34 DA |
| Audio PA enable | IO32 (GPIOHS16, active high) |
| LCD (ST7789V, 8-bit) | CS=IO36, RST=IO37, DC=IO38, WR=IO39, D0-D7=IO40-IO47 |
| RGB LED | IO14 R, IO12 G, IO13 B (active low) |
| Keys | KEY0=IO16, KEY1=IO15, KEY2=IO17 |

Changes in this image:

- GPIO RGB LED mapping changed to the Maix Go order (R=IO14, G=IO12,
  B=IO13).
- I2S audio PA enable moved from IO2 to IO32; the Maix Go uses a
  PT8211 + PAM8403 audio path.
- The Maixduino PWM backlight driver is no longer built (IO17 is KEY2
  on Maix Go and the LCD backlight is not K210-controlled).
- `k210_esp32.c` was replaced by `k210_esp8285.c` (UART1 + AT
  commands).  `&` = WiFi test, `*` = HTTP test.
- LCD inversion toggle added as `$` for panels that need INVON.

The Maixduino driver results below were captured before the board
change and remain valid for the shared LCD/SD/I2C/RTC/WDT/AMP/I2S
code paths.

Timer calibration run (temporary image): `mtime 688461 ticks =
7745186 Hz` for 1024 bytes at 115200 bps.  The final image uses the
nominal 7.8 MHz (39/5) rational conversion and no longer prints the
calibration line.

## Maix Go test procedure

1. Flash `k210_fmp3.bin` with `-B goE` (or `goD`) and open the Maix Go
   USB serial port at 115200 8N1.
2. Confirm the FMP3 banner and task messages.
3. Press `M` / `N` to check the LCD.  If the colors are inverted,
   press `$` (INVON/INVOFF).  `N` also proves the 8-bit LCD bus and
   rotation.
4. Press `L` to cycle the RGB LED and read KEY0.
5. Press `+` to play the 1 kHz I2S tone.  On Maix Go the amplifier
   enable is IO32; the speaker should be quiet but clean.
6. Press `&` for the ESP8285 WiFi test.  Expected:

   ```text
   ESP8285 AT firmware ready
   ESP8285: AT version:...
   ESP8285: SDK version:...
   ESP8285: ...
   ESP8285 WiFi connected IP=192.168.x.x
   ESP8285 WiFi test OK
   ```

7. Press `*` for the HTTP test.  Expected:

   ```text
   ESP8285 HTTP: HTTP/1.0 200 OK
   ESP8285 HTTP test OK
   ```

8. `D` (SD), `J`/`P` (I2C/BME280), `R`/`X` (RTC), `T`/`F`/`U` (WDT),
   `H`/`K` (AMP) remain available.

If `&` fails:

- `ESP8285 no response (AT)`: check that the M1W module's ESP8285 is
  populated and that the AT firmware is present.  The Maix Go uses the
  internal ESP8285; there is no external ESP32.
- The driver resets the ESP8285 through IO8.  If the module stays in
  download mode, the AT firmware will not answer.
- `ESP8285 WiFi join failed`: check the SSID/password and the 2.4 GHz
  band (ESP8285 is 2.4 GHz only).

## Result

**PASS (single-core FMP3).**  The image boots on the Maixduino and runs
the FMP3 sample:

- TOPPERS/FMP3 3.4.0 banner is printed.
- PRC1 (hart 0) starts and `local_inirtn` runs.
- System logging task starts on port 1.
- Server task and sample main task run.
- `TASK1_1` runs repeatedly and increments its counter.
- Cyclic handler selection (`cycid 1`) is reported by the main task.
- **Serial keyboard input works**: typing `2` produced
  `select TASK1_2`, so UARTHS RX / PLIC 33 and `serial_rea_dat()` are
  functioning.
- **Cyclic handler and timer work**: typing `c` produced `#sta_cyc(1)`
  and `cyclic_handler 1 on prc1 start!`, and the running task rotated
  TASK1_1 -> TASK1_2 -> TASK1_3 -> TASK1_1.
- **Alarm works**: typing `b` produced
  `#sta_alm(ALMHDR1, 5000000)` followed by
  `alarm_handler 1 on prc1 start!` and TASK1_2 execution.
  With the old `MTIMER_FREQ_MHZ=1`, the 5 s alarm fired in about
  1-2 s.  After the 39/5 correction, the 5 s alarm fires at the
  expected time; the cyclic period is about 2 s as configured.
- **WDT0 verified**: `T` starts the watchdog and the board resets
  after about 10 s as expected.  `CCVR` counts at half the WDT clock,
  so the `F` remaining-time display was corrected to match.
- **RTC and LCD verified**: `X` → `R` shows 2026-12-02 12:34:56 and
  the seconds advance; `N` shows the L/P mode letter and the DMA
  white bar is gone.
- **PWM backlight driver added**: IO17 is the Maixduino LCD
  backlight (active-low PMOS, on by default).  TIMER0 channel 0 is
  routed to IO17 at 20 kHz; `O` cycles 100/75/50/25/0 %.
  Hardware test pending.
- **AMP foundation added**: hart1 is no longer parked; it runs a
  bare-metal monitor with a shared-memory mailbox and heartbeat.
  `H` toggles the heartbeat, `K` pings and prints status.
  Hardware test pending.
- **I2S tone verified (Maixduino)**: the audio path is a PT8211
  16-bit DAC + NS4150 mono PA.  hart1 plays a clean low-volume 1 kHz
  tone via I2S0 (IO35/IO33/IO34, PA IO2, amplitude 1600) using 32
  SCLK per frame, RIGHT_JUSTIFYING_MODE, two 32-bit words per frame
  with the 16-bit sample in the lower half, DMAC channel 4, trigger
  6, threshold 15.  PLL2 is 45.066 MHz with select-aware frequency
  calculation; the DMA wait timeout is 500M.  `K` reports
  written/pll2_lock/overrun/pll2_hz/i2s_thr.
- **OV2640 camera preview added**: DVP on IO40-47 (SCCB, RST, VSYNC,
  PWDN, HREF, XCLK, PCLK), 320x240 RGB565 into two frame buffers,
  displayed through the existing ST7789 SPI0 DVP path.  `~` previews
  100 frames.  Hardware test pending (camera connected, LCD output
  may need byte/pixel order adjustment).
- **ESP32 WiFi on Maixduino failed**: the onboard ESP32 stopped
  responding (RDY stayed high, `ESP32 fw error=-2`).  This is why the
  project moved to Maix Go.  The old SPI driver was removed.
- **ESP8285 WiFi works (Maix Go)**: the M1W module is powered by
  driving IO0 low, then the ESP8285 is reset by IO8 high -> low ->
  high.  K210 UART1 on IO6/IO7 at 115200 is used (FMP3 `dly_tsk` is
  in microseconds, so all waits are scaled by 1000).  `&` prints the
  AT firmware version, joins `<SSID>`, and reports
  `WIFI CONNECTED` / `ESP8285 WiFi test OK`.
  - The station-IP display is currently garbled; the join itself
    succeeds.  The `AT+CIFSR` parser needs a raw-response fix.
  - `*` performs a TCP HTTP GET to `example.com` and prints the
    first response line; HTTP test pending.
- **WDT default state**: FMP3 does not enable or feed the K210 WDT.
  WDT0 is off after reset; only the sample `T` command enables it,
  and `F`/`U` feed or stop it.  There is no kernel-side watchdog
  task or automatic clear.
- **BME280 works over hardware I2C1**: `P` returns a plausible
  temperature.  The initial pressure result was invalid because the
  driver mixed the 32-bit and 64-bit Bosch formulas; it now uses the
  full 64-bit compensation.  Humidity was in the sensor's 1/1024 %RH
  units and is now scaled to 0.01 %.  `J` was simplified to two
  register probes (0x76/0x77) to avoid the long bus scan.
- **RGB LED mapping corrected**: the Maixduino LED is not IO3; it is
  the active-low RGB LED on IO13=R, IO12=G, IO14=B.  `L` now cycles
  red/green/blue/white/off.
- **ST7789 LCD works**: after the SPI0 DVP 8-bit + SPI TX DMA path
  was aligned with the ASP/Kendryte driver, `M` displays red, green,
  blue, white, black in sequence.  The default rotation is landscape
  320x240; portrait/mirrored rotations are available through
  `k210_lcd_set_rotation()`.
- **SD card works**: `D` initializes the SPI1 card.  Captured log:
  `SD: SPI1 initialized`, `CMD0 r=1`, `CMD8 r=1`,
  `ACMD41 retry=88`, `CID read ok`,
  `K210 SD type=2 CID=744a605553445531201000cc0300fcc1`.
  Type 2 means SDHC; hardware CS is SPI1_SS3 on FPIOA 29.
- **Exit works**: typing `Q` produced `Sample program ends.`,
  `global_terrtn`, `local_terrtn`, and the buffered-message dump.
  (`q` alone only changes the log mask.)  An earlier image truncated
  the very last line at `counte` because `sio_terminate()` disabled TX
  before the FIFO drained.  The final image leaves TX enabled at
  termination and the complete final line was verified.

## Captured serial log

```text
TOPPERS/FMP3 Kernel Release 3.4.0 for Maixduino <K210, RISC-V> (Dec  2 2026, 17:17:08)
Copyright (C) 2000-2003 by Embedded and Real-Time Systems Laboratory
                            Toyohashi Univ. of Technology, JAPAN
Copyright (C) 2004-2026 by Embedded and Real-Time Systems Laboratory
            Graduate School of Information Science, Nagoya Univ., JAPAN

Processor 1 start.
local_inirtn exinf = 1, counter = 1
System logging task is started on port 1.
Server task 1 starts.
Sample program starts (exinf = 1).
select TASK1_1
select cycid 1
select almid 1
select processor 1
select class     1
TASK1_1 is running on prc1 (001) .   |
TASK1_1 is running on prc1 (002) .   |
TASK1_1 is running on prc1 (003) .   |
TASK1_1 is running on prc1 (004) .   |
TASK1_1 is running on prc1 (005) .   |
TASK1_1 is running on prc1 (006) .   |
TASK1_1 is running on prc1 (007) .   |
TASK1_1 is running on prc1 (008) .   |
```

After typing `2` and `c`:

```text
select TASK1_2
select cycid 1
select almid 1
select processor 1
select class     1
TASK1_1 is running on prc1 (076) .   |
...
#sta_cyc(1)
cyclic_handler 1 on prc1 start!
TASK1_2 is running on prc1 (001) .     +
...
cyclic_handler 1 on prc1 start!
TASK1_3 is running on prc1 (001) .       *
...
cyclic_handler 1 on prc1 start!
TASK1_1 is running on prc1 (1168) .   |
...
cyclic_handler 1 on prc1 start!
TASK1_2 is running on prc1 (009) .     +
```

Alarm test:

```text
#sta_alm(ALMHDR1, 5000000)
TASK1_1 is running on prc1 (809) .   |
...
TASK1_1 is running on prc1 (826) .   |
alarm_handler 1 on prc1 start!
TASK1_2 is running on prc1 (001) .     +
...
```

Exit test (`Q`):

```text
global_terrtn exinf = 0, counter = 3
-- buffered messages --
Sample program ends.
local_terrtn exinf = 1, counter = 2
global_terrtn exinf = 0, counter = ...
```

## Notes

- The early `FMP3 K210: hart0 boot` line was removed from the port: it
  printed before the kernel UART initialization and could appear
  garbled.  The TOPPERS banner is the reliable boot indicator.
- Serial keyboard input is verified for `2` (`select TASK1_2`).  The
  running `TASK1_1` keeps printing after the selection because its
  display name is fixed by `exinf`; `select TASK1_2` only changes the
  target of later operations.  Press `c` to start the cyclic handler
  (priority rotation among TASK1_1/2/3), `b` for the alarm, and `Q` to
  terminate.
- The cyclic handler and alarm (`b`) are verified; after the timer
  correction the alarm is about 5 s and the cyclic period about 2 s.
- `q` is not an exit command in the sample; it changes the system-log
  mask.  Use `Q` (uppercase) or Ctrl-C to terminate.
- Timer calibration: measured mtime 7,745,186 Hz; the port uses
  7.8 MHz (39/5).  The corrected image has been verified for the 5 s
  alarm and ~2 s cyclic period.
- The previous image truncated the final `global_terrtn` line because
  `sio_terminate()` disabled TX while bytes were still in the FIFO.
  The final image leaves TX enabled during termination and lets the
  FIFO drain; the complete final line was verified on hardware.
- SMP remains unavailable on K210.
