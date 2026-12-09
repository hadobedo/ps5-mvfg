/* Host test for cave.inc (v0.7): which layout a launch uses, libc.prx's tail, the claim, other mods' reservations and the
 * four-piece eboot layout - cave.inc itself, run against a made-up game process (its memory, its libc.prx, the other
 * mods' settings files). Built twice: the 40->120 payload, and -DONE_60=1 (main's layout always).
 *   bash native/one/tests/run_cave_inc_test.sh */
#define _DEFAULT_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef ONE_60
#define ONE_60 0
#endif

static int g_fail;
#define CHECK(c, ...)                                                                                                   \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

/* ---- the made-up game process ---- */
#define BASE 0x400000u         /* the eboot's base */
#define LIBC 0x80000000u       /* libc.prx's base */
#define TAIL_LO 0x115be0u      /* libc.prx: its last 16 code bytes and the free rest of its page */
#define TAIL_HI 0x118000u
#define GOT_RB 0xa3eaa28u      /* the eboot's RegisterBuffers2 GOT slot (cave.inc LT_GOT_RB) */
static uint8_t g_pad[0x8f6c000u - 0x8f69300u]; /* eboot 0x8f69300..0x8f6c000 */
static uint8_t g_tail[TAIL_HI - TAIL_LO];
static uint64_t g_got;            /* 0 = not linked yet */
static int g_has_libc, g_libc_readable;
static char g_dir[256], g_vip[300], g_unl[300], g_vt[300];
static int g_flag_eboot, g_flag_libc; /* /data/ps5-fg/switches/cave-eboot, /data/ps5-fg/switches/cave-libc */

static uint8_t *at(uintptr_t a, size_t n) {
    if (a >= BASE + 0x8f69300u && a + n <= BASE + 0x8f6c000u)
        return g_pad + (a - BASE - 0x8f69300u);
    if (g_libc_readable && a >= LIBC + TAIL_LO && a + n <= LIBC + TAIL_HI)
        return g_tail + (a - LIBC - TAIL_LO);
    return NULL;
}
static int rd(pid_t pid, uintptr_t a, void *dst, size_t n) {
    (void)pid;
    if (a == BASE + GOT_RB && n == 8) {
        memcpy(dst, &g_got, 8);
        return 0;
    }
    uint8_t *p = at(a, n);
    if (!p)
        return -1;
    memcpy(dst, p, n);
    return 0;
}
static int wr(pid_t pid, uintptr_t a, const void *src, size_t n) {
    (void)pid;
    uint8_t *p = at(a, n);
    if (!p)
        return -1;
    memcpy(p, src, n);
    return 0;
}
static char g_log[16384];
static void out(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const size_t l = strlen(g_log);
    vsnprintf(g_log + l, sizeof(g_log) - l, fmt, ap);
    va_end(ap);
}
static int kernel_dynlib_handle(pid_t pid, const char *name, uint32_t *h) {
    (void)pid;
    if (!g_has_libc || strcmp(name, "libc.prx") != 0)
        return -1;
    *h = 7;
    return 0;
}
static intptr_t kernel_dynlib_mapbase_addr(pid_t pid, uint32_t h) {
    (void)pid;
    return h == 7 ? (intptr_t)LIBC : 0;
}
static int test_stat(const char *p, struct stat *st) {
    if (!strcmp(p, "/data/ps5-fg/switches/cave-eboot"))
        return g_flag_eboot ? 0 : -1;
    if (!strcmp(p, "/data/ps5-fg/switches/cave-libc"))
        return g_flag_libc ? 0 : -1;
    if (!strncmp(p, "/data/", 6))
        return -1; /* no other switch set */
    return stat(p, st);
}
#define stat(p, st) test_stat(p, st)
static int up_written_ranges(uint32_t *va, uint32_t *len, int cap, uint32_t lo, uint32_t hi) {
    (void)va, (void)len, (void)cap, (void)lo, (void)hi;
    return 0; /* no XML patches */
}
static int up_psp_padding_ranges(uint32_t *va, uint32_t *len, int cap, uint32_t lo, uint32_t hi) {
    (void)va, (void)len, (void)cap, (void)lo, (void)hi;
    return 0; /* no PS Patch System file */
}

/* ---- what ps5fg.c gives cave.inc ---- */
#define VA_STUB 0x8f6af80u
#define VA_STUB_PSSR 0x8f6afa0u
#define STUB_LEN 27u
#define VA_EBOOT_END 0xe7c8000u
#include "../../m2r/reg_shared.h"
#include "../../m3b2/alloc_shared.h"
static int g_lay_mods = 0;
#define VA_REG_DATA (g_lay_mods ? REG_DATA_VA : REG_DATA_VA_MAIN)
#define VA_ALLOC_DATA (g_lay_mods ? ALLOC_DATA_VA : ALLOC_DATA_VA_MAIN)
/* the pieces' sizes as built (reghook_blob.h: 3877 bytes, reg_entry 2692, hook2 from 0xc80; threadblob 2068) */
#define BLOB_LEN 3877u
#define ENTRY_LEN 2692u
static unsigned char g_blob[BLOB_LEN];
unsigned one_reghook_len(void) { return BLOB_LEN; }
unsigned one_reghook_entry_len(void) { return ENTRY_LEN; }
unsigned one_hook2_len(void) { return BLOB_LEN - 0xc80u; }
unsigned one_threadblob_len(void) { return 2068u; }
const unsigned char *one_reghook_bytes(void) { return g_blob; }

#define MR_VIPATCH_CFG g_vip
#define MR_UNLOCKER_CFG g_unl
#define MR_VICETUNER_CFG g_vt
#include "../cave.inc"
#undef stat

/* ---- the cases ---- */
static const uint8_t TAIL16[16] = {0x2b, 0xe4, 0x07, 0x00, 0x01, 0x89, 0xd8, 0x5b,
                                   0x41, 0x5e, 0x5d, 0xc3, 0x31, 0xdb, 0xeb, 0xf5};
static pid_t g_pid = 100;
/* a fresh game process: empty padding, a known libc.prx with its tail free, linked, no other mod, no switch */
static void fresh(void) {
    g_pid++;
    memset(g_pad, 0, sizeof(g_pad));
    memset(g_tail, 0, sizeof(g_tail));
    memcpy(g_tail + (0x115bf0u - 16u - TAIL_LO), TAIL16, 16);
    for (unsigned i = 0; i < sizeof(g_tail); i++) /* libc's own code before its last 16 bytes */
        if (TAIL_LO + i < 0x115bf0u - 16u)
            g_tail[i] = 0xc3;
    g_got = 0x8000a0000ull; /* bound to a system library: linked */
    g_has_libc = g_libc_readable = 1;
    g_flag_eboot = g_flag_libc = 0;
    unlink(g_vip);
    unlink(g_unl);
    unlink(g_vt);
    g_log[0] = 0;
}
static void write_file(const char *p, const char *text) {
    FILE *f = fopen(p, "w");
    if (!f) {
        perror(p);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}
static int overlaps(uint32_t a, uint32_t al, uint32_t b, uint32_t bl) { return a < b + bl && b < a + al; }
/* every eboot piece inside the padding and clear of [va, va+len) */
static void check_clear_of(uint32_t va, uint32_t len, const char *what) {
    for (int k = 0; k < 4; k++) {
        if (!g_cl[k].va)
            continue;
        CHECK(g_cl[k].va >= CL_LO && g_cl[k].va + g_cl[k].len <= CL_HI, "%s inside the padding (%#x)", g_cl[k].name,
              g_cl[k].va);
        CHECK(!overlaps(g_cl[k].va, g_cl[k].len, va, len), "%s at %#x..%#x clear of %s %#x..%#x", g_cl[k].name,
              g_cl[k].va, g_cl[k].va + g_cl[k].len, what, va, va + len);
    }
}
static void check_main_places(void) {
    CHECK(one_cave_reghook(g_pid, BASE) == BASE + 0x8f6a000u, "launch hook at main's 0x8f6a000");
    CHECK(one_cave_hook2(g_pid, BASE) == BASE + 0x8f6ac80u, "hook2 at main's 0x8f6a000 + 0xc80");
    CHECK(one_cave_stubs(g_pid, BASE) == BASE + VA_STUB, "counters at main's VA_STUB");
    CHECK(g_cl[1].va == 0x8f6b000u, "loader at main's 0x8f6b000 (%#x)", g_cl[1].va);
}

/* 1. no other code mod: main's layout - its places, its data addresses, nothing claimed */
static void case_no_mods(void) {
    fresh();
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    CHECK(!g_lay_mods, "main's layout");
    check_main_places();
    CHECK(one_reg_data(g_pid, BASE) == BASE + 0xe7c6000u, "reg_shared at main's 0xe7c6000");
    CHECK(one_alloc_data(g_pid, BASE) == BASE + 0xe7c7000u, "alloc_shared at main's 0xe7c7000");
    one_cave_claim(g_pid, BASE);
    for (unsigned i = 0; i < sizeof(g_pad); i++)
        if (g_pad[i]) {
            CHECK(0, "nothing written into the padding by the claim (+%#x)", i);
            break;
        }
    CHECK(one_cave_thread(g_pid, BASE) == BASE + 0x8f6b000u, "loader place still empty at the world");
    CHECK(strstr(g_log, "libc.prx") == NULL, "libc.prx not even looked at");
}

/* 2. VI-Patch installed: libc.prx's tail - four pieces in order, 64-byte aligned, inside its page; data below VI-Patch */
static void case_vipatch_libc(void) {
    fresh();
    write_file(g_vip, "Weather fix=1\nFOV=1\nCustom radio=1\nGyro aim=0\n");
    if (ONE_60) {
        /* main's layout even beside VI-Patch (its pinned module reads reg_shared at 0xe7c6000); VI-Patch's pieces are
         * still kept free, so its places are taken: refused before any write, where main's layout crashed the game */
        CHECK(one_cave_compute(g_pid, BASE) == 0, "30->60 beside VI-Patch: refused");
        CHECK(!g_lay_mods, "30->60: main's layout even beside VI-Patch");
        CHECK(one_reg_data(g_pid, BASE) == BASE + 0xe7c6000u, "30->60: reg_shared at main's place");
        CHECK(strstr(g_log, "30->60 build keeps main's layout") != NULL, "30->60: the log says why");
        return;
    }
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    CHECK(g_lay_mods, "beside other mods");
    CHECK(g_cl_at == LIBC, "pieces count from libc.prx's base");
    static const int order[4] = {0, 3, 1, 2};
    uint32_t prev_end = 0x115bf0u;
    for (int i = 0; i < 4; i++) {
        const struct cl_piece *p = &g_cl[order[i]];
        CHECK((p->va & 63u) == 0, "%s 64-byte aligned (%#x)", p->name, p->va);
        CHECK(p->va >= prev_end + (i ? 0u : 64u), "%s after the one before (+ a 64-byte gap after libc's code)",
              p->name);
        prev_end = p->va + p->len;
    }
    CHECK(prev_end <= 0x118000u, "all inside libc.prx's last code page (ends %#x)", prev_end);
    CHECK(one_cave_reghook(g_pid, BASE) == LIBC + g_cl[0].va, "the launch hook in libc's tail");
    CHECK(one_reg_data(g_pid, BASE) == BASE + 0xe7c5600u, "reg_shared below VI-Patch's state");
    CHECK(one_alloc_data(g_pid, BASE) == BASE + 0xe7c5b80u, "alloc_shared below VI-Patch's state");
    /* nothing claimed before the game check / the launch hook (one_cave_claim) */
    uint8_t b[2];
    rd(g_pid, LIBC + g_cl[1].va, b, 2);
    CHECK(b[0] == 0 && b[1] == 0, "the loader's place untouched before the claim");
    one_cave_claim(g_pid, BASE);
    CHECK(g_lt_claimed == 3, "both later places claimed");
    uint8_t gap[STUB_LEN];
    rd(g_pid, LIBC + g_cl[2].va, gap, sizeof(gap));
    CHECK(cl_is_claim(gap, sizeof(gap)), "the first counter's place holds the claim");
    rd(g_pid, LIBC + g_cl[2].va + (VA_STUB_PSSR - VA_STUB), gap, sizeof(gap));
    CHECK(cl_is_claim(gap, sizeof(gap)), "the second counter's place holds the claim");
    CHECK(one_cave_thread(g_pid, BASE) == LIBC + g_cl[1].va, "the loader goes on its claimed place");
}

/* 3. the loader's place in libc's tail overwritten after the claim: the loader alone moves to the eboot padding, clear of
 *    VI-Patch's reserved pieces (FOV's 0x8f6a270..0x8f6a39e wrote over main's moved launch hook on a base PS5, 2026-12-03) */
static void case_loader_taken(void) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_vip, "FOV=1\nWeather fix=1\nCustom radio=1\n");
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    one_cave_claim(g_pid, BASE);
    uint8_t junk[8] = {0x55, 0x48, 0x89, 0xe5, 0x90, 0x90, 0x90, 0x90};
    wr(g_pid, LIBC + g_cl[1].va + 64u, junk, sizeof(junk));
    const uintptr_t at2 = one_cave_thread(g_pid, BASE);
    CHECK(at2 >= BASE + CL_LO && at2 < BASE + CL_HI, "the loader in the eboot padding (%#lx)", (unsigned long)at2);
    const uint32_t va = (uint32_t)(at2 - BASE), len = one_threadblob_len();
    for (size_t k = 0; k < MR_NVIPATCH; k++)
        if (!strcmp(MR_VIPATCH[k].feature, "FOV") || !strcmp(MR_VIPATCH[k].feature, "Weather fix") ||
            !strcmp(MR_VIPATCH[k].feature, "Custom radio") || !strcmp(MR_VIPATCH[k].feature, "Gyro aim"))
            CHECK(!overlaps(va, len, MR_VIPATCH[k].va, MR_VIPATCH[k].len), "loader %#x clear of VI-Patch %s %#x", va,
                  MR_VIPATCH[k].feature, MR_VIPATCH[k].va);
    CHECK(strstr(g_log, "no longer empty") != NULL, "the log shows what was found there");
}

/* 4. the loader's place holds our own launch hook's continuation (a page-crossing write spilled, 13.20): still ours */
static void case_own_spill(void) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_vip, "Weather fix=1\n");
    for (unsigned i = 0; i < BLOB_LEN; i++)
        g_blob[i] = (uint8_t)(0x30 + i * 7);
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    one_cave_claim(g_pid, BASE);
    const uint32_t off = g_cl[1].va - g_cl[0].va;
    CHECK(off < BLOB_LEN, "the loader starts inside the whole blob's length (off %#x)", off);
    wr(g_pid, LIBC + g_cl[1].va, g_blob + off, BLOB_LEN - off < 64 ? BLOB_LEN - off : 64);
    CHECK(one_cave_thread(g_pid, BASE) == LIBC + g_cl[1].va, "our own bytes: the place is still ours");
}

/* 5. libc's tail in use / another libc build / no libc.prx: the eboot padding, every VI-Patch piece switched on (and the
 *    ones its menu can switch on live) kept free */
static void case_tail_unusable(int how) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_vip, "Weather fix=1\nFOV=1\n");
    if (how == 0)
        g_tail[0x116000u - TAIL_LO] = 0xcc;
    else if (how == 1)
        g_tail[0x115bf0u - 16u - TAIL_LO] ^= 0xff;
    else
        g_has_libc = 0;
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room (case %d)", how);
    if (getenv("CAVE_TEST_LOG"))
        printf("--- case %d:\n%s", how, g_log);
    CHECK(g_cl_at == BASE, "the eboot padding (case %d)", how);
    CHECK(g_lay_mods, "data still below VI-Patch's state (case %d)", how);
    static const char *const on[] = {"FOV", "Weather fix", "Gyro aim", "No Bloom", "Ultrawide 21:9"};
    for (size_t k = 0; k < MR_NVIPATCH; k++)
        for (size_t i = 0; i < sizeof(on) / sizeof(on[0]); i++)
            if (!strcmp(MR_VIPATCH[k].feature, on[i]))
                check_clear_of(MR_VIPATCH[k].va, MR_VIPATCH[k].len, MR_VIPATCH[k].feature);
    one_cave_claim(g_pid, BASE);
    CHECK(g_lt_claimed == 0, "nothing claimed in the eboot padding (case %d)", how);
}

/* 5b. a heavy VI-Patch set (a base PS5's, 2026-12-03: First person, Unlock hidden settings, Gyro aim, Custom radio, FOV,
 *     Weather fix) leaves no 2 KB stretch for the module loader in the eboot padding: without libc's tail that is a
 *     refusal before anything is written (no half-installed hook), and with it everything fits */
static void case_heavy_vipatch(void) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_vip, "First person=1\nWeather fix=1\nUnlock hidden settings=1\nFOV=1\nCustom radio=1\nGyro aim=1\n");
    g_has_libc = 0;
    CHECK(one_cave_compute(g_pid, BASE) == 0, "no room in the eboot padding: refused");
    CHECK(strstr(g_log, "NO ROOM") != NULL, "the log says what has no room");
    CHECK(one_cave_reghook(g_pid, BASE) == 0, "no launch hook place handed out");
    fresh();
    write_file(g_vip, "First person=1\nWeather fix=1\nUnlock hidden settings=1\nFOV=1\nCustom radio=1\nGyro aim=1\n");
    CHECK(one_cave_compute(g_pid, BASE) == 1 && g_cl_at == LIBC, "with libc.prx's tail: room");
}

/* 6. (review item 4) libc.prx loaded but its code not readable: linked = the eboot padding, not "NO ROOM"; not linked
 *    yet = ask again */
static void case_libc_unreadable(void) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_unl, "fps=40\nrefresh_hz=120\n");
    g_libc_readable = 0;
    g_got = BASE + 0x8f678e0u; /* still the lazy stub in the eboot: not linked */
    CHECK(one_cave_compute(g_pid, BASE) == 0, "not linked yet: asked again later");
    g_got = 0x8000a0000ull;
    CHECK(one_cave_compute(g_pid, BASE) == 1, "linked: room in the eboot padding");
    CHECK(g_cl_at == BASE, "the eboot padding");
    CHECK(strstr(g_log, "cannot be read: the eboot padding") != NULL, "the log says why");
    CHECK(strstr(g_log, "NO ROOM") == NULL, "not refused");
}

/* 7. GTAVI Unlock FPS (120 Hz hook, fg=1) and the eboot test switch: its pieces kept free, data below VI-Patch */
static void case_unlocker_eboot(void) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_unl, "fps=40\nrefresh_hz=120\nfg=1\n");
    g_flag_eboot = 1;
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    CHECK(g_lay_mods && g_cl_at == BASE, "beside other mods, in the eboot padding (test switch)");
    check_clear_of(MR_UNLOCKER_120, MR_UNLOCKER_120_LEN, "Unlock FPS 120 Hz hook");
    check_clear_of(MR_UNLOCKER_FG, MR_UNLOCKER_FG_LEN, "Unlock FPS frame generation");
    CHECK(one_reg_data(g_pid, BASE) == BASE + 0xe7c5600u, "reg_shared below VI-Patch's state");
}

/* 7a. ViceTuner v2 (GTAVI Unlock FPS renamed, its migrated fps.txt still there): its five fixed pieces kept free,
 * the old v1.30 places not; on its own it counts as another mod (libc.prx's tail) */
static void case_vicetuner(void) {
    if (ONE_60)
        return;
    fresh();
    write_file(g_vt, "fps=40\nrefresh_hz=auto\nfg=0\nlfc=1\n");
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    CHECK(g_lay_mods && g_cl_at == LIBC, "ViceTuner alone: beside other mods, libc.prx's tail");
    fresh();
    write_file(g_vt, "fps=40\nrefresh_hz=auto\nfg=1\n");
    write_file(g_unl, "fps=40\nrefresh_hz=120\nfg=1\n");
    g_flag_eboot = 1;
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    CHECK(g_lay_mods && g_cl_at == BASE, "beside other mods, in the eboot padding (test switch)");
    for (size_t k = 0; k < MR_NVICETUNER; k++)
        check_clear_of(MR_VICETUNER[k].va, MR_VICETUNER[k].len, MR_VICETUNER[k].what);
    CHECK(strstr(g_log, "GTAVI Unlock FPS's 120 Hz hook") == NULL, "its migrated fps.txt is not read");
    CHECK(one_reg_data(g_pid, BASE) == BASE + 0xe7c5600u, "reg_shared below VI-Patch's state");
}

/* 7b. a game package with VI-Patch's Weather fix baked in and no settings file: VI-Patch counts as installed */
static void case_baked_vipatch(void) {
    if (ONE_60)
        return;
    fresh();
    for (uint32_t i = 0; i < 506u; i++) /* VI-Patch Weather fix at 0x8f6a400 (cave_layout.h CL_KNOWN) */
        g_pad[0x8f6a400u - 0x8f69300u + i] = (uint8_t)(0x41 + i % 13);
    CHECK(one_cave_compute(g_pid, BASE) == 1, "room");
    CHECK(g_lay_mods && g_cl_at == LIBC, "baked-in VI-Patch: beside other mods, libc.prx's tail");
}

/* 8. the libc test switch without any mod, then a new game process without it: each launch decides afresh */
static void case_switch_then_plain(void) {
    if (ONE_60)
        return;
    fresh();
    g_flag_libc = 1;
    CHECK(one_cave_compute(g_pid, BASE) == 1 && g_cl_at == LIBC, "test switch: libc.prx's tail");
    one_cave_claim(g_pid, BASE);
    CHECK(g_lt_claimed == 3, "claimed");
    fresh();
    CHECK(one_cave_compute(g_pid, BASE) == 1 && !g_lay_mods && g_cl_at == BASE, "the next launch: main's layout");
    CHECK(g_lt_claimed == 0, "nothing claimed in the new game process");
    check_main_places();
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_dir, sizeof(g_dir), "%s/cave_inc_test.XXXXXX", tmp && *tmp ? tmp : ".");
    if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 2;
    }
    snprintf(g_vip, sizeof(g_vip), "%s/vipatch.txt", g_dir);
    snprintf(g_unl, sizeof(g_unl), "%s/fps.txt", g_dir);
    snprintf(g_vt, sizeof(g_vt), "%s/config.txt", g_dir);
    case_no_mods();
    case_vipatch_libc();
    case_loader_taken();
    case_own_spill();
    for (int how = 0; how < 3; how++)
        case_tail_unusable(how);
    case_heavy_vipatch();
    case_libc_unreadable();
    case_unlocker_eboot();
    case_vicetuner();
    case_baked_vipatch();
    case_switch_then_plain();
    unlink(g_vip);
    unlink(g_unl);
    unlink(g_vt);
    rmdir(g_dir);
    if (g_fail) {
        printf("--- the last case's log:\n%s", g_log);
        printf("%d check(s) FAILED (ONE_60=%d)\n", g_fail, ONE_60);
        return 1;
    }
    printf("cave.inc: all checks passed (ONE_60=%d)\n", ONE_60);
    return 0;
}
