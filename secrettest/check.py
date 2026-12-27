# SPDX-License-Identifier: GPL-2.0-only
# Open the file test.c sealed with Python's HMAC and OpenSSL's ChaCha20: the format is what secret_h6.c says it is
import hashlib, hmac, subprocess, sys

chip = bytes([0x82, 0xc0, 0x00, 0x04] + list(range(1, 13)))
data = open(sys.argv[1], "rb").read()


def mac(key, message):
    return hmac.new(key, message, hashlib.sha256).digest()


encrypt = mac(chip, b"BareMetal1200 wifi.txt 1 encrypt")
authenticate = mac(chip, b"BareMetal1200 wifi.txt 1 authenticate")
assert len(data) == 149 and data[:8] == b"BMWIFI1\n"
assert mac(authenticate, data[:-32]) == data[-32:]
# OpenSSL's IV for chacha20: the block counter, little-endian, then the nonce
iv = (1).to_bytes(4, "little") + data[8:20]
plain = subprocess.run(["openssl", "enc", "-chacha20", "-K", encrypt.hex(), "-iv", iv.hex()], input=data[20:-32],
                       capture_output=True, check=True).stdout
ssid = plain[1:1 + plain[0]]
passphrase = plain[34:34 + plain[33]]
assert (ssid, passphrase) == (b"Home network", b"a passphrase"), (ssid, passphrase)
print("secrettest: opened by Python and OpenSSL too: OK")
