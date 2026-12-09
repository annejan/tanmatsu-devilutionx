# Diablo (DevilutionX) for Tanmatsu: working notes

## The human's answers (2026-12-08)

- Engine: DevilutionX 1.5.5, a pinned submodule, unchanged. SDL 1.2 on a
  shim, with upstream's RG99 options (32 MiB of RAM).
- The SDL 1.2 shim and port glue come from tanmatsu-duke3d and
  tanmatsu-supaplex, relicensed from GPL-3.0-or-later to MIT by their author
  for this port.
- Licences documented with REUSE. libmpq (GPL-2.0-or-later) next to the
  Sustainable Use License of DevilutionX: the human said it is fine.
- Public repository once it plays; push only on the human's word.
- App on the SD card; game data copied with a card reader.
- Game data: the GOG "Diablo + Hellfire" release, extracted with
  innoextract to a folder outside the repository (DIABDAT.MPQ,
  hellfire.mpq, hfmonk.mpq, hfmusic.mpq, hfvoice.mpq) with DevilutionX's
  `assets/`. That folder is what goes to `/diablo` on the card. Copied
  with the "USB disk drive" app (USB 1.1, about 0.7 MB/s), checked by
  reading it back.

## Decisions

- Data folder: `/sd/diablo` for data, assets, `diablo.ini` and saves
  (`--data-dir`, `--save-dir`, `--config-dir`). `SDL_GetBasePath()` is
  wrapped to give it, so `assets/` is found there.
- Video: 640x480, 8-bit, the game draws straight into the screen surface
  (`SDL1_FORCE_DIRECT_RENDER`). SDL_Flip converts to RGB565 on the CPU and
  display.c (PPA) centres it on the 800x480 panel. 800x480 native is the
  next thing to try.
- Audio: the game opens 22050 Hz S16 stereo; sdl12_audio.c interpolates to
  the codec's 44100 Hz.
- Input: `HAS_KBCTRL`, badge keys as a gamepad. Left space A, middle space
  X, right space Y, Backspace B, `[` `]` shoulders, Enter Start, backquote
  Select, arrows the d-pad. Fn + F1..F6 is F7..F12. USB mouse moves the
  cursor.
- Tasks: game on core 0, priority 5, 256 KB stack in PSRAM. Input drain
  task and display/audio tasks on core 1.
- Intro films off (`-n`) for the first builds.
- Size: 2,332,496 bytes, 37 of the 50 AppFS pages the launcher maps.

## Badge protocol

Shared with session konsoolnes-c2 (Nofrendo, team.badge.nofrendo); it asks
before it uses the badge. 2026-12-08 ~17:00: I hold it (USB disk copy,
then Diablo install); promised to message it when free. The human: any
installed app is safe to remove for AppFS room. Ask before every
badgelink command. `lsusb | grep 16d0:0f9a` shows the launcher in USB mode.

## Builds

| Build | What changed |
|---|---|
| 1 | First build. Played to the menu (28 fps at 640x480: 22 ms game, 13 ms colour conversion). Stopped by the stall watchdog after 30 s (nothing fed it); a new hero could not be saved (UNPACKED_SAVES makes no folder in 1.5.5). Review: 5 fixes (0x0 video mode keeps the mode, PC diablo.ini size falls back to 640x480, space keys not held as Ctrl/Alt, audio reopen under the lock and 48 kHz allowed, thread IDs). Built, not played. |
| 2 | Watchdog fed in SDL_PumpEvents and SDL_Flip; MPQ saves instead of UNPACKED_SAVES. Played: in town, sound and music, 30-31 fps at 640x480. |
| 3 | Colour conversion by the PPA blend engine (L8 through a palette; components/esp_driver_ppa from tanmatsu-descent), CPU as fallback; debug build counts PPA-against-CPU pixel differences once. |
| 4 | Flip waits for the panel refresh signal (on_refresh_done, via --wrap of esp_lcd_dpi_panel_register_event_callbacks, panel_refresh.c) instead of a fixed 16.8 ms. Played: 40-41 fps, no tearing; flip wait 6.8-10.3 ms a frame (was 16.8 fixed), 0 of 300 flips without a signal; game waits 4-7 ms for the panel (was 11). Build 3 played: 33-34 fps, PPA conversion 6.4 ms (CPU 16), 0 of 307200 pixels differ; panel path the limit (11 ms waiting). |
| 5 | 800x480 the default (DEFAULT_WIDTH, and the fallback mode). Build 4 at 800x480 (set in Settings): menu 36 fps; town 30 fps, game 25-28 ms a frame (12.5 at 640x480), conversion 8 ms, no wait for the panel: game-bound. |

Playtested: USB mouse works (2026-12-09).
Playtested: Hellfire starts and looks good, brief test only (2026-12-09). Not yet tested thoroughly: dungeon levels, long play, intro film (-n), release build.
| 6 | Intro films on (no -n). |
| 7 | Video modes down to 64x64 accepted: Diablo films ask for 320x192 (Hellfire 400x240); the PPA scales them (2.5x). Build 6 played: both intros play with sound; the Diablo one was small because 320x192 was refused. Build 7 played: full screen, 15 fps (the films' own rate), sound good. |

Release 0.1.0: local release build (2,186,096 bytes) played on the badge, "played perfectly at almost 30 fps" (2026-12-09).
CI binary v0.1.0 played on the badge; fights in the dungeon in the high 20s fps. App repository pull request #259 (2026-12-09).
