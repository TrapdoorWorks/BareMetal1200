# secrettest

Tests `h6/secret_h6.c`, which keeps the Wi-Fi settings on the stick, on a PC. SHA-256, HMAC-SHA256 and ChaCha20 are
checked against the vectors of FIPS 180-2, RFC 4231 and RFC 8439; the file is sealed and opened again, refused with any
bit changed or with another chip ID, and, with python3 and openssl there, opened by those too.

Needs gcc; no other dependencies.

    secrettest/run.sh
