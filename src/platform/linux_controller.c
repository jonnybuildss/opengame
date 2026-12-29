#include "controller.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* The kernel offers every controller as a file in /dev/input. The login service lets
 * the person in front of the screen open those of controllers, but not keyboards. */

#define PADS 4
#define LONG_BITS (8 * sizeof(unsigned long))
#define LONGS(bits) (((bits) + LONG_BITS - 1) / LONG_BITS)

enum { LEFT_X, LEFT_Y, RIGHT_X, RIGHT_Y, LEFT_PULL, RIGHT_PULL, CROSS_X, CROSS_Y, AXES };

typedef struct {
    bool open, lost;       /* lost: events were dropped, read everything again */
    int file;
    char name[16];         /* such as event7 */
    bool named_by_place;   /* the driver tells the left and the upper button apart */
    bool vibrates;
    int effect;            /* -1 before the first vibration */
    int axes[AXES];        /* code of each axis, or -1 */
    int min[AXES], max[AXES];
    OgPad pad;
} Pad;

static Pad pads[PADS];
static int current;
static bool started;
static int watch = -1;     /* tells about changes in the folder */

static bool bit(const unsigned long *bits, int n) {
    return bits[(size_t)n / LONG_BITS] >> ((size_t)n % LONG_BITS) & 1;
}

static void press(Pad *p, int code, bool down) {
    static const struct { int code, button; } buttons[] = {
        {BTN_SOUTH, OG_PAD_SOUTH}, {BTN_EAST, OG_PAD_EAST},
        {BTN_TL, OG_PAD_LEFT_SHOULDER}, {BTN_TR, OG_PAD_RIGHT_SHOULDER},
        {BTN_SELECT, OG_PAD_BACK}, {BTN_START, OG_PAD_START},
        {BTN_THUMBL, OG_PAD_LEFT_STICK}, {BTN_THUMBR, OG_PAD_RIGHT_STICK},
        {BTN_DPAD_UP, OG_PAD_UP}, {BTN_DPAD_DOWN, OG_PAD_DOWN},
        {BTN_DPAD_LEFT, OG_PAD_LEFT}, {BTN_DPAD_RIGHT, OG_PAD_RIGHT}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(buttons); i++)
        if (buttons[i].code == code) ogp_pad_set(&p->pad, buttons[i].button, down);
    /* Most drivers send the codes of X and Y for the buttons with these letters, which
     * have another place than the kernel's names for the same codes say. */
    if (code == BTN_NORTH) ogp_pad_set(&p->pad, p->named_by_place ? OG_PAD_NORTH : OG_PAD_WEST, down);
    if (code == BTN_WEST) ogp_pad_set(&p->pad, p->named_by_place ? OG_PAD_WEST : OG_PAD_NORTH, down);
    if (code == BTN_TL2 && p->axes[LEFT_PULL] < 0) p->pad.left_trigger = down;
    if (code == BTN_TR2 && p->axes[RIGHT_PULL] < 0) p->pad.right_trigger = down;
}

static void move(Pad *p, int axis, int value) {
    float v = ogp_pad_axis(value, p->min[axis], p->max[axis]);
    switch (axis) {
    case LEFT_X: p->pad.left_x = v; break;
    case LEFT_Y: p->pad.left_y = -v; break;
    case RIGHT_X: p->pad.right_x = v; break;
    case RIGHT_Y: p->pad.right_y = -v; break;
    case LEFT_PULL: p->pad.left_trigger = (v + 1) / 2; break;
    case RIGHT_PULL: p->pad.right_trigger = (v + 1) / 2; break;
    case CROSS_X:
        ogp_pad_set(&p->pad, OG_PAD_LEFT, value < 0);
        ogp_pad_set(&p->pad, OG_PAD_RIGHT, value > 0);
        break;
    default:
        ogp_pad_set(&p->pad, OG_PAD_UP, value < 0);
        ogp_pad_set(&p->pad, OG_PAD_DOWN, value > 0);
    }
}

/* Read where everything is now. */
static void refresh(Pad *p) {
    unsigned long keys[LONGS(KEY_CNT)] = {0};
    if (ioctl(p->file, EVIOCGKEY(sizeof(keys)), keys) >= 0)
        for (int code = BTN_GAMEPAD; code <= BTN_DPAD_RIGHT; code++) press(p, code, bit(keys, code));
    for (int i = 0; i < AXES; i++) {
        struct input_absinfo info;
        if (p->axes[i] < 0 || ioctl(p->file, EVIOCGABS(p->axes[i]), &info) < 0) continue;
        p->min[i] = info.minimum;
        p->max[i] = info.maximum;
        move(p, i, info.value);
    }
}

static bool open_pad(Pad *p, const char *name) {
    char path[40];
    snprintf(path, sizeof(path), "/dev/input/%s", name);
    memset(p, 0, sizeof(*p));
    bool writable = true; /* needed to vibrate */
    p->file = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (p->file < 0) {
        writable = false;
        p->file = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    }
    if (p->file < 0) return false;
    unsigned long keys[LONGS(KEY_CNT)] = {0}, axes[LONGS(ABS_CNT)] = {0}, effects[LONGS(FF_CNT)] = {0};
    struct input_id id = {0};
    if (ioctl(p->file, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0 || !bit(keys, BTN_GAMEPAD) ||
        ioctl(p->file, EVIOCGBIT(EV_ABS, sizeof(axes)), axes) < 0 || !bit(axes, ABS_X) || !bit(axes, ABS_Y)) {
        close(p->file);
        return false;
    }
    if (ioctl(p->file, EVIOCGID, &id) >= 0) {
        if (id.vendor == OGP_SONY) p->pad.kind = OG_PAD_PLAYSTATION;
        if (id.vendor == OGP_NINTENDO) p->pad.kind = OG_PAD_NINTENDO;
        p->named_by_place = p->pad.kind != OG_PAD_XBOX;
    }
    p->vibrates = writable && ioctl(p->file, EVIOCGBIT(EV_FF, sizeof(effects)), effects) >= 0 && bit(effects, FF_RUMBLE);
    p->effect = -1;

    /* Drivers use these axes in three ways, depending on what else there is. */
    bool twist = bit(axes, ABS_RX) && bit(axes, ABS_RY);
    bool pedals = bit(axes, ABS_GAS) && bit(axes, ABS_BRAKE);
    bool z = bit(axes, ABS_Z) && bit(axes, ABS_RZ);
    int *a = p->axes;
    a[LEFT_X] = ABS_X;
    a[LEFT_Y] = ABS_Y;
    a[RIGHT_X] = twist ? ABS_RX : z ? ABS_Z : -1;
    a[RIGHT_Y] = twist ? ABS_RY : z ? ABS_RZ : -1;
    a[LEFT_PULL] = pedals ? ABS_BRAKE : twist && z ? ABS_Z : -1;
    a[RIGHT_PULL] = pedals ? ABS_GAS : twist && z ? ABS_RZ : -1;
    a[CROSS_X] = bit(axes, ABS_HAT0X) ? ABS_HAT0X : -1;
    a[CROSS_Y] = bit(axes, ABS_HAT0Y) ? ABS_HAT0Y : -1;
    og_copy(p->name, sizeof(p->name), name);
    p->open = true;
    refresh(p);
    return true;
}

static bool found(void *user, const char *name, bool is_dir) {
    (void)user;
    if (is_dir || strncmp(name, "event", 5) || strlen(name) >= sizeof(pads[0].name)) return true;
    Pad *unused = NULL;
    for (int i = 0; i < PADS; i++) {
        if (!pads[i].open) unused = &pads[i];
        else if (!strcmp(pads[i].name, name)) return true;
    }
    if (unused) open_pad(unused, name);
    return unused != NULL;
}

/* Look for new controllers when the folder changes. The login service allows access
 * to a file shortly after it appears, which counts as a change as well. */
static void look(void) {
    static double again;
    bool changed = !started;
    if (!started) {
        started = true;
        watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (watch >= 0 && inotify_add_watch(watch, "/dev/input", IN_CREATE | IN_ATTRIB) < 0) {
            close(watch);
            watch = -1;
        }
    }
    if (watch >= 0) {
        char events[2048];
        while (read(watch, events, sizeof(events)) > 0) changed = true;
    } else if (og_time() >= again) {
        changed = true;
        again = og_time() + 3;
    }
    if (changed) og_list_dir("/dev/input", found, NULL);
}

static void read_events(Pad *p) {
    struct input_event events[32];
    for (;;) {
        ssize_t n = read(p->file, events, sizeof(events));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            close(p->file); /* disconnected */
            memset(p, 0, sizeof(*p));
        }
        if (n <= 0) return;
        for (size_t i = 0; i < (size_t)n / sizeof(events[0]); i++) {
            const struct input_event *e = &events[i];
            if (e->type == EV_SYN && e->code == SYN_DROPPED) p->lost = true;
            else if (e->type == EV_SYN && e->code == SYN_REPORT && p->lost) {
                p->lost = false;
                refresh(p);
            } else if (p->lost) continue;
            else if (e->type == EV_KEY) press(p, e->code, e->value != 0);
            else if (e->type == EV_ABS)
                for (int axis = 0; axis < AXES; axis++)
                    if (p->axes[axis] == e->code) move(p, axis, e->value);
        }
    }
}

bool og_pad_read(OgPad *out) {
    look();
    int busy = -1, any = -1;
    for (int i = 0; i < PADS; i++) {
        if (pads[i].open) read_events(&pads[i]);
        if (!pads[i].open) continue;
        any = i;
        if (ogp_pad_busy(&pads[i].pad)) busy = i;
    }
    /* Stay with a controller until another one is used alone. */
    if (!pads[current].open && any >= 0) current = any;
    if (busy >= 0 && !ogp_pad_busy(&pads[current].pad)) current = busy;
    *out = pads[current].pad;
    return pads[current].open;
}

void og_pad_bump(float strength, float seconds) {
    Pad *p = &pads[current];
    if (!p->open || !p->vibrates) return;
    strength = OG_CLAMP(strength, 0.0f, 1.0f);
    struct ff_effect effect;
    memset(&effect, 0, sizeof(effect));
    effect.type = FF_RUMBLE;
    effect.id = (int16_t)p->effect;
    effect.u.rumble.strong_magnitude = (uint16_t)(strength * 65535);
    effect.u.rumble.weak_magnitude = (uint16_t)(strength * 40000);
    effect.replay.length = (uint16_t)(OG_CLAMP(seconds, 0.0f, 5.0f) * 1000);
    if (ioctl(p->file, EVIOCSFF, &effect) < 0) return;
    p->effect = effect.id;
    struct input_event play;
    memset(&play, 0, sizeof(play));
    play.type = EV_FF;
    play.code = (uint16_t)effect.id;
    play.value = 1;
    if (write(p->file, &play, sizeof(play)) < 0) p->vibrates = false;
}

void og_pad_close(void) {
    for (int i = 0; i < PADS; i++) if (pads[i].open) close(pads[i].file);
    memset(pads, 0, sizeof(pads));
    if (watch >= 0) close(watch);
    watch = -1;
    started = false;
}

void og_keep_awake(void) {
    static bool tried;
    static void *display;
    static int (*reset)(void *), (*flush)(void *);
    if (!tried) {
        tried = true;
        void *(*connect_to)(const char *) = NULL;
        OgLib *lib = og_lib_open("libX11.so.6");
        if (!lib) return;
        OGP_LOAD_SYM(lib, connect_to, "XOpenDisplay");
        OGP_LOAD_SYM(lib, reset, "XResetScreenSaver");
        OGP_LOAD_SYM(lib, flush, "XFlush");
        if (connect_to && reset && flush) display = connect_to(NULL);
    }
    if (!display) return;
    reset(display);
    flush(display);
}
