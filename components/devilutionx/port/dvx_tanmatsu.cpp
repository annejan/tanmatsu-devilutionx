// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Starts DevilutionX on its own task and gives it a way out, and tells it
// where its files are. After tanmatsu-supaplex's port/sp_tanmatsu.c
// (relicensed from GPL-3.0-or-later to MIT by its author for this port).

#include "dvx_tanmatsu.h"

#include <SDL.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

#include "audio_out.h"
#include "bsp/device.h"
#include "crashlog.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sdl12_tanmatsu.h"
#include "sdlog.h"
#include "usb_mouse.h"

static const char TAG[] = "devilutionx";

// Upstream's main(), renamed by the build (-Dmain=devilutionx_main).
extern "C" int devilutionx_main(int argc, char** argv);

// The game's stack lives in PSRAM. Upstream runs on desktop stacks of
// megabytes; the heartbeat logs what is left.
#define GAME_STACK_SIZE (256 * 1024)

// How long the game gets to stop after the power button.
#define LEAVE_TIMEOUT_MS 5000

static TaskHandle_t game_handle = nullptr;

static void (*show_error)(const char* message);

// True from the moment the game is on its way out: it called exit(), or its
// main function returned.
static std::atomic<bool> exiting;

extern "C" __attribute__((noreturn)) void __wrap_exit(int status);

static void game_task(void* arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Starting DevilutionX, data in %s", DVX_DATA_DIR);
    sdlog_flush();
    static char arg0[]  = "devilutionx";
    static char arg1[]  = "--data-dir";
    static char arg3[]  = "--save-dir";
    static char arg5[]  = "--config-dir";
    static char dir[]   = DVX_DATA_DIR;
#ifndef DVX_RELEASE
    static char verbose[] = "--verbose";
    char*       argv[]    = {arg0, arg1, dir, arg3, dir, arg5, dir, verbose, nullptr};
#else
    char* argv[] = {arg0, arg1, dir, arg3, dir, arg5, dir, nullptr};
#endif
    const int argc   = sizeof(argv) / sizeof(argv[0]) - 1;
    const int result = devilutionx_main(argc, argv);
    ESP_LOGI(TAG, "The game returned %d", result);
    __wrap_exit(result);
}

// A failed allocation is logged at once: what was asked for, and what was
// left. At most five lines a second (tanmatsu-shockolate).
static void alloc_failed(size_t size, uint32_t caps, const char* function)
{
    static int64_t window;
    static int     count;
    const int64_t  now = esp_timer_get_time();
    if (now - window > 1000000) {
        window = now;
        count  = 0;
    }
    if (++count > 5) {
        return;
    }
    ESP_LOGW(TAG, "Allocation of %u bytes (caps 0x%x) failed in %s; internal %u free (largest %u), PSRAM %u free (largest %u)",
             (unsigned)size, (unsigned)caps, function ? function : "?",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

#ifndef DVX_RELEASE
// The game's messages go to a file on the card in the debug build
// (main/main.c). FAT only records the size of a file when it is closed or
// synced: without this the file is empty after a crash.
static void game_messages_sync()
{
    fflush(stdout);
    fsync(fileno(stdout));
}

// Every two seconds: is the game task alive, and how much memory is left.
static void heartbeat_task(void* arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        // Free sizes only. heap_caps_get_largest_free_block() walks every
        // block of the heap under its spinlock, with interrupts off. In
        // tanmatsu-fallout, with many small blocks, that took 15 to 27 ms:
        // the panel's refresh interrupt came late and the panel blinked
        // light blue.
        ESP_LOGI(TAG, "alive: internal %u free, PSRAM %u free, game stack %u bytes left, frame %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 game_handle ? (unsigned)uxTaskGetStackHighWaterMark(game_handle) : 0u,
                 sdl12_video_frame_number());
        sdlog_sync();
        game_messages_sync();
    }
}
#endif

void dvx_tanmatsu_start(void (*show_error_function)(const char* message))
{
    show_error = show_error_function;
#if CONFIG_PM_ENABLE
    // The sdkconfig turns on dynamic frequency scaling. A game wants the CPU
    // at full speed all the time, not scaled down whenever a core idles.
    static esp_pm_lock_handle_t pm_lock;
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "devilutionx", &pm_lock) == ESP_OK) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    heap_caps_register_failed_alloc_callback(alloc_failed);

    // The build stamp: ties a log to a binary.
    char sha[17] = {0};
    esp_app_get_elf_sha256(sha, sizeof(sha));
    ESP_LOGI(TAG, "Build %s, ELF %s", esp_app_get_description()->version, sha);

    BaseType_t res = xTaskCreatePinnedToCoreWithCaps(game_task, "dvx-game", GAME_STACK_SIZE, nullptr, 5, &game_handle,
                                                     0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (res != pdPASS) {
        ESP_LOGE(TAG, "Could not start the game task");
        if (show_error != nullptr) {
            show_error("Not enough memory to start the game.");
        }
        dvx_tanmatsu_quit();
    }
    usb_mouse_start();
#ifndef DVX_RELEASE
    xTaskCreatePinnedToCore(heartbeat_task, "dvx-heartbeat", 3072, nullptr, 2, nullptr, 1);
    crashlog_watch();
#endif
}

void dvx_tanmatsu_quit(void)
{
    // Two tasks can get here at the same moment: the game that stops, and
    // the power button's timer. Only the first one does the work.
    static std::atomic_flag quitting = ATOMIC_FLAG_INIT;
    if (quitting.test_and_set()) {
        for (;;) {
            vTaskDelay(portMAX_DELAY);
        }
    }
    ESP_LOGI(TAG, "Quitting to the launcher");
    // A restart while the PPA writes a picture or I2S plays a block can
    // leave the badge on a light-blue screen instead of the launcher
    // (tanmatsu-scummvm). Stop the sound and let the last picture finish
    // first, but do not wait for ever: a game that hangs must still go.
    audio_out_stop();
    if (!display_present_wait_ms(500)) {
        ESP_LOGW(TAG, "The last picture did not finish in 500 ms");
    }
    fflush(stdout);
    fflush(stderr);
    fsync(fileno(stdout));
    sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// The power button

// The game takes SDL_QUIT in its menus and in play, and leaves as it does
// when its window is closed. This task waits for that, and then stops
// waiting.
static void leave_task(void* arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(LEAVE_TIMEOUT_MS));
    if (!exiting.load()) {
        ESP_LOGW(TAG, "The game did not stop in %d ms", LEAVE_TIMEOUT_MS);
        dvx_tanmatsu_quit();
    }
    vTaskDelete(nullptr);
}

void dvx_tanmatsu_leave(void)
{
    static std::atomic_flag asked = ATOMIC_FLAG_INIT;
    if (asked.test_and_set()) {
        dvx_tanmatsu_quit();
    }
    ESP_LOGI(TAG, "Power button: asking the game to stop");
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_QUIT;
    SDL_PushEvent(&ev);
    // Without the task a second press still works.
    xTaskCreatePinnedToCore(leave_task, "dvx-leave", 4096, nullptr, 7, nullptr, 1);
}

// On the badge exit() means going back to the launcher (linked with
// -Wl,--wrap=exit). The game shows its own error dialog before it calls
// exit() with an error, when it can.
extern "C" __attribute__((noreturn)) void __wrap_exit(int status)
{
    static TaskHandle_t exit_task;

    ESP_LOGI(TAG, "exit(%d)", status);
    if (exiting.exchange(true)) {
        // A second exit(). From the task that shows the message: enough,
        // go. From another task: the first one finishes the work.
        if (xTaskGetCurrentTaskHandle() == exit_task) {
            dvx_tanmatsu_quit();
        }
        for (;;) {
            vTaskDelay(portMAX_DELAY);
        }
    }
    exit_task = xTaskGetCurrentTaskHandle();

    if (status != 0 && show_error != nullptr) {
        // No sound under the message.
        audio_out_stop();
        fflush(stdout);
        fflush(stderr);
        sdlog_flush();
        // Let the picture that is on its way to the panel get there first.
        display_present_wait_ms(500);
        // show_error waits for a key itself.
        sdl12_events_stop();
        show_error("The game stopped with an error.\n\nThe debug build keeps stdout.txt and\nlog.txt in /diablo on the SD card.");
    }
    dvx_tanmatsu_quit();
    for (;;) {
    }
}

// The game's own folder: DevilutionX looks for its assets (fonts, menus,
// translations) in assets/ there, next to devilutionx.mpq. Upstream's SDL
// 1.2 version (utils/sdl2_to_1_2_backports.cpp) asks /proc for the folder
// of the program, which ESP-IDF does not have.
extern "C" char* __wrap_SDL_GetBasePath(void)
{
    return strdup(DVX_DATA_DIR "/");
}

bool dvx_tanmatsu_have(const char* name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", DVX_DATA_DIR, name);
    struct stat st;
    return stat(path, &st) == 0;
}
