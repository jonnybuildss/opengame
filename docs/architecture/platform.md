# Platform abstraction layer

`include/og/platform.h` defines the operating-system interface used by the game.
Implementations live in `src/platform/`:

| Files | Purpose |
| --- | --- |
| `common.c` | Shared atomic operations, address parsing, input state, and URL validation |
| `windows*.c` | Win32 files, threads, UDP, windows, WASAPI audio, and WinHTTP |
| `posix*.c` | Shared Linux and macOS system services and libcurl HTTP |
| `linux*.c` | X11 windows and ALSA audio |
| `macos_window.m`, `macos_audio.c` | Cocoa windows and Core Audio output through Audio Queue Services |
| `gl_context.h` | OpenGL in a window, implemented by the files for windows |
| `controller.c`, `*_controller.c` | Game controllers through XInput, evdev, and Apple's GameController framework |

## Decisions

- **Runtime loading.** Linux loads X11, ALSA, and libcurl at runtime, and macOS
  loads the system libcurl at runtime. Building therefore requires no additional
  development packages. ALSA also works with PulseAudio and PipeWire through
  their ALSA compatibility devices. If audio is unavailable, audio functions
  report failure or return no writable frames, allowing the game to continue.
- **System libraries on Windows.** Windows would prefer libraries in the folder of
  the game to its own. Players may start the game from a downloads folder, where
  any website can place a file. The game therefore takes system libraries only
  from the system: the linker option `/DEPENDENTLOADFLAG` covers those it starts
  with, and `og_trust_system_only` those loaded later. The test
  `planted_libraries` starts the game among such files.
- **OpenGL.** `og_window_gl_create` starts OpenGL 3.3 in an existing window, through
  `wgl`, GLX, or `NSOpenGLContext`. Nothing is linked: Windows loads `opengl32.dll` from
  the system folder, Linux `libGL.so.1`, and macOS has it in its window framework.
  After `og_window_gl_destroy`, or if creating it fails, `og_window_present` shows
  pictures of the processor in the same window. On Windows, a window can receive a
  format for OpenGL only once, so a hidden one is used to ask for the best.
- **Memory.** Platform allocations use the engine allocator. The caller owns
  buffers returned by `og_file_read` and frees them with `og_free`.
- **Files.** Atomic writes create an exclusive temporary file in the destination
  directory, flush it, and replace the destination. Private files use mode 0600
  on POSIX and a protected access-control list granting access only to the
  current user on Windows. On POSIX, a non-private atomic write preserves the
  permission bits of an existing file, including executable bits.
- **Timing and atomics.** `og_time` returns monotonic seconds. Atomic additions
  return the value after the addition. All atomic operations are sequentially
  consistent.
- **Threads.** Mutexes are non-recursive.
- **Networking.** UDP sockets are nonblocking and allow broadcasts. Oversized
  and empty datagrams are discarded. Address text has the form `a.b.c.d` or
  `a.b.c.d:port`.
- **Router.** `og_gateway_ip` reads the system's routing table. `og_tcp_open`
  starts a nonblocking connection, meant for short questions to the router. macOS
  asks the player before the game may contact the router or other devices at home;
  `NSLocalNetworkUsageDescription` in `tools/package.cmake` tells them why.
- **Input.** Each window stores its own input state and copies it to the caller
  during polling. Closing a window sets `quit`; the caller then destroys the
  window. Mouse positions are mapped to the most recently presented framebuffer,
  which is stretched across the entire client area. Losing focus releases held
  keys and suspends mouse capture until focus returns.
- **Audio.** Audio output uses a bounded queue of approximately 80 milliseconds.
  On Windows it uses WASAPI: with the older waveOut functions and Windows 11, a
  queue of 60 milliseconds has gaps, while WASAPI has none even with 40. A device
  that is lost, or that the player no longer uses, is closed. Opening it again then
  gives the current one.
  The audio functions are intended to be called from one thread. In the game, this
  is the thread that mixes [sound](sound.md).
- **HTTP.** Redirects are followed manually, up to ten times, and every destination
  is validated. Plain HTTP is accepted only for `127.0.0.1`, `localhost`, and
  `::1`; redirects from HTTPS to HTTP are rejected. The callback receives the
  actual HTTP status, including error statuses. An empty response produces one
  callback with zero bytes. `og_http_get` returns true when the transfer
  completes, regardless of HTTP status, and false for transport errors,
  rejected URLs, or callback cancellation. If a server ignores a Range request,
  the callback receives status 200 and the caller must handle that response.
- **Processes.** `og_spawn` passes `args` after the executable name and launches
  the process directly. The child is detached and does not inherit standard
  input or output on POSIX; on Windows it inherits no handles and may bring its
  window to the front if the caller could. `og_command_line` replaces the
  arguments of `main` with UTF-8 ones, because Windows passes them in a legacy
  code page.
- **Controllers.** `og_pad_read` returns the state of the controller that was used
  last, in the same form for all makers: buttons are named by their place. No
  library is added. Windows reads Xbox controllers through XInput, loaded only
  from the system folder, and the reports of PlayStation controllers directly.
  It does not translate Nintendo's own controllers, which therefore do nothing
  there. Linux reads `/dev/input`, where the login service grants access to
  controllers, and looks for new ones when that folder changes. macOS calls
  Apple's framework through the C interface of the Objective-C runtime. Vibration
  works with Xbox controllers on Windows and with all controllers whose Linux
  driver offers it.

## Building tests

Include `tests/platform.cmake` from the project's test configuration. The
fragment defines `test_platform`, which links against `og_engine`.
