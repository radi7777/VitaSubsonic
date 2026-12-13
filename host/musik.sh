#!/bin/sh
# Kleiner Bestand mit allen Eigenheiten fuer den Folder-Test: sh host/musik.sh <ordner>
rm -rf "$1"; mkdir -p "$1/Nachtfahrt/CD1" "$1/Nachtfahrt/CD2" "$1/80s" "$1/Ohne Etikett"; cd "$1" || exit 1
m() { hz=$1; out=$2; shift 2; ffmpeg -v error -y -f lavfi -i "sine=frequency=$hz:duration=${T:-8}" "$@" "$out" </dev/null; }
ffmpeg -v error -y -f lavfi -i "color=c=orange:s=900x700:d=0.04" -frames:v 1 cover.tmp.jpg; ffmpeg -v error -y -f lavfi -i "color=c=teal:s=500x500:d=0.04" -frames:v 1 pic.tmp.png
a="-metadata album=Nachtfahrt -metadata date=2019-05-01"
m 300 "Nachtfahrt/CD1/01 a.mp3" $a -metadata title="Übergröße – Ночь" -metadata artist="Björk & Co" -metadata track=1/2 -metadata disc=1 -id3v2_version 3 -b:a 192k
m 400 "Nachtfahrt/CD1/02 b.flac" $a -metadata title="Zweiter" -metadata artist="Björk & Co" -metadata track=2 -metadata disc=1
m 500 "Nachtfahrt/CD2/01 c.mp3" $a -metadata title="Dritter" -metadata artist="Björk & Co" -metadata track=1 -metadata disc=2 -id3v2_version 4 -q:a 4
m 600 "Nachtfahrt/CD2/02 d.mp3"  -map_metadata -1 -id3v2_version 0 -write_xing 0 -b:a 128k
printf '[00:00.00]eins\n[00:02.00]zwei\n[00:04.00]drei\n' > "Nachtfahrt/CD1/01 a.lrc"
mv cover.tmp.jpg "Nachtfahrt/CD1/folder.jpg"
for i in 1 2 3 4 5; do ffmpeg -v error -y -f lavfi -i "sine=frequency=${i}50:duration=8" -i pic.tmp.png -map 0 -map 1 -c:v copy -metadata title="Hit $i" -metadata artist="Band $i" -metadata album="Best of $i" -metadata track=9 -id3v2_version 3 -b:a 128k "80s/0$i Hit $i.mp3" </dev/null; done
m 700 "Ohne Etikett/03 Jemand - Etwas Schönes.mp3" -map_metadata -1 -id3v2_version 0 -write_xing 0 -b:a 96k
python3 - <<'P'
def v1(t,a,l,y,n): return b'TAG'+t.ljust(30,b'\0')+a.ljust(30,b'\0')+l.ljust(30,b'\0')+y+b'\0'*29+bytes([n,255])
open('Nachtfahrt/CD2/02 d.mp3','ab').write(v1(b'Vierter','Björk & Co'.encode('latin1'),b'Nachtfahrt',b'2019',2))
P
echo kaputt > "Ohne Etikett/kaputt.mp3"; echo x > "80s/._01 Hit 1.mp3"; rm -f pic.tmp.png
