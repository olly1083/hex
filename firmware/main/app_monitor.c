// PC monitor: tools/pc_monitor.py sends "mon <cpu> <ram> <disk> <gpu>" over USB once a second
// (percentages, -1 for one it can't read).
#include "monitor.h"

#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define STALE_US 4000000

typedef struct {
    bool live;
    int v[4];
} view_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static view_t s_now, s_shown;
static int64_t s_at;

bool monitor_line(const char* line) {
    if (strncmp(line, "mon ", 4)) return false;
    int v[4];
    if (sscanf(line + 4, "%d %d %d %d", &v[0], &v[1], &v[2], &v[3]) != 4) return true;
    const int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&s_mux);
    s_at = now;
    s_now.live = true;
    memcpy(s_now.v, v, sizeof v);
    taskEXIT_CRITICAL(&s_mux);
    if (apps_showing(&app_monitor)) apps_redraw();
    return true;
}

bool monitor_values(int out[4]) {
    bool live;
    taskENTER_CRITICAL(&s_mux);
    live = s_now.live;
    if (live) memcpy(out, s_now.v, sizeof s_now.v);
    taskEXIT_CRITICAL(&s_mux);
    return live;
}

static void tick(void) {
    const int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&s_mux);
    const bool lost = s_now.live && now - s_at > STALE_US;
    if (lost) s_now.live = false;
    taskEXIT_CRITICAL(&s_mux);
    if (lost) apps_redraw();
}

static void snapshot(void) {
    taskENTER_CRITICAL(&s_mux);
    s_shown = s_now;
    taskEXIT_CRITICAL(&s_mux);
}

// a screen with a graph line on it
static void icon(const gfx_t* g, int cx, int cy) {
    static const int kLine[10] = {6, 4, -2, 8, -14, -4, 10, 0, -8, -6};
    gfx_circle(g, cx, cy, 50, BLUE);
    gfx_rect(g, cx - 32, cy - 26, 64, 44, BLACK);
    for (int i = 0; i < 10; i++) gfx_rect(g, cx - 28 + i * 6, cy - 4 + kLine[i], 5, 5, GREEN);
    gfx_rect(g, cx - 5, cy + 18, 10, 9, BLACK);
    gfx_rect(g, cx - 18, cy + 27, 36, 6, BLACK);
}

static void draw(const gfx_t* g) {
    static const char* kName[4] = {"CPU", "RAM", "DISK", "GPU"};
    gfx_text(g, 233, 55, "PC MONITOR", 4, 10, BLUE);
    if (!s_shown.live) {
        gfx_text(g, 233, 200, "NO PC DATA", 4, 10, WHITE);
        gfx_text(g, 233, 260, "RUN THE PC SCRIPT", 3, 17, GREY);
    } else {
        const bool cpu_hot = s_shown.v[0] >= 90;
        const bool gpu_hot = s_shown.v[3] >= 90;
        for (int i = 0; i < 4; i++) {
            const int y = 115 + i * 70, p = s_shown.v[i] > 100 ? 100 : s_shown.v[i];
            char num[16] = "--";
            if (p >= 0) snprintf(num, sizeof num, "%d%%", p);
            gfx_text(g, 110, y, kName[i], 3, 4, WHITE);
            gfx_text(g, 350, y, num, 3, 4, WHITE);
            gfx_rect(g, 73, y + 30, 320, 16, DARK);
            if (p > 0) gfx_rect(g, 73, y + 30, p * 320 / 100, 16, p >= 85 ? RGB(240, 80, 60) : GREEN);
        }
        if (cpu_hot || gpu_hot) {
            const char* warn = (cpu_hot && gpu_hot) ? "SYSTEM OVERLOAD!!"
                               : cpu_hot            ? "CPU OVERLOAD!"
                                                    : "GPU OVERLOAD!";
            gfx_text(g, 233, 408, warn, 3, 10, RGB(255, 60, 60));
        }
    }
    gfx_text(g, 233, 445, "BACK", 3, 4, GREY);
}

const app_t app_monitor = {.name = "PC MONITOR", .icon = icon, .draw = draw, .snapshot = snapshot, .tick = tick, .stays = true};
