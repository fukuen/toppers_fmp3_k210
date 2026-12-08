#!/usr/bin/env python3
"""
Build the 128 KiB ESP32 NINA "certs" partition image from roots_min.pem.

The NINA firmware mmaps the partition at flash 0x10000, reads it as a
NUL-terminated PEM bundle, and calls mbedtls_x509_crt_parse() for every
TLS connection.  The image is the PEM text, one NUL byte, then 0xFF
padding up to 0x20000 bytes.

Usage:
    python build_certs.py [--out certs_min.bin]
"""

import argparse
import hashlib
import os
import sys

PARTITION_SIZE = 0x20000


def main() -> int:
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--pem", default=os.path.join(here, "roots_min.pem"))
    ap.add_argument("--out", default=os.path.join(here, "certs_min.bin"))
    args = ap.parse_args()

    with open(args.pem, "rb") as f:
        pem = f.read().replace(b"\r\n", b"\n").strip() + b"\n"
    if b"-----BEGIN CERTIFICATE-----" not in pem:
        print("no certificates in", args.pem, file=sys.stderr)
        return 1
    if len(pem) + 1 > PARTITION_SIZE:
        print("PEM bundle is too large for the 128 KiB partition",
              file=sys.stderr)
        return 1

    image = bytearray(pem) + b"\x00"
    image += b"\xff" * (PARTITION_SIZE - len(image))
    with open(args.out, "wb") as f:
        f.write(image)

    print("PEM bytes: %d" % len(pem))
    print("image:     %s (%d bytes)" % (args.out, len(image)))
    print("sha256:    %s" % hashlib.sha256(image).hexdigest().upper())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
