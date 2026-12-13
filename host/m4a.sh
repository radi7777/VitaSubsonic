#!/bin/sh
# M4A-Proben fuer "sh host/live.sh m4a": LC, HE-AAC, mono, moov am Ende, mit Bild; ALAC und kaputte sollen fehlen
rm -rf "$1"; mkdir -p "$1/Mischung"; cd "$1/Mischung" || exit 1
ffmpeg -v error -y -f lavfi -i "color=c=purple:s=600x600:d=0.04" -frames:v 1 p.png
m() { hz=$1; o=$2; shift 2; ffmpeg -v error -y -f lavfi -i "sine=frequency=$hz:duration=20" "$@" "$o" </dev/null; }
A="-metadata album=Mischung -metadata date=2020 -metadata artist=Björk"
m 300 "1 lc.m4a" $A -metadata title="Übergröße" -metadata track=1/5 -ac 2 -c:a aac -b:a 128k
m 400 "2 vorn.m4a" $A -metadata title="Kopf vorn" -metadata track=2 -c:a aac -b:a 96k -movflags +faststart
ffmpeg -v error -y -f lavfi -i "sine=frequency=500:duration=20" -i p.png -map 0 -map 1 -c:v copy -disposition:v attached_pic $A -metadata title="Mit Bild" -metadata track=3 -ar 48000 -c:a aac -b:a 160k "3 bild.m4a" </dev/null
m 600 t.wav -ac 2 -ar 44100
afconvert -f m4af -d aach -b 64000 t.wav "4 he.m4a" && afconvert -f m4af -d aac -b 128000 t.wav "5 apple.m4a" && afconvert -f m4af -d alac t.wav "6 lossless.m4a"
rm -f t.wav p.png; head -c 3000 "1 lc.m4a" > "7 kaputt.m4a"; echo x > "8 leer.m4a"
