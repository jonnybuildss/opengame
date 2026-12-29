#include "windows_internal.h"
#include <shellapi.h>
#include <io.h>
#include <fcntl.h>

static bool valid_stream(DWORD id) {
    HANDLE h = GetStdHandle(id);
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    return GetFileType(h) != FILE_TYPE_UNKNOWN;
}

void og_trust_system_only(void) {
    /* This is for libraries that Windows loads later. Those that the game needs to
     * start are already loaded; /DEPENDENTLOADFLAG in CMakeLists.txt covers them. */
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
}

void og_command_line(int *argc, char ***argv) {
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!wide) return;
    char **out = count > 0 ? og_calloc((size_t)count + 1, sizeof(*out)) : NULL;
    bool ok = out != NULL;
    for (int i = 0; ok && i < count; i++) {
        out[i] = ogw_utf8(wide[i]);
        ok = out[i] != NULL;
    }
    LocalFree(wide);
    if (ok) {
        /* Like the originals, these last until the process ends. */
        *argc = count;
        *argv = out;
    } else if (out) {
        for (int i = 0; i < count; i++) og_free(out[i]);
        og_free(out);
    }
}

void og_console_attach(void) {
    bool in = valid_stream(STD_INPUT_HANDLE);
    bool out = valid_stream(STD_OUTPUT_HANDLE);
    bool err = valid_stream(STD_ERROR_HANDLE);
    if (in && out && err) return;
    HANDLE saved_in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE saved_out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE saved_err = GetStdHandle(STD_ERROR_HANDLE);
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    FILE *f = NULL;
    if (!in) {
        if (freopen_s(&f, "CONIN$", "r", stdin) != 0) SetStdHandle(STD_INPUT_HANDLE, saved_in);
    } else SetStdHandle(STD_INPUT_HANDLE, saved_in);
    if (!out) {
        if (freopen_s(&f, "CONOUT$", "w", stdout) != 0) SetStdHandle(STD_OUTPUT_HANDLE, saved_out);
    } else SetStdHandle(STD_OUTPUT_HANDLE, saved_out);
    if (!err) {
        if (freopen_s(&f, "CONOUT$", "w", stderr) != 0) SetStdHandle(STD_ERROR_HANDLE, saved_err);
    } else SetStdHandle(STD_ERROR_HANDLE, saved_err);
}
