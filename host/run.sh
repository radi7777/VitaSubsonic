#!/bin/sh
# Vorschau und Test am Mac (braucht freetype, pkgconf)
cd "$(dirname "$0")/.." && mkdir -p host/out
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -o host/out/test host/test.c host/gfx_host.c src/ui.c src/vis.c \
  $(pkg-config --cflags --libs freetype2) -lm && host/out/test host/out
