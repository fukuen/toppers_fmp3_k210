# ESP32 NINA certificate partition

The Maixduino's ESP32 runs the Sipeed NINA-W102 firmware.  Its TLS
client (mbedTLS) loads the root CA bundle from the `certs` data
partition at SPI flash offset **0x10000** (128 KiB).  The firmware
calls `mbedtls_x509_crt_parse()` on the NUL-terminated PEM text for
every TLS connection.

The original Sipeed bundle (45 certificates, 60,260 bytes) works, but
adding all modern roots (54 certificates, 73,624 bytes) exhausts the
ESP32 heap and makes every TLS handshake fail.  `roots_min.pem` is a
20-certificate / 29,742-byte selection that was verified on hardware
for:

| Service | Root |
| --- | --- |
| Google | GTS Root R1 / R4 |
| Let's Encrypt (Debian etc.) | ISRG Root X1 / X2 |
| ListenRadio | Amazon Root CA 1-4, Starfield Services G2 |
| JCBA / JPRS | Security Communication RootCA2 (SECOM) |
| radiko | USERTrust RSA / ECC, Sectigo R46 |
| general | DigiCert Global G2/G3/G4, GlobalSign R3/R6/R4/R5 |

## Build the image

```sh
python build_certs.py
```

This writes `certs_min.bin` (131,072 bytes): PEM + NUL + 0xFF padding.
The image is generated, not committed.

## Flash the ESP32

The ESP32 has its own USB serial port (the second FT2232 channel,
`COM6` on the tested Maixduino).  The K210 normally holds ESP32 EN/CS,
so release them first from the K210 console:

- `` ` `` (backtick): release ESP32 EN/CS to high impedance.
- `&`: re-initialise the NINA link after flashing.

Then, on Windows:

```powershell
$env:PYTHONUTF8='1'
python C:\Users\<you>\.platformio\packages\tool-esptoolpy\esptool.py `
  --chip esp32 -p COM6 -b 460800 write_flash -z `
  --flash_mode dio --flash_freq 40m --flash_size 4MB `
  0x10000 tools\certs\certs_min.bin
```

`PYTHONUTF8=1` avoids a cp932 `UnicodeEncodeError` from the esptool
progress bar on Japanese Windows.

The ESP32 application firmware is not included in this repository.
Use the Sipeed Maixduino NINA firmware (the Maixduino-specific change
is the SPIS READY pin, GPIO33 -> GPIO25) or build it from
<https://github.com/sipeed/Maixduino_esp32_fimware>.
