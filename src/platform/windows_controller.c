#include "windows_internal.h"
#include "controller.h"
#include <xinput.h>
#include <hidsdi.h>

/* Windows reads Xbox controllers and everything that imitates them through XInput.
 * Those of PlayStation are read directly: they send a report whenever they change. */

#define XBOX_PADS 4
#define SONY_PADS 2
#define PADS (XBOX_PADS + SONY_PADS)
#define REPORT_MAX 1024

typedef struct {
    HANDLE file;           /* NULL if unused */
    HANDLE arrived;
    OVERLAPPED reading;    /* belongs to Windows while pending */
    bool pending, dualsense, usb;
    DWORD size;            /* bytes in each report */
    uint8_t report[REPORT_MAX];
    wchar_t path[300];
} Sony;

static struct {
    DWORD (WINAPI *read)(DWORD, XINPUT_STATE *);
    DWORD (WINAPI *vibrate)(DWORD, XINPUT_VIBRATION *);
    BOOLEAN (__stdcall *describe)(HANDLE, PHIDP_PREPARSED_DATA *);
    BOOLEAN (__stdcall *forget)(PHIDP_PREPARSED_DATA);
    NTSTATUS (__stdcall *sizes)(PHIDP_PREPARSED_DATA, PHIDP_CAPS);
} api;
static Sony sony[SONY_PADS];
static OgPad pads[PADS];
static bool connected[PADS];
static int current;
static double look_again;
static int look_at;
static double stop_at;     /* when the motors of the shaking controller stop, or 0 */
static int shaking;

/* Only from Windows itself: a file with this name next to the game may be anything. */
static HMODULE system_library(const wchar_t *name) {
    return LoadLibraryExW(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

#define LOAD(library, to, name) do { \
    FARPROC function_ = (library) ? GetProcAddress((library), (name)) : NULL; \
    memcpy(&(to), &function_, sizeof(to)); \
} while (0)

static void start(void) {
    static bool started;
    if (started) return;
    started = true;
    HMODULE xinput = system_library(L"xinput1_4.dll"), hid = system_library(L"hid.dll");
    LOAD(xinput, api.read, "XInputGetState");
    LOAD(xinput, api.vibrate, "XInputSetState");
    LOAD(hid, api.describe, "HidD_GetPreparsedData");
    LOAD(hid, api.forget, "HidD_FreePreparsedData");
    LOAD(hid, api.sizes, "HidP_GetCaps");
}

static void read_xbox(int i) {
    static const struct { WORD bit; int button; } buttons[] = {
        {XINPUT_GAMEPAD_A, OG_PAD_SOUTH}, {XINPUT_GAMEPAD_B, OG_PAD_EAST},
        {XINPUT_GAMEPAD_X, OG_PAD_WEST}, {XINPUT_GAMEPAD_Y, OG_PAD_NORTH},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, OG_PAD_LEFT_SHOULDER}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, OG_PAD_RIGHT_SHOULDER},
        {XINPUT_GAMEPAD_BACK, OG_PAD_BACK}, {XINPUT_GAMEPAD_START, OG_PAD_START},
        {XINPUT_GAMEPAD_LEFT_THUMB, OG_PAD_LEFT_STICK}, {XINPUT_GAMEPAD_RIGHT_THUMB, OG_PAD_RIGHT_STICK},
        {XINPUT_GAMEPAD_DPAD_UP, OG_PAD_UP}, {XINPUT_GAMEPAD_DPAD_DOWN, OG_PAD_DOWN},
        {XINPUT_GAMEPAD_DPAD_LEFT, OG_PAD_LEFT}, {XINPUT_GAMEPAD_DPAD_RIGHT, OG_PAD_RIGHT}
    };
    XINPUT_STATE state;
    memset(&state, 0, sizeof(state));
    memset(&pads[i], 0, sizeof(pads[i]));
    connected[i] = api.read((DWORD)i, &state) == ERROR_SUCCESS;
    if (!connected[i]) return;
    const XINPUT_GAMEPAD *g = &state.Gamepad;
    for (size_t b = 0; b < OG_ARRAY_LEN(buttons); b++)
        ogp_pad_set(&pads[i], buttons[b].button, (g->wButtons & buttons[b].bit) != 0);
    pads[i].left_x = ogp_pad_axis(g->sThumbLX, -32768, 32767);
    pads[i].left_y = ogp_pad_axis(g->sThumbLY, -32768, 32767);
    pads[i].right_x = ogp_pad_axis(g->sThumbRX, -32768, 32767);
    pads[i].right_y = ogp_pad_axis(g->sThumbRY, -32768, 32767);
    pads[i].left_trigger = (float)g->bLeftTrigger / 255;
    pads[i].right_trigger = (float)g->bRightTrigger / 255;
}

static void shake(int pad, float strength) {
    XINPUT_VIBRATION motors = {(WORD)(strength * 65535), (WORD)(strength * 40000)};
    if (api.vibrate) api.vibrate((DWORD)pad, &motors);
}

static void stop_shaking(void) {
    if (stop_at > 0) shake(shaking, 0);
    stop_at = 0;
}

static void close_sony(Sony *s) {
    if (s->pending) {
        /* Windows may write into the report until this returns. */
        DWORD n;
        CancelIoEx(s->file, &s->reading);
        GetOverlappedResult(s->file, &s->reading, &n, TRUE);
    }
    if (s->file) CloseHandle(s->file);
    if (s->arrived) CloseHandle(s->arrived);
    memset(s, 0, sizeof(*s));
}

static void open_sony(const wchar_t *path, bool dualsense) {
    Sony *s = NULL;
    for (int i = 0; i < SONY_PADS; i++) {
        if (!sony[i].file) s = &sony[i];
        else if (!wcscmp(sony[i].path, path)) return;
    }
    if (!s || wcslen(path) >= OG_ARRAY_LEN(s->path)) return;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    PHIDP_PREPARSED_DATA about = NULL;
    HIDP_CAPS caps;
    memset(&caps, 0, sizeof(caps));
    if (api.describe(file, &about)) {
        if (api.sizes(about, &caps) != HIDP_STATUS_SUCCESS) caps.InputReportByteLength = 0;
        api.forget(about);
    }
    HANDLE arrived = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!arrived || !caps.InputReportByteLength || caps.InputReportByteLength > REPORT_MAX) {
        if (arrived) CloseHandle(arrived);
        CloseHandle(file);
        return;
    }
    s->file = file;
    s->arrived = arrived;
    s->dualsense = dualsense;
    s->size = caps.InputReportByteLength;
    s->usb = s->size == 64;
    wcscpy_s(s->path, OG_ARRAY_LEN(s->path), path);
}

static void look_for_sony(void) {
    RAWINPUTDEVICELIST devices[128];
    UINT count = OG_ARRAY_LEN(devices);
    if (!api.describe || !api.forget || !api.sizes) return;
    count = GetRawInputDeviceList(devices, &count, sizeof(devices[0]));
    if (count == (UINT)-1) return;
    for (UINT i = 0; i < count; i++) {
        RID_DEVICE_INFO info;
        UINT size = sizeof(info);
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        if (devices[i].dwType != RIM_TYPEHID ||
            GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &info, &size) == (UINT)-1 ||
            info.hid.dwVendorId != OGP_SONY || info.hid.usUsagePage != 1 || info.hid.usUsage != 5) continue;
        DWORD product = info.hid.dwProductId;
        bool dualsense = product == 0x0ce6 || product == 0x0df2;
        if (!dualsense && product != 0x05c4 && product != 0x09cc && product != 0x0ba0) continue;
        wchar_t path[300];
        UINT length = OG_ARRAY_LEN(path);
        UINT copied = GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICENAME, path, &length);
        if (copied == (UINT)-1 || copied == 0) continue;
        path[OG_ARRAY_LEN(path) - 1] = 0;
        open_sony(path, dualsense);
    }
}

static void read_sony(Sony *s, OgPad *pad) {
    /* Several reports arrive in each frame. The last one counts. */
    for (int i = 0; i < 100 && s->file; i++) {
        if (!s->pending) {
            memset(&s->reading, 0, sizeof(s->reading));
            s->reading.hEvent = s->arrived;
            if (!ReadFile(s->file, s->report, s->size, NULL, &s->reading) && GetLastError() != ERROR_IO_PENDING) {
                close_sony(s); /* disconnected */
                return;
            }
            s->pending = true;
        }
        DWORD n = 0;
        if (!GetOverlappedResult(s->file, &s->reading, &n, FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE) return;
            s->pending = false;
            close_sony(s);
            return;
        }
        s->pending = false;
        ogp_pad_sony(s->report, n, s->dualsense, s->usb, pad);
    }
}

bool og_pad_read(OgPad *out) {
    double now = og_time();
    start();
    /* Asking for a controller that is not there takes long, so ask for one at a time. */
    bool look = now >= look_again;
    if (look) {
        look_again = now + .5;
        look_at = (look_at + 1) % (XBOX_PADS + 1);
        if (look_at == XBOX_PADS) look_for_sony();
    }
    if (now >= stop_at) stop_shaking();

    int busy = -1, any = -1;
    for (int i = 0; i < PADS; i++) {
        if (i < XBOX_PADS) {
            if (api.read && (connected[i] || (look && look_at == i))) read_xbox(i);
        } else {
            Sony *s = &sony[i - XBOX_PADS];
            if (s->file) read_sony(s, &pads[i]);
            connected[i] = s->file != NULL;
            if (!connected[i]) memset(&pads[i], 0, sizeof(pads[i]));
            else pads[i].kind = OG_PAD_PLAYSTATION;
        }
        if (!connected[i]) continue;
        any = i;
        if (ogp_pad_busy(&pads[i])) busy = i;
    }
    /* Stay with a controller until another one is used alone. */
    if (!connected[current] && any >= 0) current = any;
    if (busy >= 0 && !ogp_pad_busy(&pads[current])) current = busy;
    *out = pads[current];
    return connected[current];
}

void og_pad_bump(float strength, float seconds) {
    stop_shaking();
    if (current >= XBOX_PADS || !connected[current]) return;
    shaking = current;
    stop_at = og_time() + seconds;
    shake(shaking, OG_CLAMP(strength, 0.0f, 1.0f));
}

void og_pad_close(void) {
    stop_shaking();
    for (int i = 0; i < SONY_PADS; i++) close_sony(&sony[i]);
    memset(pads, 0, sizeof(pads));
    memset(connected, 0, sizeof(connected));
}

void og_keep_awake(void) {
    SetThreadExecutionState(ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
}
