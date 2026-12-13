#!/bin/sh
cd "$(dirname "$0")/.." && mkdir -p host/out
cc -std=gnu11 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-function -o host/out/tls host/tls.c $(pkg-config --cflags --libs libssl libcrypto) -lcurl && host/out/tls "$@"
