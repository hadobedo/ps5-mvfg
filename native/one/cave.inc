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
const unsigned char *one_reghook_bytes(void); /* part_m2inj.c */
#define CL_STUBS_LEN (VA_STUB_PSSR - VA_STUB + STUB_LEN) /* both stubs, one after the other */

static int g_cl_pid = -1, g_cl_ok = 0;
static uint8_t g_cl_pad = 0; /* the padding byte of this game process (cl_pad_byte) */
static struct cl_piece g_cl[4];
static uintptr_t g_cl_at = 0; /* what g_cl[k].va counts from: the eboot's base, or libc.prx's (one_cave_libc) */
/* the Graphics settings tab's code (gfxtab.inc, V0.10 TEST 5V): a fifth piece, wanted only with its switch. It is
 * placed after ours and around them, so where ours go never depends on it; no room for it = no tab (g_gt_va 0). Its
 * usual place is clear of our pieces' usual places, of the built-in patches' code and of every VI-Patch piece.
 * GT_LEN / GT_PREF: gfxtab_build.h (the tab's copy and the text lookup's instructions, one piece). It calls the
 * game's code (rel32), so it is always in the eboot padding - also when ours are in libc.prx's tail (one_cave_gt_eboot).
 * g_gt_va counts from the eboot's base. */
#include "gfxtab_build.h"
static uint32_t g_gt_va;

/* v0.7: our code goes into the free end of the game's own libc.prx code page, not the eboot's text padding. The
 * padding after the eboot's .text is where every GTA VI code mod goes (VI-Patch, FPS unlockers, the players' XML
 * patches), each placing its pieces at launch or later in-game; sharing it meant knowing every other mod's layout.
 * The libc.prx bundled with the game ends its code at 0x115bf0, 0x2410 bytes short of its last code page, and no mod
 * uses that. All four pieces are reached through absolute pointers (GOT and vtable slots), so they need not sit near
 * the eboot. Used only when libc.prx is the dumped build (its last 16 code bytes) and the whole tail is still zero;
 * otherwise the eboot padding as before. Test switch /data/ps5-fg/switches/cave-eboot: always the eboot padding. */
#define LT_MOD "libc.prx"
#define LT_TEXT_END 0x115bf0u
#define LT_PAGE_END 0x118000u
#define LT_GOT_RB 0xa3eaa28u /* the eboot's RegisterBuffers2 GOT slot: linked = the game's modules are all loaded */
static const uint8_t LT_TAIL16[16] = {0x2b, 0xe4, 0x07, 0x00, 0x01, 0x89, 0xd8, 0x5b,
                                      0x41, 0x5e, 0x5d, 0xc3, 0x31, 0xdb, 0xeb, 0xf5};
_Static_assert(LT_PAGE_END - LT_TEXT_END >= 0x2400u, "libc tail");
/* The module loader and the world-wait counters are written later than the launch hook (at the world). On a base PS5
 * at 13.60 (a tester's log, 2026-12-02) something wrote into the loader's still-empty place in between (another tool
 * taking the first free bytes after our hooks): "no longer empty", and frame generation did not start. So both places
 * are claimed with ud2 (0f 0b: traps if ever run, and no zero run for another tool to take) as soon as the game check
 * has passed and the launch hook is written (one_cave_claim, m2inj); one_cave_thread and the counters accept that
 * pattern. If the loader's place is overwritten anyway, the loader goes in the eboot padding instead (it is reached
 * through the SetFlip GOT slot, so it can sit anywhere). */
static int g_lt_claimed = 0; /* bit 1: the loader's place, bit 2: the counters' */
static int cl_is_claim(const uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++)
        if (b[i] != ((i & 1) ? 0x0b : 0x0f))
            return 0;
    return 1;
}
static int lt_claim_piece(pid_t pid, const struct cl_piece *p) {
    uint8_t mark[64];
    for (int i = 0; i < 64; i += 2)
        mark[i] = 0x0f, mark[i + 1] = 0x0b;
    int ok = 1;
    for (uint32_t o = 0; ok && o < p->len; o += 64)
        ok = wr(pid, g_cl_at + p->va + o, mark, p->len - o < 64 ? p->len - o : 64) == 0;
    return ok;
}
/* 1 = the game's modules are all loaded (its RegisterBuffers2 GOT slot is bound outside the eboot) */
static int lt_linked(pid_t pid, uintptr_t base) {
    uint64_t got = 0;
    return rd(pid, base + LT_GOT_RB, &got, 8) == 0 && got && !(got >= base && got < base + 0x10000000u);
}
/* 1 = placed in libc's tail; 0 = not yet (modules still loading: ask again); -1 = not usable here (eboot padding) */
static int one_cave_libc(pid_t pid, uintptr_t base) {
    struct stat st;
    if (stat("/data/ps5-fg/switches/cave-eboot", &st) == 0) {
        out("code area: TEST /data/ps5-fg/switches/cave-eboot - frame generation's code goes in the eboot padding\n");
        return -1;
    }
    uint32_t h = 0;
    if (kernel_dynlib_handle(pid, LT_MOD, &h) != 0 || !h) {
        if (!lt_linked(pid, base))
            return 0; /* not linked yet: the game's libc.prx may still come */
        out("code area: the game has no " LT_MOD ": the eboot padding\n");
        return -1;
    }
    const uintptr_t lb = (uintptr_t)kernel_dynlib_mapbase_addr(pid, h);
    static uint8_t tail[16 + (LT_PAGE_END - LT_TEXT_END)];
    if (!lb || rd(pid, lb + LT_TEXT_END - 16, tail, sizeof(tail)) != 0) {
        if (!lt_linked(pid, base))
            return 0; /* still loading: ask again */
        out("code area: " LT_MOD "'s code cannot be read: the eboot padding\n");
        return -1;
    }
    if (memcmp(tail, LT_TAIL16, 16) != 0) {
        out("code area: " LT_MOD " is another build than this payload knows: the eboot padding\n");
        return -1;
    }
    for (uint32_t i = 16; i < sizeof(tail); i++)
        if (tail[i]) {
            out("code area: the end of " LT_MOD "'s code is in use (+%#x): the eboot padding\n",
                LT_TEXT_END + i - 16);
            return -1;
        }
    /* pieces one after the other, 64-byte aligned, after a 64-byte gap */
    g_cl[0] = (struct cl_piece){"the launch hook (m2inj)", 0, one_reghook_entry_len(), 0};
    g_cl[3] = (struct cl_piece){"the second allocator's hook (m2inj hook2)", 0, one_hook2_len(), 0};
    g_cl[1] = (struct cl_piece){"the module loader (m3b3c)", 0, one_threadblob_len(), 0};
    g_cl[2] = (struct cl_piece){"the world-wait counters", 0, CL_STUBS_LEN, 0};
    static const int order[4] = {0, 3, 1, 2};
    uint32_t at = ((LT_TEXT_END + 63u) & ~63u) + 64u;
    for (int i = 0; i < 4; i++) {
        struct cl_piece *p = &g_cl[order[i]];
        p->va = p->pref = at;
        at = (at + p->len + 63u) & ~63u;
    }
    if (at > LT_PAGE_END) {
        out("code area: frame generation's code (%u bytes) does not fit the end of " LT_MOD ": the eboot padding\n",
            at - LT_TEXT_END);
        return -1;
    }
    g_cl_at = lb;
    g_cl_pad = 0;
    out("code area: frame generation's code goes at the end of the game's " LT_MOD " (base %#lx), clear of the eboot "
        "padding other mods use:\n", (unsigned long)lb);
    for (int i = 0; i < 4; i++)
        out("  %s at %s+%#x..%#x\n", g_cl[order[i]].name, LT_MOD, g_cl[order[i]].va, g_cl[order[i]].va + g_cl[order[i]].len);
    return 1;
}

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
            if (atoi(eq + 1) != 0) {
                const size_t n = strnlen(line, sizeof(on[0]) - 1); /* a longer key matches no feature anyway */
                memcpy(on[non], line, n);
                on[non++][n] = 0;
            }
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
    struct stat vst;
    if (stat(MR_VICETUNER_CFG, &vst) == 0) { /* ViceTuner v2: its fixed pieces, whatever its settings say (live) */
        for (size_t k = 0; k < MR_NVICETUNER && ne < CL_MAX_EXTRA; k++) {
            extra[ne].va = MR_VICETUNER[k].va, extra[ne].len = MR_VICETUNER[k].len, ne++;
            out("code area: kept free for ViceTuner's %s: %#x..%#x\n", MR_VICETUNER[k].what, MR_VICETUNER[k].va,
                MR_VICETUNER[k].va + MR_VICETUNER[k].len);
        }
        return ne; /* its old fps.txt is only the settings it migrated from */
    }
    f = fopen(MR_UNLOCKER_CFG, "r");
    if (f) {
        char line[160];
        int hz60 = 0, fg = 0;
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, "refresh_hz=", 11))
                hz60 = atoi(line + 11) == 60;
            else if (!strncmp(line, "fg_probe=", 9)) /* up to v1.31 */
                fg = atoi(line + 9) != 0;
            else if (!strncmp(line, "fg=", 3)) /* v1.32 */
                fg = atoi(line + 3) != 0;
        }
        fclose(f);
        if (!hz60 && ne < CL_MAX_EXTRA) {
            extra[ne].va = MR_UNLOCKER_120, extra[ne].len = MR_UNLOCKER_120_LEN, ne++;
            out("code area: kept free for GTAVI Unlock FPS's 120 Hz hook (refresh_hz is not 60)\n");
        }
        if (fg && ne < CL_MAX_EXTRA) {
            extra[ne].va = MR_UNLOCKER_FG, extra[ne].len = MR_UNLOCKER_FG_LEN, ne++;
            out("code area: kept free for GTAVI Unlock FPS's frame generation (fg=1)\n");
        }
    }
    return ne;
}

/* v0.7, once a game process: which layout this launch uses (m2r/reg_shared.h). Beside other code mods - VI-Patch or
 * ViceTuner / GTAVI Unlock FPS installed (their settings files, or VI-Patch's code already in the padding: a game package with its
 * fixes baked in) - our code goes in libc.prx's tail and our data below VI-Patch's state; otherwise everything stays
 * where main puts it (the eboot padding, reg_shared at 0xe7c6000). The 30->60 build always keeps main's: its pinned
 * module reads reg_shared at 0xe7c6000. Test switch /data/ps5-fg/switches/cave-libc: beside other mods even without one. */
static int g_lay_pid = -1;
static int lay_baked_vipatch(pid_t pid, uintptr_t base) {
    static uint8_t area[CL_HI - CL_LO];
    if (rd(pid, base + CL_LO, area, sizeof(area)) != 0)
        return 0;
    static struct cl_range found[CL_NKNOWN];
    const char *who[CL_NKNOWN];
    return cl_known_present(area, cl_pad_byte(area), found, (int)CL_NKNOWN, who) > 0;
}
static void one_layout(pid_t pid, uintptr_t base) {
    if (g_lay_pid == (int)pid)
        return;
    g_lay_pid = (int)pid;
    struct stat st;
    const int vip = stat(MR_VIPATCH_CFG, &st) == 0 || lay_baked_vipatch(pid, base),
              unl = stat(MR_VICETUNER_CFG, &st) == 0 || stat(MR_UNLOCKER_CFG, &st) == 0;
    const int test = stat("/data/ps5-fg/switches/cave-libc", &st) == 0;
#if ONE_60
    g_lay_mods = 0;
    if (vip || unl)
        out("code area: %s installed, but the 30->60 build keeps main's layout (its module reads our data at "
            "0xe7c6000, VI-Patch's state): use the 40->120 build beside other mods\n",
            vip ? "VI-Patch is" : "ViceTuner / GTAVI Unlock FPS is");
    (void)test;
#else
    g_lay_mods = vip || unl || test;
    if (g_lay_mods)
        out("code area: %s - frame generation keeps clear of other code mods (libc.prx's tail, data below VI-Patch's "
            "state)\n", test && !vip && !unl ? "TEST /data/ps5-fg/switches/cave-libc" : vip && unl ? "VI-Patch and ViceTuner / "
            "GTAVI Unlock FPS installed" : vip ? "VI-Patch installed" : "ViceTuner / GTAVI Unlock FPS installed");
#endif
}

/* ours are in libc.prx's tail: the Graphics settings tab's code in the eboot padding, around everything there and
 * every range other mods keep (as one_cave_compute does there); 0 = no room (no tab) */
static uint32_t one_cave_gt_eboot(pid_t pid, uintptr_t base) {
    static uint8_t area[CL_HI - CL_LO];
    if (rd(pid, base + CL_LO, area, sizeof(area)) != 0)
        return 0;
    const uint8_t pad = cl_pad_byte(area);
    if (pad != g_cl_pad)
        return 0; /* gfxtab.inc checks its place against g_cl_pad (libc's tail: 0) */
    static struct cl_range extra[CL_MAX_EXTRA];
    const char *who[CL_NKNOWN];
    int ne = cl_known_present(area, pad, extra, (int)CL_NKNOWN, who);
    {
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        const int nx = up_written_ranges(va, len, CL_MAX_EXTRA - ne, CL_LO, CL_HI);
        for (int i = 0; i < nx; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
    }
    ne = one_mod_reserve(extra, ne);
    {
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        const int np = up_psp_padding_ranges(va, len, CL_MAX_EXTRA - ne, CL_LO, CL_HI);
        for (int i = 0; i < np; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
    }
    struct cl_piece gt = {"the Graphics settings tab", GT_PREF, GT_LEN, 0};
    return cl_place(area, pad, extra, ne, &gt, 1) < 0 ? gt.va : 0;
}

/* 1 = every piece has a place in this game process (computed once a pid); 0 = no room, or the code is not readable
 * yet (then not remembered: asked again at the next try) */
static int one_cave_compute(pid_t pid, uintptr_t base) {
    if (g_cl_pid == (int)pid)
        return g_cl_ok;
    if (g_cl_pid != -1 && g_cl_pid != (int)pid)
        g_lt_claimed = 0; /* another game process: nothing of ours is claimed there yet */
    one_layout(pid, base);
    const int lt = g_lay_mods ? one_cave_libc(pid, base) : -1;
    if (lt == 0)
        return 0;
    if (lt == 1) {
        g_cl_pid = (int)pid;
        g_cl_ok = 1;
        g_gt_va = one_cave_gt_eboot(pid, base);
        return 1;
    }
    g_cl_at = base;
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
        const int nx = up_written_ranges(va, len, CL_MAX_EXTRA - ne, CL_LO, CL_HI);
        for (int i = 0; i < nx; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
    }
    ne = one_mod_reserve(extra, ne);
    /* test switch /data/ps5-fg/switches/test-cavemove: the launch hook's usual place counts as taken, so it moves as it does
     * around a baked-in mod - the moved hook can be tried on a console without one */
    {
        struct stat st;
        if (stat("/data/ps5-fg/switches/test-cavemove", &st) == 0 && ne < CL_MAX_EXTRA) {
            extra[ne].va = 0x8f6a000u, extra[ne].len = 0x40u, ne++;
            out("code area: TEST /data/ps5-fg/switches/test-cavemove - the launch hook's usual place counts as taken\n");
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
    /* what the PS Patch System may still write into the padding: it writes the entries switched on in its own settings
     * after this, so they are not in the area yet (user_patches.inc, up_psp_padding_ranges). Last in extra[], so that
     * when they leave no room the pieces are placed as before without them. */
    int np = 0;
    {
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        np = up_psp_padding_ranges(va, len, CL_MAX_EXTRA - ne, CL_LO, CL_HI);
        for (int i = 0; i < np; i++)
            extra[ne + i].va = va[i], extra[ne + i].len = len[i];
    }
    if (ne + np >= CL_MAX_EXTRA)
        out("code area: the list of ranges to keep clear is full (%d) - any more are not "
            "(only bytes already there count)\n",
            CL_MAX_EXTRA);
    int bad = cl_place(area, pad, extra, ne + np, g_cl, 4);
    int psp_clear = np > 0;
    if (bad >= 0 && bad != 3 && np) { /* piece 3 is optional: left out below, the PS Patch System's lines kept clear */
        bad = cl_place(area, pad, extra, ne, g_cl, 4);
        psp_clear = 0;
        if (bad < 0 || bad == 3)
            out("code area: no room around the %d code line(s) of the PS Patch System's file in the padding - placed "
                "without keeping clear of them (an entry of it switched on there can crash the game)\n", np);
    }
    if ((bad < 0 || bad == 3) && psp_clear)
        for (int i = 0; i < np; i++)
            out("code area: kept clear for the PS Patch System's file: %#x..%#x\n", extra[ne + i].va,
                extra[ne + i].va + extra[ne + i].len);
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
    g_gt_va = 0;
    {
        const int n2 = ne + (psp_clear ? np : 0);
        struct cl_piece gt = {"the Graphics settings tab", GT_PREF, GT_LEN, 0};
        const int nour = g_cl[3].va ? 4 : 3; /* the second allocator's hook, when it was placed */
        if (n2 + nour <= CL_MAX_EXTRA && cl_place_one_more(area, pad, extra, n2, g_cl, nour, &gt))
            g_gt_va = gt.va;
    }
    return 1;
}

/* part_m2inj.c (M2INJ_HOOK2_AT): the second allocator's hook, 0 = left out */
uintptr_t one_cave_hook2(int pid, uintptr_t base);
uintptr_t one_cave_hook2(int pid, uintptr_t base) {
    return one_cave_compute((pid_t)pid, base) && g_cl[3].va ? g_cl_at + g_cl[3].va : 0;
}
/* part_m2inj.c (M2INJ_CLAIM): the launch hook is written and the game check passed - claim the places of the pieces
 * written later (libc.prx's tail only: the eboot padding keeps main's behaviour, and other mods' later pieces there are
 * kept free by mod_reserve.h) */
void one_cave_claim(int pid, uintptr_t base);
void one_cave_claim(int pid, uintptr_t base) {
    if (!one_cave_compute((pid_t)pid, base) || g_cl_at == base || g_lt_claimed)
        return;
    g_lt_claimed = (lt_claim_piece((pid_t)pid, &g_cl[1]) ? 1 : 0) | (lt_claim_piece((pid_t)pid, &g_cl[2]) ? 2 : 0);
    if (g_lt_claimed != 3)
        out("code area: could not claim %s place in " LT_MOD " at the launch hook (it stays empty)\n",
            !(g_lt_claimed & 1) ? "the module loader's" : "the world-wait counters'");
}
/* part_m2inj.c / part_m3b3c.c (M2INJ_DATA / M3B3C_DATA / M3B3C_REG): our data's runtime addresses in this launch's
 * layout (v0.7, m2r/reg_shared.h) */
uintptr_t one_reg_data(int pid, uintptr_t base);
uintptr_t one_reg_data(int pid, uintptr_t base) {
    one_layout((pid_t)pid, base);
    return base + VA_REG_DATA;
}
uintptr_t one_alloc_data(int pid, uintptr_t base);
uintptr_t one_alloc_data(int pid, uintptr_t base) {
    one_layout((pid_t)pid, base);
    return base + VA_ALLOC_DATA;
}
/* part_m2inj.c / part_m3b3c.c (M2INJ_CAVE / M3B3C_CAVE): the runtime address, 0 = no room */
uintptr_t one_cave_reghook(int pid, uintptr_t base);
uintptr_t one_cave_reghook(int pid, uintptr_t base) {
    return one_cave_compute((pid_t)pid, base) ? g_cl_at + g_cl[0].va : 0;
}
/* the module loader alone in the eboot padding, around everything there now (one_cave_thread's fallback) */
static uintptr_t one_cave_eboot_loader(pid_t pid, uintptr_t base) {
    static uint8_t area[CL_HI - CL_LO];
    if (rd(pid, base + CL_LO, area, sizeof(area)) != 0)
        return 0;
    static struct cl_range extra[CL_MAX_EXTRA];
    const char *who[CL_NKNOWN];
    const uint8_t pad = cl_pad_byte(area);
    int ne = cl_known_present(area, pad, extra, (int)CL_NKNOWN, who);
    {
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        const int nx = up_written_ranges(va, len, CL_MAX_EXTRA - ne, CL_LO, CL_HI);
        for (int i = 0; i < nx; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
    }
    ne = one_mod_reserve(extra, ne);
    { /* the PS Patch System's padding lines too (one_cave_compute) */
        static uint32_t va[CL_MAX_EXTRA], len[CL_MAX_EXTRA];
        const int np = up_psp_padding_ranges(va, len, CL_MAX_EXTRA - ne, CL_LO, CL_HI);
        for (int i = 0; i < np; i++)
            extra[ne].va = va[i], extra[ne].len = len[i], ne++;
    }
    struct cl_piece p = {"the module loader (m3b3c)", 0x8f6b000u, one_threadblob_len(), 0};
    if (cl_place(area, pad, extra, ne, &p, 1) >= 0 || !p.va) {
        out("code area: no room for the module loader (%u bytes) in the eboot padding either\n", p.len);
        return 0;
    }
    out("code area: the module loader goes in the eboot padding instead, at %#x..%#x\n", p.va, p.va + p.len);
    return base + p.va;
}
uintptr_t one_cave_thread(int pid, uintptr_t base);
uintptr_t one_cave_thread(int pid, uintptr_t base) {
    if (!one_cave_compute((pid_t)pid, base))
        return 0;
    /* written only now, at the world: make sure nothing landed there since the launch hook (still padding, or still
     * our claim in libc's tail) */
    const int libc = g_cl_at != base;
    static uint8_t now[0x1000];
    const uint32_t n = g_cl[1].len < sizeof(now) ? g_cl[1].len : (uint32_t)sizeof(now);
    if (rd((pid_t)pid, g_cl_at + g_cl[1].va, now, n) != 0)
        return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t want = libc && (g_lt_claimed & 1) ? ((i & 1) ? 0x0b : 0x0f) : g_cl_pad;
        if (now[i] == want)
            continue;
        out("code area: the module loader's place %#x is no longer empty (written since the launch hook: at +%#x", g_cl[1].va,
            i);
        for (uint32_t k = i; k < n && k < i + 16; k++)
            out(" %02x", now[k]);
        out(")\n");
        /* our own launch hook's bytes, carried on from its place before the loader's (the blob in one piece from
         * there): a page-crossing write that spilled (a base PS5 at 13.20). The place is still ours: used. */
        {
            const uint32_t off = g_cl[1].va - g_cl[0].va, bl = one_reghook_len();
            const unsigned char *b = one_reghook_bytes();
            uint32_t k = 0, same = 0;
            if (g_cl[1].va > g_cl[0].va && off < bl) {
                for (; k < n; k++) {
                    const uint8_t want_b = off + k < bl ? b[off + k] : 0;
                    if (now[k] == want_b || (libc && (g_lt_claimed & 1) && now[k] == ((k & 1) ? 0x0b : 0x0f)))
                        same++;
                    else if (off + k < bl)
                        break; /* (the 8-byte placeholder patched to the data address differs: rare, refused) */
                }
            }
            if (k == n && same == n) {
                out("code area: those are our own launch hook's bytes (a write that crossed into the next page "
                    "carried on): the place is still ours - used\n");
                return g_cl_at + g_cl[1].va;
            }
        }
        return libc ? one_cave_eboot_loader((pid_t)pid, base) : 0;
    }
    return g_cl_at + g_cl[1].va;
}
/* the world-wait counters (ps5fg.c wait_for_world): the first stub; the second follows at VA_STUB_PSSR - VA_STUB */
static uintptr_t one_cave_stubs(pid_t pid, uintptr_t base) {
    return one_cave_compute(pid, base) ? g_cl_at + g_cl[2].va : 0;
}
