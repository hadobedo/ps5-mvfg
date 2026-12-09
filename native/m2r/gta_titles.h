/* gta_titles.h - GTA VI's title IDs, shared by the payload (one/ps5fg.c), the launch injector (m2inj.c), the
 * auto-launcher (auto/ps5fg_auto.c) and fwprobe.c.
 * One game under three title IDs: patches/PPSA38500.xml lists all three for the same addresses (so does ViceTuner,
 * HSgod/ps5-fpsunlocker-gta6, which patches all three at the same ones). Recognising them only lets a launch be found.
 * What may be written is decided as before: the game check (one/checks.inc) reports the code fingerprint, and every
 * write site is checked against its own original bytes first, so a copy whose code differs gets "nothing done" at the
 * sites that differ, whatever its title ID. */
#pragma once
#include <stddef.h>
#include <string.h>

#define GTA_NTITLES 3
#define GTA_TITLES_TEXT "PPSA38500, PPSA01547 or PPSA29660"

/* the k-th title ID, 0 <= k < GTA_NTITLES (0 = PPSA38500, the one this was built and tested on) */
static inline const char *gta_title(int k) {
    static const char ids[GTA_NTITLES][10] = {"PPSA38500", "PPSA01547", "PPSA29660"};
    return ids[k];
}
/* the GTA VI title ID in this 9 or more bytes, or NULL */
static inline const char *gta_title_at(const char *s) {
    for (int k = 0; k < GTA_NTITLES; k++)
        if (memcmp(s, gta_title(k), 9) == 0)
            return gta_title(k);
    return NULL;
}
/* the GTA VI title ID anywhere in an app-info record (its offset there is not fixed), or NULL */
static inline const char *gta_title_in(const void *rec, size_t len) {
    for (size_t o = 0; o + 9 <= len; o++) {
        const char *t = gta_title_at((const char *)rec + o);
        if (t)
            return t;
    }
    return NULL;
}
