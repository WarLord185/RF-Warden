#!/usr/bin/env python3
"""Decrypts an rf-warden SD log (RFWnnnn.LOG) to text.  Needs: pip install cryptography
Usage: decrypt_log.py RFW0001.LOG <64-hex-character log key>   (see PRINT_LOG_KEY in board.h)"""
import struct
import sys

from cryptography.hazmat.primitives.ciphers.aead import AESGCM


def records(blob, key):
    gcm, i = AESGCM(key), 0
    while i + 2 <= len(blob):
        n = struct.unpack_from("<H", blob, i)[0]
        end = i + 2 + 12 + n + 16
        if end > len(blob):
            break  # power was cut in the middle of the last record
        yield gcm.decrypt(blob[i + 2:i + 14], blob[i + 14:end], None).decode("ascii", "replace")
        i = end


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        for line in records(f.read(), bytes.fromhex(sys.argv[2])):
            print(line)
