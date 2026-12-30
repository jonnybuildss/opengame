#ifndef OG_PLATFORM_INTERNAL_H
#define OG_PLATFORM_INTERNAL_H

#include "og/platform.h"

#define OGP_URL_MAX 8192
#define OGP_MAX_REDIRECTS 10
#define OGP_UDP_MAX 65507

typedef struct {
    bool https;
    bool loopback;
    uint16_t port;
    char host[256]; /* IPv6 literals are stored without brackets. */
    char path[OGP_URL_MAX];
} OgpUrl;

char *ogp_strdup(const char *s);
bool ogp_url_parse(const char *text, OgpUrl *out);
bool ogp_url_format(const OgpUrl *url, char *out, size_t cap);
bool ogp_url_redirect(const OgpUrl *base, const char *location, OgpUrl *out);
bool ogp_is_redirect(int status);

/* Build a unique sibling path for atomic replacement. */
bool ogp_temp_path(const char *path, char *out, size_t cap);

void ogp_input_begin(OgInput *in);
void ogp_input_key(OgInput *in, int key, bool down);
void ogp_input_button(OgInput *in, int button, bool down);
void ogp_input_focus(OgInput *in, bool focused);
void ogp_input_codepoint(OgInput *in, uint32_t cp);
void ogp_input_text(OgInput *in, const char *utf8);
/* Record a native position relative to the top left of the drawable. */
void ogp_window_pointer(OgWindow *w, int x, int y);
void ogp_input_copy(OgInput *out, const OgInput *raw, int win_w, int win_h, int ui_w, int ui_h);
size_t ogp_utf8_encode(uint32_t cp, char out[4]);
/* Decode one code point. Returns bytes consumed, or 0 for invalid input. */
size_t ogp_utf8_decode(const char *s, size_t len, uint32_t *cp);
bool ogp_utf8_valid(const char *s, size_t len);

/* Copy a function pointer out of a dlsym-style object pointer. */
#define OGP_LOAD_SYM(lib, dst, name) do { \
    void *ogp_sym_ = og_lib_sym((lib), (name)); \
    if (sizeof(dst) == sizeof(ogp_sym_)) memcpy(&(dst), &ogp_sym_, sizeof(dst)); \
} while (0)

#endif
