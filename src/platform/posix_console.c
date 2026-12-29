#include "og/platform.h"

void og_trust_system_only(void) {}

void og_console_attach(void) {}

void og_command_line(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
}
