/* cave.inc (included by ps5fg.c after patches.inc) - where frame generation's code goes in the game's text padding at
 * this launch (v0.6, 2026-12-01; the rules are cave_layout.h's). Three pieces: m2inj's reghook blob (usually 0x8f6a000),
 * m3b3c's threadblob (usually 0x8f6b000) and the two world-wait counting stubs (usually 0x8f6af80). Decided once a
 * game process, when m2inj is about to hook it - after the built-in and the players' XML patches are written - so our
 * code goes around everything already there. Before v0.6 any byte in 0x8f6a000..0x8f6c000 made frame generation
 * refuse ("code cave NOT EMPTY"): game packages with VI-Patch fixes baked in (Blossy's 13.60 Pro: the Weather fix at
 * 0x8f6a400) could not use it at all. */
#include "cave_layout.h"
#include "mod_reserve.h"
#include <strings.h>

unsigned one_reghook_len(void);    /* part_m2inj.c */
unsigned one_reghook_entry_len(void); /* part_m2inj.c: the registration hook, the blob's first part */
unsigned one_hook2_len(void);      /* part_m2inj.c: the second allocator's hook, its second part */
unsigned one_threadblob_len(void); /* part_m3b3c.c */
#define CL_STUBS_LEN (VA_STUB_PSSR - VA_STUB + STUB_LEN) /* both stubs, one after the other */

static int g_cl_pid = -1, g_cl_ok = 0;
static uint8_t g_cl_pad = 0; /* the padding byte of this game process (cl_pad_byte) */
static struct cl_piece g_cl[4];

/* the pieces other mods claim by their settings (mod_reserve.h), appended to extra; returns the new count */
static int one_mod_reserve(struct cl_range *extra, int ne) {
    FILE *f = fopen(MR_VIPATCH_CFG, "r");
    if (f) {
        static char on[64][48];
        int non = 0;
        char line[160];
        while (fgets(line, sizeof(line), f) && non < 64) {
            char *eq = strchr(line, '=');
            if (!eq || line[0] == '#')
                continue;
            *eq = 0;
            if (atoi(eq + 1) != 0)
                snprintf(on[non++], sizeof(on[0]), "%s", line);
        }
        fclose(f);
        for (size_t k = 0; k < MR_NVIPATCH && ne < CL_MAX_EXTRA; k++) {
            int want = 0;
            for (int i = 0; i < non && !want; i++)
                want = !strcasecmp(on[i], MR_VIPATCH[k].feature);
            for (size_t i = 0; i < sizeof(MR_VIPATCH_LIVE) / sizeof(MR_VIPATCH_LIVE[0]) && !want; i++)
                want = !strcmp(MR_VIPATCH_LIVE[i], MR_VIPATCH[k].feature);
            if (want) {
                extra[ne].va = MR_VIPATCH[k].va, extra[ne].len = MR_VIPATCH[k].len, ne++;
                out("code area: kept free for VI-Patch's %s: %#x..%#x\n", MR_VIPATCH[k].feature, MR_VIPATCH[k].va,
                    MR_VIPATCH[k].va + MR_VIPATCH[k].len);
            }
        }
    }
    f = fopen(MR_UNLOCKER_CFG, "r");
    if (f) {
        char line[160];
        int hz60 = 0, fg = 0;
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, "refresh_hz=", 11))
                hz60 = atoi(line + 11) == 60;
            else if (!strncmp(line, "fg_probe=", 9))
                fg = atoi(line + 9) != 0;
        }
        fclose(f);
        if (!hz60 && ne < CL_MAX_EXTRA) {
            extra[ne].va = MR_UNLOCKER_120, extra[ne].len = MR_UNLOCKER_120_LEN, ne++;
            out("code area: kept free for GTAVI Unlock FPS's 120 Hz hook (refresh_hz is not 60)\n");
        }
        if (fg && ne < CL_MAX_EXTRA) {
            extra[ne].va = MR_UNLOCKER_FG, extra[ne].len = MR_UNLOCKER_FG_LEN, ne++;
            out("code area: kept free for GTAVI Unlock FPS's frame generation (fg_probe=1)\n");
        }
    }
    return ne;
}

/* 1 = every piece has a place in this game process (computed once a pid); 0 = no room, or the code is not readable
 * yet (then not remembered: asked again at the next try) */
static int one_cave_compute(pid_t pid, uintptr_t base) {
    if (g_cl_pid == (int)pid)
        return g_cl_ok;
    static uint8_t area[CL_HI - CL_LO];
    if (rd(pid, base + CL_LO, area, sizeof(area)) != 0)
        return 0;
    g_cl_pid = (int)pid;
    static struct cl_range extra[CL_MAX_EXTRA];
    const char *who[CL_NKNOWN];
    const uint8_t pad = cl_pad_byte(area);
    g_cl_pad = pad;
    const int nk = cl_known_present(area, pad, extra, (int)CL_NKNOWN, who);
    int ne = nk;
    {
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        const int nx = up_written_ranges(va, len, CL_MAX_EXTRA - ne);
        for (int i = 0; i < nx; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
    }
    ne = one_mod_reserve(extra, ne);
    /* test switch /data/ps5-fg-test-cavemove: the launch hook's usual place counts as taken, so it moves as it does
     * around a baked-in mod - the moved hook can be tried on a console without one */
    {
        struct stat st;
        if (stat("/data/ps5-fg-test-cavemove", &st) == 0 && ne < CL_MAX_EXTRA) {
            extra[ne].va = 0x8f6a000u, extra[ne].len = 0x40u, ne++;
            out("code area: TEST /data/ps5-fg-test-cavemove - the launch hook's usual place counts as taken\n");
        }
    }
    /* the launch hook is placed as two pieces (its registration hook and, last and optional, the second allocator's
     * hook): together they need 3.9 KB in one stretch, apart they fit around VI-Patch's code */
    g_cl[0] = (struct cl_piece){"the launch hook (m2inj)", 0x8f6a000u, one_reghook_entry_len(), 0};
    g_cl[1] = (struct cl_piece){"the module loader (m3b3c)", 0x8f6b000u, one_threadblob_len(), 0};
    g_cl[2] = (struct cl_piece){"the world-wait counters", VA_STUB, CL_STUBS_LEN, 0};
    g_cl[3] = (struct cl_piece){"the second allocator's hook (m2inj hook2)", 0x8f6ac80u, one_hook2_len(), 0};
    /* what already uses the padding: the used runs as fwprobe reports them, named when they are a known VI-Patch piece */
    uint32_t used = 0;
    for (uint32_t i = 0; i < sizeof(area); i++)
        used += area[i] != pad;
    if (used) {
        out("code area: %u bytes of the game's code padding are already in use (other patches)\n", used);
        for (int k = 0; k < nk; k++)
            out("  %#x..%#x = %s\n", extra[k].va, extra[k].va + extra[k].len, who[k]);
    }
    const int bad = cl_place(area, pad, extra, ne, g_cl, 4);
    if (bad == 3) {
        /* optional: it only logs the game's big allocation, and on a PS5 Pro at 13.00 places the module region early;
         * without it the module region is taken late (the SetFlip hook), as on every base PS5 */
        g_cl[3].va = 0;
        out("code area: no room for the second allocator's hook (%u bytes): left out - the module region is placed late\n",
            g_cl[3].len);
    } else if (bad >= 0) {
        out("code area: NO ROOM for frame generation's %s (%u bytes) between the other patches in the game's code "
            "padding. Turn one of them off (your XML patches page, or the mod that added it) and launch again.\n",
            g_cl[bad].name, g_cl[bad].len);
        g_cl_ok = 0;
        return 0;
    }
    for (int k = 0; k < 4; k++)
        if (g_cl[k].va && (g_cl[k].va != g_cl[k].pref || used))
            out("code area: %s at %#x..%#x%s\n", g_cl[k].name, g_cl[k].va, g_cl[k].va + g_cl[k].len,
                g_cl[k].va == g_cl[k].pref ? " (its usual place)" : " (moved: its usual place is taken)");
    g_cl_ok = 1;
    return 1;
}

/* part_m2inj.c (M2INJ_HOOK2_AT): the second allocator's hook, 0 = left out */
uintptr_t one_cave_hook2(int pid, uintptr_t base);
uintptr_t one_cave_hook2(int pid, uintptr_t base) {
    return one_cave_compute((pid_t)pid, base) && g_cl[3].va ? base + g_cl[3].va : 0;
}
/* part_m2inj.c / part_m3b3c.c (M2INJ_CAVE / M3B3C_CAVE): the runtime address, 0 = no room */
uintptr_t one_cave_reghook(int pid, uintptr_t base);
uintptr_t one_cave_reghook(int pid, uintptr_t base) {
    return one_cave_compute((pid_t)pid, base) ? base + g_cl[0].va : 0;
}
uintptr_t one_cave_thread(int pid, uintptr_t base);
uintptr_t one_cave_thread(int pid, uintptr_t base) {
    if (!one_cave_compute((pid_t)pid, base))
        return 0;
    /* written only now, at the world: make sure nothing landed there since the launch hook (still padding) */
    static uint8_t now[0x1000];
    const uint32_t n = g_cl[1].len < sizeof(now) ? g_cl[1].len : (uint32_t)sizeof(now);
    if (rd((pid_t)pid, base + g_cl[1].va, now, n) != 0)
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (now[i] != g_cl_pad) {
            out("code area: the module loader's place %#x is no longer empty (written since the launch hook)\n",
                g_cl[1].va);
            return 0;
        }
    return base + g_cl[1].va;
}
/* the world-wait counters (ps5fg.c wait_for_world): the first stub; the second follows at VA_STUB_PSSR - VA_STUB */
static uintptr_t one_cave_stubs(pid_t pid, uintptr_t base) {
    return one_cave_compute(pid, base) ? base + g_cl[2].va : 0;
}
