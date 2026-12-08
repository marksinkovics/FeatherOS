#!/usr/bin/env python3
"""Writes auth_hash_vectors.txt, the outside oracle of auth_vector_tests.cpp.

Lines "sha256 <length> <digest>" hash the bytes 0, 1, 2, ... of that length.
Lines "pbkdf2 <length> <iterations> <key>" derive from a password of that many
bytes (the letters a to z repeated) and the salt 0 to 15.
"""

import hashlib
import pathlib

SALT = bytes(range(16))
ITERATIONS = 5


def main():
    lines = []
    for length in range(131):
        message = bytes(range(length))
        lines.append(f"sha256 {length} {hashlib.sha256(message).hexdigest()}")
    for length in (1, 64, 65, 255):
        password = bytes(ord("a") + index % 26 for index in range(length))
        key = hashlib.pbkdf2_hmac("sha256", password, SALT, ITERATIONS)
        lines.append(f"pbkdf2 {length} {ITERATIONS} {key.hex()}")
    path = pathlib.Path(__file__).with_name("auth_hash_vectors.txt")
    path.write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
