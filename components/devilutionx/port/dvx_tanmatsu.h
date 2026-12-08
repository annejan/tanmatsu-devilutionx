// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// DevilutionX on the Tanmatsu: how the application starts the game and how
// the game gets back to the launcher. After tanmatsu-supaplex's
// port/sp_tanmatsu.h (relicensed from GPL-3.0-or-later to MIT by its author
// for this port).

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where the SD card is mounted, and the game's folder on it. It holds the
// game data (DIABDAT.MPQ, and the Hellfire files), DevilutionX's own assets
// (devilutionx.mpq or the assets/ folder), the settings (diablo.ini) and
// the saved games. The player sees the folder as /diablo on the card.
#define DVX_SD_MOUNT "/sd"
#define DVX_FOLDER   "/diablo"
#define DVX_DATA_DIR DVX_SD_MOUNT DVX_FOLDER

// Is `name` (a path in the game's folder) in DVX_DATA_DIR? A folder counts.
bool dvx_tanmatsu_have(const char* name);

// Starts the game on a task of its own and returns at once. The display, the
// audio codec and the SD card must be up, and the card mounted at
// DVX_SD_MOUNT. `show_error` shows a text on the panel and waits until the
// player has read it. The game calls it when it has to stop.
void dvx_tanmatsu_start(void (*show_error)(const char* message));

// Goes back to the launcher at once. Does not return.
void dvx_tanmatsu_quit(void);

// The power button, from the game's task (port/sdl12_events.c). The first
// call asks the game to stop, as closing its window does on a desktop, so
// that it saves. A second call goes back to the launcher at once, and so
// does a game that has not stopped after five seconds.
void dvx_tanmatsu_leave(void);

#ifdef __cplusplus
}
#endif
