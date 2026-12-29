#include "controller.h"

bool ogp_pad_busy(const OgPad *pad) {
    return pad->buttons || pad->left_trigger > .3f || pad->right_trigger > .3f ||
           fabsf(pad->left_x) > .5f || fabsf(pad->left_y) > .5f ||
           fabsf(pad->right_x) > .5f || fabsf(pad->right_y) > .5f;
}

void ogp_pad_set(OgPad *pad, int button, bool down) {
    if (down) pad->buttons |= OG_PAD_BIT(button);
    else pad->buttons &= ~OG_PAD_BIT(button);
}

float ogp_pad_axis(int value, int min, int max) {
    if (max <= min) return 0;
    double v = ((double)value - min) / ((double)max - min) * 2 - 1;
    return (float)OG_CLAMP(v, -1.0, 1.0);
}

bool ogp_pad_sony(const uint8_t *report, size_t len, bool dualsense, bool usb, OgPad *out) {
    /* The PlayStation 4 controller sends the buttons before the triggers. So does the
     * newer one through Bluetooth, until a program asks it for its full reports. */
    size_t start, triggers = 7, buttons = 4;
    if (!len) return false;
    if (report[0] == 0x01) start = 1;
    else if (report[0] == 0x31 && dualsense) start = 2;
    else if (report[0] == 0x11 && !dualsense) start = 3;
    else return false;
    if (dualsense && (usb || report[0] == 0x31)) { triggers = 4; buttons = 7; }
    if (len < start + 9) return false;

    const uint8_t *r = report + start;
    memset(out, 0, sizeof(*out));
    out->kind = OG_PAD_PLAYSTATION;
    out->left_x = ogp_pad_axis(r[0], 0, 255);
    out->left_y = -ogp_pad_axis(r[1], 0, 255);
    out->right_x = ogp_pad_axis(r[2], 0, 255);
    out->right_y = -ogp_pad_axis(r[3], 0, 255);
    out->left_trigger = (float)r[triggers] / 255;
    out->right_trigger = (float)r[triggers + 1] / 255;

    static const uint8_t cross[8] = {1, 1 | 2, 2, 2 | 4, 4, 4 | 8, 8, 8 | 1}; /* clockwise */
    unsigned direction = r[buttons] & 15u, points = direction < 8 ? cross[direction] : 0;
    ogp_pad_set(out, OG_PAD_UP, points & 1);
    ogp_pad_set(out, OG_PAD_RIGHT, points & 2);
    ogp_pad_set(out, OG_PAD_DOWN, points & 4);
    ogp_pad_set(out, OG_PAD_LEFT, points & 8);
    ogp_pad_set(out, OG_PAD_WEST, r[buttons] & 0x10);
    ogp_pad_set(out, OG_PAD_SOUTH, r[buttons] & 0x20);
    ogp_pad_set(out, OG_PAD_EAST, r[buttons] & 0x40);
    ogp_pad_set(out, OG_PAD_NORTH, r[buttons] & 0x80);
    ogp_pad_set(out, OG_PAD_LEFT_SHOULDER, r[buttons + 1] & 0x01);
    ogp_pad_set(out, OG_PAD_RIGHT_SHOULDER, r[buttons + 1] & 0x02);
    ogp_pad_set(out, OG_PAD_BACK, r[buttons + 1] & 0x10);
    ogp_pad_set(out, OG_PAD_START, r[buttons + 1] & 0x20);
    ogp_pad_set(out, OG_PAD_LEFT_STICK, r[buttons + 1] & 0x40);
    ogp_pad_set(out, OG_PAD_RIGHT_STICK, r[buttons + 1] & 0x80);
    return true;
}
