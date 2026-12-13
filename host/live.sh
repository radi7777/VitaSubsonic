#!/bin/sh
# Echter Ablauf am Mac: Netz, Dekoder, Listen, Cover. Mit "offline", "radio", "folder" oder "podcast" nur dieser Teil. SERVER/BENUTZER/PASSWORT waehlen einen anderen Server.
cd "$(dirname "$0")/.." && mkdir -p host/out
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
printf 'url=%s\nuser=%s\npassword=%s\nvolume=75\n' "${SERVER:-https://demo.navidrome.org}" "${BENUTZER:-demo}" "${PASSWORT:-demo}" > "$D/config.txt"
mkdir -p host/out/aac
for f in vendor/helix-aac/*.c; do o=host/out/aac/$(basename $f .c).o; [ -f $o ] || cc -w -O2 -fwrapv -DARDUINO -Ivendor/helix-aac/vita -Ivendor/helix-aac -c $f -o $o; done
cc -std=gnu11 -O1 -g -fsanitize=${SAN:-address,undefined} -Wall -Wextra -Wno-unused-function -Wno-deprecated-declarations -o host/out/live host/live.c host/plat_host.c host/gfx_host.c \
  src/ui.c src/vis.c src/core.c src/cover.c src/sub.c src/json.c src/net.c src/stream.c src/player.c src/offline.c src/local.c src/pod.c src/mp4.c src/search.c src/websetup.c host/out/aac/*.o \
  $(pkg-config --cflags --libs freetype2 libssl libcrypto) -lcurl -lm || exit 1
case "$1" in
offline) host/out/live "$D" host/out offline1; find "$D/offline" | sed "s|$D||" | head -40; cat "$D/offline/index.txt"
  sed -i "" "s|^url=.*|url=http://127.0.0.1:9|" "$D/config.txt"; host/out/live "$D" host/out offline2; cat "$D/offline/index.txt" ;;
folder) sh host/musik.sh host/out/musik; host/out/live "$D" host/out folder "$PWD/host/out/musik" ;;
podcast) host/out/live "$D" host/out pod1; ls "$D/podcasts"; host/out/live "$D" host/out pod2 ;;
extra) host/out/live "$D" host/out extra ;;
podsave) host/out/live "$D" host/out podsave1; ls -la "$D/podcasts/files"; cat "$D"/podcasts/*.pos; host/out/live "$D" host/out podsave2; ls "$D/podcasts/files" ;;
m4a) sh host/m4a.sh host/out/m4a; host/out/live "$D" host/out m4a "$PWD/host/out/m4a" ;;
meins) host/out/live "$D" host/out meins "$2" ;;
radio) host/out/live "$D" host/out radio ;;
*) host/out/live "$D" host/out ;;
esac
