#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>

typedef int lv_coord_t;
typedef uint32_t lv_color_t;
typedef struct { int x1, y1, x2, y2; } lv_area_t;
typedef struct driver lv_disp_drv_t;
struct driver {
    int hor_res, ver_res;
    void (*flush_cb)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
};
typedef struct { int identity; } drmModeModeInfo;
typedef struct { int unused; } drmModeCrtc;
enum { DRM_ORIENTATION_NORMAL, DRM_ORIENTATION_UPSIDE_DOWN,
       DRM_ORIENTATION_CLOCKWISE, DRM_ORIENTATION_COUNTER_CLOCKWISE };
static int drm_display_orientation = DRM_ORIENTATION_NORMAL;
static lv_disp_drv_t disp_drv;
#define LV_COLOR_SIZE 32
#define dbg(...) ((void)0)
#define err(...) ((void)0)
static uint32_t lv_color_to32(lv_color_t color) { return color; }
static int completed, requests, failure;
static uint32_t last_fb, last_connector;
static int last_connectors;
static drmModeModeInfo *last_mode;
static void lv_disp_flush_ready(lv_disp_drv_t *driver) {
    assert(driver == &disp_drv);
    completed++;
}
static int drmModeSetCrtc(int fd, uint32_t crtc, uint32_t fb, uint32_t x,
                          uint32_t y, uint32_t *connectors, int count,
                          drmModeModeInfo *mode) {
    assert(fd == 3 && crtc == 4 && x == 0 && y == 0);
    requests++;
    last_fb = fb;
    last_connectors = count;
    last_connector = count ? connectors[0] : 0;
    last_mode = mode;
    if (failure) { errno = EINTR; return -failure; }
    return 0;
}

/* ACTUAL BACKEND */

int main(void) {
    uint32_t pixels[4] = {0};
    lv_color_t colors[4] = {1, 2, 3, 4};
    lv_area_t area = {0, 0, 1, 1};
    struct modeset_dev device = {
        .width = 2, .height = 2, .stride = 8, .size = 16,
        .map = (uint8_t *)pixels, .mode = {99}, .fb = 7,
        .conn = 8, .crtc = 4, .fd = 3,
    };
    disp_drv = (lv_disp_drv_t){ .hor_res = 2, .ver_res = 2, .flush_cb = drm_flush };

    assert(drm_set_display_enabled(false) == -ENODEV);
    drm_flush(&disp_drv, &area, colors);
    assert(completed == 1 && requests == 0);
    modeset_list = &device;
    device.fd = -1;
    assert(drm_set_display_enabled(false) == -ENODEV);
    drm_flush(&disp_drv, &area, colors);
    assert(completed == 2 && requests == 0);
    device.fd = 3;

    drm_flush(&disp_drv, &area, colors);
    assert(requests == 1 && completed == 3 && pixels[3] == 4);
    failure = EIO;
    assert(drm_set_display_enabled(false) == -EIO);
    failure = 0;
    drm_flush(&disp_drv, &area, colors);
    assert(requests == 3); /* Failed blank did not claim ownership. */

    assert(drm_set_display_enabled(false) == 0);
    assert(requests == 4 && last_fb == 0 && last_connectors == 0 && last_mode == NULL);
    assert(drm_set_display_enabled(false) == 0 && requests == 4);
    for (int i = 0; i < 3; i++) {
        colors[3]++;
        drm_flush(&disp_drv, &area, colors);
    }
    assert(requests == 4 && completed == 7 && pixels[3] == 7);

    failure = EBUSY;
    assert(drm_set_display_enabled(true) == -EBUSY);
    drm_flush(&disp_drv, &area, colors);
    assert(requests == 5 && completed == 8); /* No implicit wake retry. */
    failure = 0;
    assert(drm_set_display_enabled(true) == 0);
    assert(requests == 6 && last_fb == 7 && last_connectors == 1);
    assert(last_connector == 8 && last_mode == &device.mode);
    assert(drm_set_display_enabled(true) == 0 && requests == 6);
    drm_flush(&disp_drv, &area, colors);
    assert(requests == 7 && completed == 9);

#if USE_DRM
    assert(hal_set_display_enabled(false) == 0);
    assert(hal_set_display_enabled(true) == 0);
#else
    assert(hal_set_display_enabled(false) == -ENOTSUP);
    assert(hal_set_display_enabled(true) == -ENOTSUP);
#endif
    disp_drv.flush_cb = NULL; /* Simulator or framebuffer fallback. */
    int before = requests;
    assert(hal_set_display_enabled(false) == -ENOTSUP && requests == before);
    puts("Display transitions, retained pixels, flush completion and backend errors passed");
    return 0;
}
