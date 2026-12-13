# VitaSubsonic

A music player for the PS Vita, for **Navidrome / Subsonic** servers, your **own
music files**, **internet radio** and **podcasts**. Version 00.40.
The Vita sibling of [AmiSubsonic](https://github.com/radi7777/AmiSubsonic), with a
look inspired by [Feishin](https://github.com/jeffvli/feishin).

| | |
|---|---|
| ![Albums](docs/shot-albums.png) | ![Visualizer](docs/shot-visualizer.png) |
| ![Search](docs/shot-search.png) | ![Podcast](docs/shot-podcast.png) |

![Settings](docs/shot-settings.png)

The cover art in these shots is pixelated on purpose.

[English](#english) · [Deutsch](#deutsch)

## English

### Features
- Streams from Navidrome or Subsonic servers over http or https; seeking, gapless change of track
- Home, albums, tracks, favorites, and a search over artist, album and title
- Albums on the memory card for playing offline, as the original or as MP3 (256/192/128 kbit/s)
- Own files: MP3, FLAC and M4A (AAC), with covers and tags
- Internet radio: stations of your server, plus a station search; MP3, AAC, AAC+
- Podcasts: search, subscribe, episodes remember your position and can be saved offline
- Lyrics from the server or lrclib.net, visualizer, colours that follow the cover
- Keeps playing behind the PS button and with the screen off
- Type your login data on the phone instead of the Vita keyboard

### Installation
Needs a Vita that runs homebrew. Copy `VitaSubsonic.vpk` to the Vita and install it
in VitaShell. The package needs the extended permissions VitaShell asks for.
Then open **Settings** and enter server, user and password.

### Controls
Touch, or D-pad and X. L/R = previous/next track, Start = screen off while the music
plays, Select = save offline or remember a station.

### Good to know
- Not supported: Apple Lossless, DRM files, MOD, Ogg and HLS radio, video podcasts.
- Other homebrew or games end the playback.
- The login data is stored unencrypted on the memory card. The phone page is plain http
  with a code from the screen and only runs while that view is open; use it at home only.
- Searches go to third parties: podcasts to Apple's directory, stations to
  radio-browser.info, missing lyrics to lrclib.net.

### Building
```
export VITASDK=$HOME/vitasdk PATH=$HOME/vitasdk/bin:$PATH
cmake -S . -B build && cmake --build build
```
Tests on a Mac: `sh host/run.sh` (made-up data), `sh host/live.sh` (against demo.navidrome.org).

### Licence
MIT, see [LICENSE](LICENSE), which also lists the bundled parts. The AAC decoder is Helix (RPSL).
Background playback follows the way of [Mixtape](https://github.com/dadcapgamer/Mixtape) (MIT).

## Deutsch

Musik-Player für die PS Vita: Navidrome/Subsonic, eigene Dateien (MP3, FLAC, M4A),
Internetradio und Podcasts. Alben und Folgen lassen sich für unterwegs speichern. Musik
läuft hinter der PS-Taste und bei dunklem Bildschirm weiter. Die App selbst ist englisch.

**Installieren:** `VitaSubsonic.vpk` auf die Vita kopieren, in VitaShell installieren, dann unter
**Settings** Server, Benutzer und Passwort eintragen, auf Wunsch am Handy ("Type on your phone").

**Bedienung:** Touch oder Steuerkreuz und X. L/R = Titel wechseln, Start = Bildschirm aus,
Select = offline speichern oder Sender merken.
