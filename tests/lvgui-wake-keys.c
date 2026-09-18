#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <linux/input.h>
#include <fcntl.h>
#include <poll.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#define LV_INDEV_STATE_REL 0
#define LV_INDEV_STATE_PR 1
#define LV_INDEV_TYPE_KEYBOARD 1
#define LV_INDEV_TYPE_POINTER 2
#define LIBINPUT_KEY_STATE_PRESSED 1
#define LIBINPUT_BUTTON_STATE_PRESSED 1
#define LV_HOR_RES 100
#define LV_VER_RES 100
#define LVGUI_LOG_INFO(...) ((void)0)
/* EVENT TYPES */
enum { DRM_ORIENTATION_NORMAL, DRM_ORIENTATION_UPSIDE_DOWN, DRM_ORIENTATION_CLOCKWISE, DRM_ORIENTATION_COUNTER_CLOCKWISE };
static int drm_display_orientation;
struct libinput_event { enum libinput_event_type type; unsigned code; int pressed; };
struct libinput_event_keyboard;
struct libinput_event_pointer;
struct libinput_event_touch;
struct libinput_device { bool supports_wake; };
struct libinput { struct libinput_event queue[32]; int read, end; };
typedef struct { int event_type, state; unsigned key; struct { int x, y; } point; } lv_indev_data_t;
typedef struct { void *user_data, *disp; } lv_indev_drv_t;
typedef struct { struct { struct { unsigned last_key; int last_state; } keyboard; } proc; } lv_indev_t;
/* INSTANCE */
static unsigned forwarded, destroyed, snapshots, queued;
static void lv_indev_reset(lv_indev_t *i) { (void)i; /* Actual reset leaves keyboard fields intact. */ }
static void libinput_dispatch(struct libinput *c) { (void)c; }
static struct libinput_event *libinput_get_event(struct libinput *c) { return c->read == c->end ? NULL : &c->queue[c->read++]; }
static enum libinput_event_type libinput_event_get_type(struct libinput_event *e) { return e->type; }
static void libinput_event_destroy(struct libinput_event *e) { (void)e; destroyed++; }
static struct libinput_event_keyboard *libinput_event_get_keyboard_event(struct libinput_event *e) { return (void *)e; }
static unsigned libinput_event_keyboard_get_key(struct libinput_event_keyboard *e) { return ((struct libinput_event *)e)->code; }
static int libinput_event_keyboard_get_key_state(struct libinput_event_keyboard *e) { return ((struct libinput_event *)e)->pressed; }
static struct libinput_event_pointer *libinput_event_get_pointer_event(struct libinput_event *e) { return (void *)e; }
static struct libinput_event_touch *libinput_event_get_touch_event(struct libinput_event *e) { return (void *)e; }
#define TRANSFORM(name, type) static int name(type *e, int extent) { (void)e; (void)extent; return 0; }
TRANSFORM(libinput_event_touch_get_x_transformed, struct libinput_event_touch)
TRANSFORM(libinput_event_touch_get_y_transformed, struct libinput_event_touch)
TRANSFORM(libinput_event_pointer_get_absolute_x_transformed, struct libinput_event_pointer)
TRANSFORM(libinput_event_pointer_get_absolute_y_transformed, struct libinput_event_pointer)
#define VALUE(name) static int name(struct libinput_event_pointer *e) { (void)e; return 0; }
VALUE(libinput_event_pointer_get_dx)
VALUE(libinput_event_pointer_get_dy)
VALUE(libinput_event_pointer_get_button)
VALUE(libinput_event_pointer_get_button_state)
static int lv_disp_get_hor_res(void *d) { (void)d; return 100; }
static int lv_disp_get_ver_res(void *d) { (void)d; return 100; }
static void libinput_drv_check_devices(void) {}
static void libinput_drv_handle_keyboard_input(libinput_drv_instance *i, struct libinput_event *e, lv_indev_data_t *d) {
    forwarded++;
    i->key = e->code; i->state = e->pressed;
    d->event_type = LV_INDEV_TYPE_KEYBOARD; d->key = e->code; d->state = e->pressed;
    libinput_event_destroy(e);
}
struct libevdev { int unused; };
static struct libevdev evdev;
static int fake_open(const char *p, int flags) { (void)p; (void)flags; return 7; }
static int fake_close(int fd) { assert(fd == 7); return 0; }
#define open fake_open
#define close fake_close
static int libevdev_new_from_fd(int fd, struct libevdev **d) { assert(fd == 7); *d = &evdev; return 0; }
static void libevdev_free(struct libevdev *d) { assert(d == &evdev); }
static int libevdev_get_event_value(struct libevdev *d, unsigned type, unsigned code) { (void)d; assert(type == EV_KEY); return !!(snapshots & (1u << (code == KEY_POWER ? 0 : code == KEY_VOLUMEUP ? 1 : 2))); }
static int libinput_device_keyboard_has_key(struct libinput_device *d, unsigned code) { (void)code; return d->supports_wake; }
/* ACTUAL DRIVER */
static void enqueue(libinput_drv_instance *i, unsigned code, int pressed) {
    struct libinput *q = i->libinput_context;
    assert(q->end < 32); queued++;
    q->queue[q->end++] = (struct libinput_event){LIBINPUT_EVENT_KEYBOARD_KEY, code, pressed};
}
static void drain(libinput_drv_instance *i) {
    lv_indev_drv_t d = {.user_data = i};
    lv_indev_data_t data = {0};
    while (libinput_read(&d, &data)) {}
    i->libinput_context->read = i->libinput_context->end = 0;
}
int main(void) {
    struct libinput qa = {0}, qb = {0};
    struct libinput_device device = {.supports_wake = true};
    lv_indev_t ia = {0}, ib = {0};
    libinput_drv_instance a = {.is_keyboard = true, .lv_indev_drv_type = LV_INDEV_TYPE_KEYBOARD, .indev = &ia, .libinput_context = &qa, .libinput_device = &device};
    libinput_drv_instance b = {.is_keyboard = true, .lv_indev_drv_type = LV_INDEV_TYPE_KEYBOARD, .indev = &ib, .libinput_context = &qb, .libinput_device = &device};
    assert(libinput_wake_key_activity() == -ENODEV);
    snapshots = 1;
    wake_add_instance(&a, "fake");
    snapshots = 0;
    wake_add_instance(&b, "fake");
    enqueue(&a, KEY_POWER, 0); drain(&a);
    assert(forwarded == 0 && a.wake_down == 0); /* Held at applet startup. */
    for (unsigned k = 0; k < 3; k++) {
        unsigned serial = wake_activity, count = forwarded;
        ia.proc.keyboard.last_key = 10; ia.proc.keyboard.last_state = 1;
        libinput_set_wake_keys_only(true);
        assert(ia.proc.keyboard.last_key == 0 && ia.proc.keyboard.last_state == 0);
        enqueue(&a, wake_codes[k], 1); drain(&a);
        assert(wake_activity == serial + 1 && forwarded == count);
        drain(&a); drain(&a); /* Empty polls cannot release a held gesture. */
        assert(a.wake_down == 1u << k);
        libinput_set_wake_keys_only(false);
        drain(&a); /* A prompt can already be shown here. */
        enqueue(&a, wake_codes[k], 0); drain(&a);
        assert(forwarded == count && a.wake_down == 0);
        enqueue(&a, wake_codes[k], 1); enqueue(&a, wake_codes[k], 0); drain(&a);
        assert(forwarded == count + 2); /* A fresh gesture works normally. */
    }
    unsigned count = forwarded;
    libinput_set_wake_keys_only(true);
    enqueue(&a, KEY_POWER, 1); enqueue(&a, KEY_POWER, 0);
    libinput_set_wake_keys_only(false); /* Queued quick tap crossing a prompt. */
    drain(&a); assert(forwarded == count);
    libinput_set_wake_keys_only(true);
    enqueue(&a, KEY_POWER, 1); enqueue(&a, KEY_VOLUMEUP, 1);
    enqueue(&b, KEY_POWER, 1); drain(&a); drain(&b);
    libinput_set_wake_keys_only(false); drain(&a); drain(&b);
    enqueue(&a, KEY_POWER, 0); drain(&a);
    assert(a.wake_suppressed == 2 && b.wake_suppressed == 1);
    enqueue(&b, KEY_POWER, 0); enqueue(&a, KEY_VOLUMEUP, 0); drain(&b); drain(&a);
    assert(forwarded == count);
    libinput_set_wake_keys_only(true);
    enqueue(&a, KEY_A, 1); enqueue(&a, KEY_A, 0); drain(&a);
    assert(forwarded == count + 2); /* Non-wake input mapping unchanged. */
    qa.queue[qa.end++] = (struct libinput_event){.type = LIBINPUT_EVENT_DEVICE_REMOVED}; drain(&a);
    assert(libinput_wake_key_activity() >= 0);
    qb.queue[qb.end++] = (struct libinput_event){.type = LIBINPUT_EVENT_DEVICE_REMOVED}; drain(&b);
    assert(libinput_wake_key_activity() == -ENODEV);
    assert(destroyed == queued + 2);
    puts("Actual libinput queue: wake edges, held/empty polls, transition drain, multi-key/device, fresh input and removal passed");
}
