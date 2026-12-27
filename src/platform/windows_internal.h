#ifndef OG_WINDOWS_INTERNAL_H
#define OG_WINDOWS_INTERNAL_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "internal.h"

wchar_t *ogw_wide(const char *s);
char *ogw_utf8(const wchar_t *s);
wchar_t *ogw_path(const char *s);

#endif
