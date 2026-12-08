// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Diablo for Tanmatsu: brings up the badge, finds the game data on the SD
// card, and hands over to DevilutionX (components/devilutionx). After
// tanmatsu-supaplex's main/main.c (relicensed from GPL-3.0-or-later to MIT
// by its author for this port).

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "crashlog.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "sdlog.h"
#include "dvx_tanmatsu.h"

static char const TAG[] = "main";

// Makes a picture as large as the panel, turned the way the panel is, with
// the title on it. Only used before the game owns the display.
static bool screen_begin(pax_buf_t* fb, size_t* h_res, size_t* v_res) {
    bsp_display_color_format_t format = 0;
    bsp_display_endianness_t   endian = 0;
    if (bsp_display_get_parameters(h_res, v_res, &format, &endian) != ESP_OK) {
        return false;
    }
    pax_buf_init(fb, NULL, *h_res, *v_res, PAX_BUF_16_565RGB);
    pax_buf_reversed(fb, endian == BSP_DISPLAY_ENDIAN_BIG);
    switch (bsp_display_get_default_rotation()) {
        case BSP_DISPLAY_ROTATION_90:
            pax_buf_set_orientation(fb, PAX_O_ROT_CCW);
            break;
        case BSP_DISPLAY_ROTATION_180:
            pax_buf_set_orientation(fb, PAX_O_ROT_HALF);
            break;
        case BSP_DISPLAY_ROTATION_270:
            pax_buf_set_orientation(fb, PAX_O_ROT_CW);
            break;
        default:
            break;
    }
    pax_background(fb, 0xFF000000);
    pax_draw_text(fb, 0xFFFF4040, pax_font_sky_mono, 24, 48, 40, "Diablo");
    return true;
}

// Puts the picture on the panel. It stays up until the game draws its
// first picture.
static void screen_end(pax_buf_t* fb, size_t h_res, size_t v_res, const char* footer) {
    pax_draw_text(fb, 0xFFA0A0A0, pax_font_sky_mono, 16, 48, pax_buf_get_height(fb) - 56, footer);
    bsp_display_blit(0, 0, h_res, v_res, pax_buf_get_pixels(fb));
    // The panel driver copies the picture after the call: wait for that
    // before the picture goes away.
    bsp_display_wait(UINT32_MAX);
    pax_buf_destroy(fb);
}

// Draws a screen with the title, a message and a footer.
static void show_screen(const char* message, const char* footer) {
    pax_buf_t fb    = {0};
    size_t    h_res = 0, v_res = 0;
    if (screen_begin(&fb, &h_res, &v_res)) {
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, message);
        screen_end(&fb, h_res, v_res, footer);
    }
}

// Shows a message on the panel until a key is pressed, then returns to the
// launcher.
static void fatal_message(const char* message) {
    ESP_LOGE(TAG, "%s", message);
    show_screen(message, "Press any key to return to the launcher");

    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event;
        // A key that was down when the game stopped is released about now:
        // that is not an answer. Nor is a USB mouse. Every key of the badge
        // and of a USB keyboard sends a scancode when it goes down, and a
        // mouse sends none.
        vTaskDelay(pdMS_TO_TICKS(500));
        xQueueReset(queue);
        while (xQueueReceive(queue, &event, portMAX_DELAY) == pdTRUE) {
            if (event.type == INPUT_EVENT_TYPE_KEYBOARD) {
                break;
            }
            if (event.type == INPUT_EVENT_TYPE_SCANCODE &&
                (event.args_scancode.scancode & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) == 0) {
                break;
            }
        }
    }
#ifndef DVX_RELEASE
    sdlog_stop();
#endif
    bsp_device_restart_to_launcher();
}

// The BSP owns the SD card. A card that was busy in the launcher a moment ago
// can need a second try.
static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount(BSP_STORAGE_TYPE_SDCARD, DVX_SD_MOUNT);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}


void app_main(void) {
    // A run after a crash. In the debug build it reports the crash and goes
    // to the launcher (crashlog.c). The release build keeps no report, but
    // must not start the game into the same crash again and again: a badge
    // that loops cannot be reached over badgelink.
    const bool               crashed = crashlog_pending();
    const esp_reset_reason_t reason  = esp_reset_reason();
#ifdef DVX_RELEASE
    if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT) {
        bsp_device_restart_to_launcher();
        return;
    }
#endif

    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,  // the PPA draws into one while the other is on screen
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BSP: %s", esp_err_to_name(res));
        return;
    }

    if (mount_sd_card() != ESP_OK) {
        fatal_message("No SD card found.\n\nDiablo keeps its game data, settings\nand saved games on the SD card.");
        return;
    }

    mkdir(DVX_DATA_DIR, 0777);
#ifndef DVX_RELEASE
    // The P4 has no serial console on the Tanmatsu: keep the log on the card.
    sdlog_start(DVX_DATA_DIR "/log.txt", DVX_DATA_DIR "/log.old.txt");
    // The game's own messages, on stdout and stderr. With picolibc, stderr
    // is a plain global pointer that shares one static stream with stdout,
    // and freopen() on that does not take: point them at a new stream
    // instead. sdlog keeps the console it saw at the start. A run that only
    // reports a crash keeps the crashed run's stdout.txt.
    FILE* game_log = crashed ? NULL : fopen(DVX_DATA_DIR "/stdout.txt", "w");
    if (game_log != NULL) {
        setvbuf(game_log, NULL, _IOLBF, 512);
        stderr = game_log;
        stdout = game_log;
    }
    ESP_LOGI(TAG, "Diablo for Tanmatsu starting (reset reason %d)", (int)reason);
    // A crash early in start-up must not take its own report with it: write
    // the previous one now, and get it onto the card.
    crashlog_report();
    crashlog_report_stall();
    sdlog_flush();
#else
    (void)reason;
#endif
    if (crashed) {
        // This run only reports the crash of the previous one (crashlog.c).
#ifndef DVX_RELEASE
        sdlog_stop();
#endif
        bsp_device_restart_to_launcher();
        return;
    }

    // The game data: Diablo's own (the CD or GOG release), or the shareware
    // version. And DevilutionX's assets: fonts, menu art, translations.
    if (!dvx_tanmatsu_have("DIABDAT.MPQ") && !dvx_tanmatsu_have("spawn.mpq")) {
        ESP_LOGE(TAG, "No DIABDAT.MPQ or spawn.mpq in %s", DVX_DATA_DIR);
        fatal_message("Game data not found.\n\n"
                      "Copy DIABDAT.MPQ from your Diablo CD or\n"
                      "GOG copy to " DVX_FOLDER " on the SD card.\n"
                      "For Hellfire, also copy hellfire.mpq,\n"
                      "hfmonk.mpq, hfmusic.mpq and hfvoice.mpq.");
        return;
    }
    if (!dvx_tanmatsu_have("devilutionx.mpq") && !dvx_tanmatsu_have("assets/fonts")) {
        ESP_LOGE(TAG, "No devilutionx.mpq or assets/ in %s", DVX_DATA_DIR);
        fatal_message("DevilutionX's assets not found.\n\n"
                      "Copy devilutionx.mpq, or the assets\n"
                      "folder of a DevilutionX release, to\n" DVX_FOLDER " on the SD card.");
        return;
    }

    show_screen("Loading...", "Leave the game with the power button");
#ifndef DVX_RELEASE
    sdlog_flush();
#endif
    dvx_tanmatsu_start(fatal_message);
}
