# Diablo for Tanmatsu

Diablo (1996) and Hellfire on [DevilutionX](https://github.com/diasurgical/devilutionx),
for the [Tanmatsu](https://tanmatsu.cloud) and Konsool badges (ESP32-P4).
With music and sound, on the whole 800x480 panel at about 30 frames a
second in town. 640x480 (about 40 frames a second, with black bars at the
sides) is in Settings > Graphics > Resolution.

Status, version 0.1.0, played on a Tanmatsu:

- Diablo and Hellfire start, with music, sound and the intro films. A new
  hero is saved and played in town and in the dungeon. A USB mouse works.
- About 30 frames a second in town at 800x480, high 20s in a fight in the
  dungeon, 36 in the menu, about 40 at 640x480. The films play at their own 15 frames a second.
- Not tested yet: long play, and the Konsool (CI builds the Konsool
  binary, but nobody has run it).
- In the app repository: [pull request 259](https://github.com/Nicolai-Electronics/app-repository/pull/259).

This is a port, not a copy of the game: bring your own game data.

## Game data

This repository and the app do not include game data. The GOG release of
Diablo + Hellfire is the tested edition. Copy these files to `/diablo` on the badge's SD card:

- `DIABDAT.MPQ` from your Diablo CD or from the GOG release.
- For Hellfire, also `hellfire.mpq`, `hfmonk.mpq`, `hfmusic.mpq` and
  `hfvoice.mpq`.
- DevilutionX's own assets (fonts and menu art): the folder
  `Packaging/resources/assets` of DevilutionX 1.5.5, as `/diablo/assets`.
  `make install-assets` uploads it over badgelink.

The GOG installer is an Inno Setup file. `innoextract` gets the files out:

```
innoextract -I DIABDAT.MPQ -I hellfire setup_diablo_*.exe
```

`DIABDAT.MPQ` is 517 MB. Use a card reader, or the "USB disk drive" app
from the app repository: over badgelink it takes hours.

Settings (`diablo.ini`) and saved games go to `/diablo` as well. The saved
games have the PC's format.

## Controls

The badge keys work as a gamepad, as in DevilutionX's handheld builds.

| Key | Action |
|---|---|
| Arrows | Walk; move in menus |
| Left space | Attack, talk, OK |
| Middle space | Pick up, open |
| Right space | Cast the spell |
| Backspace | Choose a spell; back in menus |
| `[` and `]` | Health and mana potion from the belt |
| Enter | Start (game menu) |
| `` ` `` | Select |
| Fn + F1 to F6 | F7 to F12 |
| Fn + F | Frame rate on screen |
| Volume keys | Speaker volume |
| Power button | Leave the game (a second press leaves at once) |

The game's own keyboard keys work too: I inventory, C character, B spell
book, Q quests, Tab map, 1 to 8 the belt. A USB mouse moves the cursor and
clicks, as on a PC.

## Building

The ESP-IDF version is in the `Makefile`. Then:

```
git submodule update --init
make build DEVICE=tanmatsu
make install DEVICE=tanmatsu    # badgelink appfs upload
make run DEVICE=tanmatsu
```

Never flash a badge with `esptool` or `idf.py flash`: apps go on over
badgelink. `make badgelink` gets it.

`make build RELEASE=1` leaves out the log on the SD card and the crash
report.

## How it works

- DevilutionX 1.5.5 is a submodule and is not changed. Its libraries
  (libmpq, SDL_audiolib, libsmackerdec, simpleini, fmt, zlib, bzip2) are
  submodules at the commits upstream builds.
- The game is built for SDL 1.2 with the options of upstream's RG99 build,
  a handheld with 32 MiB of RAM. `components/devilutionx/port` implements
  the part of SDL 1.2 that the game uses, on the badge: 8-bit video drawn
  straight into the screen, the PPA to turn it into RGB565 through the
  palette and to put it on the panel, a flip on the panel's refresh signal,
  I2S sound, and the keyboard and a USB mouse.
- The game's state (about 600 KB) is in PSRAM. The release build is about
  2.1 MB.
- The films play full screen at their own 15 frames a second, scaled by the
  PPA.
- The debug build writes `log.txt` and `stdout.txt` to `/diablo`.

`NOTES.md` has the decisions and the list of builds.

## Licence

| Part | Licence |
|---|---|
| DevilutionX (`components/devilutionx/devilutionx`) | Sustainable Use License 1.0: non-commercial use, distribution free of charge only |
| The port (`main`, `components/devilutionx/port`, build files, tools) | MIT; `audio_out.c` and `sdlog.c` BSD-2-Clause |
| SDL 1.2 headers (`components/devilutionx/shim`, from sdl12-compat) | Zlib |
| PPA driver (`components/esp_driver_ppa`, ESP-IDF's with an addition) | Apache-2.0 |
| badge_hid | MIT and Unlicense |
| libmpq | GPL-2.0-or-later |
| SDL_audiolib | LGPL-3.0-or-later; its resampler BSD-3-Clause, dr_wav and dr_mp3 Unlicense |
| libsmackerdec | LGPL-2.1-or-later |
| fmt, simpleini | MIT |
| zlib | Zlib |
| bzip2 | bzip2-1.0.6 |

`LICENSE` has the details and `LICENSES/` the texts. The repository
follows [REUSE](https://reuse.software): `reuse --include-submodules lint`.

Diablo and Hellfire are trademarks of Blizzard Entertainment, which has
nothing to do with this port.
