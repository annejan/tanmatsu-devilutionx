// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// SDL 1.2 threads on FreeRTOS tasks, and the few SDL 1.2 functions the
// other shim files do not have. DevilutionX starts a thread only for
// multiplayer (nthread.cpp), which this build leaves out, so this is a
// small and plain version.

#include <SDL.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static char const TAG[] = "sdl-thread";

// The stack lives in PSRAM.
#define THREAD_STACK_SIZE (32 * 1024)

struct SDL_Thread {
    int (*fn)(void*);
    void*             data;
    int               status;
    TaskHandle_t      task;
    SemaphoreHandle_t done;
};

static void thread_entry(void* arg)
{
    SDL_Thread* t = (SDL_Thread*)arg;
    t->status     = t->fn(t->data);
    xSemaphoreGive(t->done);
    vTaskDeleteWithCaps(NULL);
}

SDL_Thread* SDL_CreateThread(int(SDLCALL* fn)(void*), void* data)
{
    SDL_Thread* t = (SDL_Thread*)calloc(1, sizeof(SDL_Thread));
    if (t == NULL) {
        SDL_SetError("Out of memory");
        return NULL;
    }
    t->fn   = fn;
    t->data = data;
    t->done = xSemaphoreCreateBinary();
    if (t->done == NULL ||
        xTaskCreatePinnedToCoreWithCaps(thread_entry, "sdl-thread", THREAD_STACK_SIZE, t, 5, &t->task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        if (t->done != NULL) {
            vSemaphoreDelete(t->done);
        }
        free(t);
        SDL_SetError("Could not start a thread");
        return NULL;
    }
    ESP_LOGI(TAG, "Thread started");
    return t;
}

// The same numbers as SDL_ThreadID(): the task handle. NULL is the thread
// that asks, as in SDL 1.2.
Uint32 SDL_GetThreadID(SDL_Thread* thread)
{
    return thread ? (Uint32)(uintptr_t)thread->task : SDL_ThreadID();
}

Uint32 SDL_ThreadID(void)
{
    return (Uint32)(uintptr_t)xTaskGetCurrentTaskHandle();
}

void SDL_WaitThread(SDL_Thread* thread, int* status)
{
    if (thread == NULL) {
        return;
    }
    xSemaphoreTake(thread->done, portMAX_DELAY);
    if (status != NULL) {
        *status = thread->status;
    }
    vSemaphoreDelete(thread->done);
    free(thread);
}

void SDL_Error(SDL_errorcode code)
{
    switch (code) {
        case SDL_ENOMEM:
            SDL_SetError("Out of memory");
            break;
        case SDL_EFREAD:
            SDL_SetError("Error reading from datastream");
            break;
        case SDL_EFWRITE:
            SDL_SetError("Error writing to datastream");
            break;
        case SDL_EFSEEK:
            SDL_SetError("Error seeking in datastream");
            break;
        default:
            SDL_SetError("Unknown SDL error");
            break;
    }
}

#ifndef SDL_snprintf
int SDL_snprintf(char* text, size_t maxlen, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(text, maxlen, fmt, ap);
    va_end(ap);
    return n;
}
#endif
