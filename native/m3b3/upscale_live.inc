/* upscale_live.inc (included by mvview.inc) - the render resolution and the output (1440p / 4K), changed while the
 * game runs, through the game's own device reset (2026-12, AI-assisted). The game's TAA upscales the lower render to
 * the output. The game always launches as shipped (render and post chain 2560x1440); no game code is patched.
 *
 * What the game does (offline, from the game's code; addresses at the usual base):
 *  - The size setup 0x64fe0a0 -> 0x2afc120 -> the fallback upscaler's slot 10 (0x62eadc0: the scales +0x90 render and
 *    +0x94 post chain, 2/3 and 2/3 as shipped), slot 11 -> 0xd6fabb0 (render size), slot 12 -> 0xd6ff360 (post-chain
 *    size). It runs at boot and from the listener 0x64fe220 of the game's DEVICE-RESET table.
 *  - That table is fired only by 0x852fa50 on the game's render thread, at a safe point of its own, when the byte
 *    0xe3bdd40 (reset pending) is 1: it waits for the GPU, takes its lock, needs its use count at 0, sets 0xe3bdd41
 *    while the listeners run, then clears both bytes. Not possible right now: it tries again the next frame.
 *  - The game sets 0xe3bdd40 = 1 itself (only when 0xe38418c == 1, the renderer is up) from its settings path, e.g.
 *    when HDR changes. The listeners re-run the size setup, re-initialise the upscaler from the new sizes (TAA, or its
 *    upscaling TAA when render != output; the jitter phases; its images) and re-create the render-size targets.
 *  - Slot 10 also runs on every size QUERY: ~120 places call 0x2afc120 through the pointer 0xb3d2150 with their
 *    outputs in locals (~22 calls a second), not only the size setup.
 *
 * What this file does:
 *  0. The Upscaler switch (/data/ps5-fg-upscaler-taa, the menu's Upscaling > Upscaler): without it (OFF, the default)
 *     the slot-10 hook is not in the game and the game's upscaler runs exactly as shipped; bring-up only checks that
 *     it could go in. Every launch starts native, as main (ul_start_native: the four switches below are cleared, so
 *     nothing is remembered across launches); GAME TAA then puts the hook in live, until the game closes. OFF live: first back to the launch render and output through
 *     the game's reset (when a lower one runs), then the game's own slot-10 pointer back. A reset that does not take the
 *     launch render: tried again (3 at once, then one every 5 s for a minute); after that the hook stays in, passing
 *     the render the images were made with, until a later reset of the game's own takes the launch render (then the
 *     hook goes out) or the next launch.
 *  1. Slot 10 hooked in the vtable (the same RELRO write as mvview's slot 13), only on the fallback upscaler: the
 *     original runs first, then the APPLIED mode, if any, lowers the render scale +0x90 and, for 4K output, sets the
 *     post-chain scale +0x94 = 1.0 (3840x2160; the game stores 2/3 = 2560x1440). Never a render scale above the one
 *     the game launched with: targets made once at boot are that size. Every post-chain-size target is either re-made
 *     by a reset listener (0x64b0940: the upscaler, 0x3fcfed0, the 1/8-size pair 0x38691a0; 0x64fdeb0 -> 0x4236b30;
 *     0x645c840 -> 0x386a0e0) or re-made when its size differs (0x62c5200, 0x62c5990, 0x62e6c60).
 *  2. The mode from the menu's switches (/data/ps5-fg-render-1080, /data/ps5-fg-render-720; neither: as launched;
 *     /data/ps5-fg-output-4k: 4K output, with GAME TAA only):
 *       1080 = render 1/2 (1920x1080 at the 3840-wide display), 720 = render 1/3 (1280x720). At 4K output the
 *       render is 1080 or 720 (1440 into 4K is not offered).
 *     A new mode becomes the applied one only inside the game's reset (0xe3bdd41 == 1): queries before that keep the
 *     sizes the current images were made with, and inside the reset the size setup, the upscaler and the re-created
 *     targets all see the new mode together.
 *  3. When the wanted mode differs from the applied one (a menu change), the
 *     worker sets 0xe3bdd40 = 1 - exactly what the game's own setter 0x852f9a0 does - only when the renderer is up, no
 *     reset is pending or running and the fallback upscaler is the active one. The game's render thread does the rest.
 *     For one mode: 3 requests one after another, then one every 5 s, 15 in all (a reset that ran without calling slot
 *     10 inside it did not take the mode: the log says so). The menu shows the sizes running now and "switching"
 *     while a mode waits (ul_menu_state).
 *  4. The apply hook (mvview.inc) compares the upscaler's sizes +0x44..+0x50 before each call: a change is a camera
 *     cut for frame generation (no frame generated across it), and the worker logs the sizes. */

#define UL_SLOT10 (MV_VT_FALLBACK + 10ull * 8ull)
#define UL_SLOT10_ORIG (GAME_BASE + 0x62eadc0ull)
#define UL_RESET_PENDING (GAME_BASE + 0xe3bdd40ull) /* byte: the game's device-reset request */
#define UL_IN_RESET (GAME_BASE + 0xe3bdd41ull)      /* byte: 1 while 0x852fa50 runs a reset */
#define UL_RENDERER_UP (GAME_BASE + 0xe38418cull)   /* byte: the game requests a reset only when this is 1 */
#define UL_KIND_NOW (GAME_BASE + 0xb3d2158ull)      /* the active upscaler's kind (6 = the fallback) */
#define UL_G_RENDER (GAME_BASE + 0xd6fabb0ull)      /* render w, h */
#define UL_G_POST (GAME_BASE + 0xd6ff360ull)        /* post-chain (upscaler output) w, h */
#define UL_FLAG_TAA "/data/ps5-fg-upscaler-taa" /* the Upscaler row: GAME TAA (none: OFF) */
#define UL_FLAG_1080 "/data/ps5-fg-render-1080"
#define UL_FLAG_720 "/data/ps5-fg-render-720"
/* 4K output with GAME TAA, switched through the game's reset like the render (point 1 above) */
#define UL_FLAG_OUT4K "/data/ps5-fg-output-4k"
#define UL_FLAG_KEEP "/data/ps5-fg-upscale-keep" /* the menu's Keep after restart: no ul_start_native clearing */
#define UL_POST_1440 0x3f2aaaabu /* 2/3: the game's own post-chain scale */
#define UL_POST_4K 0x3f800000u   /* 1.0 */
#define UL_LOG "/data/ps5-framegen-logs/ps5-worker.txt"
#define UL_MAX_TRIES 3   /* requests for one mode, one after another */
#define UL_SLOW_TRIES 12 /* then one every UL_SLOW_NS (a minute), before giving up */
#define UL_SLOW_NS 5000000000ull

enum
{
    UL_KEEP = 0, /* as the game launched */
    UL_1080 = 1,
    UL_720 = 2
};
/* a mode: the render (bits 0-3, UL_KEEP / UL_1080 / UL_720) | UL_OUT4K (4K output). At 4K the render is at
 * most 1080 (UL_KEEP there means 1080): 1440 into 4K was never run (memory) and is not offered. */
#define UL_OUT4K 0x10u
#define UL_SETTLE_NS 1500000000ull /* test build: a menu pick stands this long before its reset */
#define UL_LOOP_NS 4000000000ull   /* test build: the reset / size loop period */
#define UL_DETOUR_NS 1500000000ull /* test build: how long the launch render runs on the way out of 4K */
static const char *const UL_NAMES[6] = {"as launched",        "1080 (render 1/2)",        "720 (render 1/3)",
                                        "4K output, 1080 in", "4K output, 1080 (render 1/2)", "4K output, 720 (render 1/3)"};
static inline const char *ul_name(uint32_t m)
{
    const uint32_t r = m & 0xfu;
    return r < 3u ? UL_NAMES[r + ((m & UL_OUT4K) ? 3u : 0u)] : "?";
}
static const uint32_t UL_RENDER_BITS[3] = {0, 0x3f000000u, 0x3eaaaaabu}; /* 1/2, 1/3 */

static volatile bool g_ul_ready = false; /* checked at bring-up: the hook can go in (the fallback upscaler, sane scales) */
static volatile bool g_ul_on = false;    /* the slot-10 hook is in */
static volatile bool g_ul_stuck = false; /* OFF picked, the launch render did not come back: in until the next launch */
static bool g_ul_removing = false;       /* OFF picked: back to the launch render, then the hook out */
static uint32_t g_ul_boot_s90 = 0;     /* +0x90 when the hook went in (positive floats compare as their bits) */
static uint32_t g_ul_boot_rh = 0;      /* the render height then (+0x48): the menu offers it and below */
static uint32_t g_ul_boot_s94 = 0;     /* +0x94 then: the live 4K output needs the game's own 2/3 */
static volatile bool g_ul_out_ok = false; /* the Output row can switch (the game launched at its own 1440p) */
static uint64_t g_ul_orig10 = 0;
static volatile uint32_t g_ul_mode = UL_KEEP;    /* wanted: the worker writes, the hook reads */
static volatile uint32_t g_ul_applied = UL_KEEP; /* the mode the current images were made with (latched in a reset) */
static volatile uint64_t g_ul_s10_calls = 0;       /* slot 10 calls since the hook went in (queries + size setups) */
static volatile uint64_t g_ul_s10_reset_calls = 0; /* of those, calls while the game's reset runs */
static uint64_t g_ul_req_s10 = 0; /* g_ul_s10_reset_calls when the last reset was requested */
static volatile uint64_t g_ul_latches = 0;         /* new modes taken over inside a reset */
static volatile uint32_t g_ul_s10_last[3] = {};    /* the last call in a reset: mode, +0x90 bits, +0x94 bits */
static uint64_t g_ul_resets_req = 0, g_ul_req_tsc = 0;
static bool g_ul_req_open = false;
static volatile int g_ul_tries = 0; /* requests for the wanted mode (the menu reads it: ul_menu_state) */
static uint64_t g_ul_next_try = 0;   /* tsc: the next slow request */
static volatile uint64_t g_ul_size_cuts = 0;

/* written by the apply hook (render thread) when the sizes change, read by the worker (a sequence lock) */
struct ul_sizes
{
    uint32_t rw, rh, pw, ph; /* +0x44/+0x48, +0x4c/+0x50 */
    uint32_t tw, th;         /* returned[+0]'s descriptor */
    uint32_t s90, s94;       /* the scales */
    uint64_t call;           /* apply call number */
};
static volatile uint64_t g_ul_seq = 0, g_ul_changes = 0;
static ul_sizes g_ul_cur = {};
static uint32_t g_ul_seen[4] = {}; /* +0x44..+0x50 as last seen by the hook */
static uint32_t g_ul_ret_seen[2] = {};
static uint64_t g_ul_logged = 0;

static inline uint32_t ul_ld32(uint64_t p, uint64_t off)
{
    return mv_plausible(p) ? *(const volatile uint32_t *)(uintptr_t)(p + off) : 0u;
}

/* in place of slot 10 (void f(this); the original takes no other argument and returns nothing) */
/* game resets that have run: the game remakes its images in one, so the UI layer the masks read may have moved */
static volatile uint32_t g_ul_resets_done = 0;

static void ul_slot10_hook(uint64_t self)
{
    ((void (*)(uint64_t))g_ul_orig10)(self);
    const bool in_reset = *(volatile uint8_t *)(uintptr_t)UL_IN_RESET == 1;
    if (in_reset)
    {
        const uint32_t want = __atomic_load_n(&g_ul_mode, __ATOMIC_ACQUIRE);
        if (want != g_ul_applied)
        {
            g_ul_applied = want;
            __atomic_add_fetch(&g_ul_latches, 1u, __ATOMIC_RELEASE);
        }
    }
    const uint32_t m = g_ul_applied;
    const bool out4k = (m & UL_OUT4K) != 0 && g_ul_out_ok;
    uint32_t r = m & 0xfu;
    if (out4k && r == UL_KEEP)
        r = UL_1080; /* 4K: at most 1080 in */
    if (r != UL_KEEP && r <= UL_720 && mv_plausible(self) && UL_RENDER_BITS[r] <= g_ul_boot_s90)
        *(volatile uint32_t *)(uintptr_t)(self + 0x90) = UL_RENDER_BITS[r];
    if (out4k && mv_plausible(self)) /* the original stored the game's own 2/3: the post chain at the display's 3840 */
        *(volatile uint32_t *)(uintptr_t)(self + 0x94) = UL_POST_4K;
    if (in_reset)
    {
        g_ul_s10_last[0] = m;
        g_ul_s10_last[1] = ul_ld32(self, 0x90);
        g_ul_s10_last[2] = ul_ld32(self, 0x94);
        __atomic_add_fetch(&g_ul_s10_reset_calls, 1u, __ATOMIC_RELEASE);
    }
    __atomic_add_fetch(&g_ul_s10_calls, 1u, __ATOMIC_RELEASE);
}

/* the apply hook, before the original call: true when the render / post size changed since the last frame (a reset
 * re-created the images) - not on the first frame seen */
static bool ul_apply_before(uint64_t b)
{
    if (!g_ul_ready || b != MV_OBJ_FALLBACK || !mv_plausible(b))
        return false;
    const uint32_t s[4] = {ul_ld32(b, 0x44), ul_ld32(b, 0x48), ul_ld32(b, 0x4c), ul_ld32(b, 0x50)};
    if (s[0] == g_ul_seen[0] && s[1] == g_ul_seen[1] && s[2] == g_ul_seen[2] && s[3] == g_ul_seen[3])
        return false;
    const bool resized = (g_ul_seen[0] | g_ul_seen[2]) != 0;
    memcpy(g_ul_seen, s, sizeof(s));
    g_ul_ret_seen[0] = g_ul_ret_seen[1] = ~0u; /* publish after the call, with the returned size */
    g_ul_size_cuts += resized;
    return resized;
}

/* after the original call: publish when the sizes or the returned image's size changed */
static void ul_apply_after(uint64_t a, uint64_t b)
{
    if (!g_ul_ready || b != MV_OBJ_FALLBACK || !mv_plausible(a) || !mv_plausible(b))
        return;
    const uint64_t obj = *(const volatile uint64_t *)(uintptr_t)a; /* returned[+0] */
    const uint64_t desc = mv_ld(mv_ld(mv_ld(obj, 8), 0x28), 0x18);
    uint32_t tw = 0, th = 0;
    if (mv_plausible(desc))
    {
        const uint64_t w0 = mv_ld(desc, 0), w1 = mv_ld(desc, 8);
        mv_desc_size((uint32_t)(w0 >> 32), (uint32_t)w1, &tw, &th);
    }
    if (tw == g_ul_ret_seen[0] && th == g_ul_ret_seen[1])
        return;
    g_ul_ret_seen[0] = tw;
    g_ul_ret_seen[1] = th;
    const uint64_t q = g_ul_seq;
    __atomic_store_n(&g_ul_seq, q + 1, __ATOMIC_RELEASE);
    g_ul_cur.rw = g_ul_seen[0];
    g_ul_cur.rh = g_ul_seen[1];
    g_ul_cur.pw = g_ul_seen[2];
    g_ul_cur.ph = g_ul_seen[3];
    g_ul_cur.tw = tw;
    g_ul_cur.th = th;
    g_ul_cur.s90 = ul_ld32(b, 0x90);
    g_ul_cur.s94 = ul_ld32(b, 0x94);
    g_ul_cur.call = g_mv_calls;
    __atomic_store_n(&g_ul_seq, q + 2, __ATOMIC_RELEASE);
    __atomic_add_fetch(&g_ul_changes, 1u, __ATOMIC_RELEASE);
}

/* the wanted mode from the switches (the worker's switch cache) */
static uint32_t ul_switch_mode(void)
{
    uint32_t r = sw_on(UL_FLAG_720) ? UL_720 : sw_on(UL_FLAG_1080) ? UL_1080 : UL_KEEP;
    const bool out4k = g_ul_out_ok && sw_on(UL_FLAG_OUT4K);
    if (out4k && r == UL_KEEP)
        r = UL_1080; /* 4K: 1080 in either way - one mode for the same images (no reset for nothing) */
    return r | (out4k ? UL_OUT4K : 0u);
}

/* slot 10 <- ptr, over the pointer expected there (the RELRO page lifted for the store); false: not written */
static bool ul_vt_write(uint64_t expect, uint64_t ptr)
{
    if (*(volatile uint64_t *)(uintptr_t)UL_SLOT10 != expect)
    {
        flog(UL_LOG, "upscale: slot 10 holds %#llx, not %#llx: left as it is\n",
             (unsigned long long)*(volatile uint64_t *)(uintptr_t)UL_SLOT10, (unsigned long long)expect);
        return false;
    }
    const uint64_t page = UL_SLOT10 & ~0x3fffull;
    if (mprotect((void *)(uintptr_t)page, 0x4000, 0x3) != 0)
    {
        flog(UL_LOG, "upscale: mprotect refused the vtable page: slot 10 left as it is\n");
        return false;
    }
    *(volatile uint64_t *)(uintptr_t)UL_SLOT10 = ptr;
    const int back = mprotect((void *)(uintptr_t)page, 0x4000, 0x1);
    if (back != 0)
        flog(UL_LOG, "upscale: the vtable page back to read-only: rc %d\n", back);
    return true;
}

/* GAME TAA: the hook in, the mode from the switches (the images were made with the launch render: g_ul_applied is
 * UL_KEEP whenever the hook is out) */
static void ul_hook_in(const char *why)
{
    if (!ul_vt_write(g_ul_orig10, (uint64_t)(uintptr_t)&ul_slot10_hook))
        return;
    g_ul_tries = 0;
    __atomic_store_n(&g_ul_on, true, __ATOMIC_RELEASE);
    const uint64_t up = MV_OBJ_FALLBACK;
    flog(UL_LOG,
         "upscale: Upscaler GAME TAA (%s): slot 10 hooked. Scales %#x / %#x, render %ux%u, post %ux%u (globals %ux%u / "
         "%ux%u); reset byte %u, in reset %u, renderer up %u\n",
         why, ul_ld32(up, 0x90), ul_ld32(up, 0x94), ul_ld32(up, 0x44), ul_ld32(up, 0x48), ul_ld32(up, 0x4c),
         ul_ld32(up, 0x50), *(volatile uint32_t *)(uintptr_t)UL_G_RENDER,
         *(volatile uint32_t *)(uintptr_t)(UL_G_RENDER + 4), *(volatile uint32_t *)(uintptr_t)UL_G_POST,
         *(volatile uint32_t *)(uintptr_t)(UL_G_POST + 4), *(volatile uint8_t *)(uintptr_t)UL_RESET_PENDING,
         *(volatile uint8_t *)(uintptr_t)UL_IN_RESET, *(volatile uint8_t *)(uintptr_t)UL_RENDERER_UP);
}

/* OFF, once the images are at the launch render again: the game's own pointer back. A call already inside the hook
 * finishes there (the module stays loaded); with the launch render applied the hook only passes through anyway. */
static void ul_hook_out(void)
{
    if (!ul_vt_write((uint64_t)(uintptr_t)&ul_slot10_hook, g_ul_orig10))
    {
        g_ul_removing = false;
        __atomic_store_n(&g_ul_stuck, true, __ATOMIC_RELEASE);
        flog(UL_LOG, "upscale: Upscaler OFF: the hook stays in (passing through) until the next launch\n");
        return;
    }
    __atomic_store_n(&g_ul_on, false, __ATOMIC_RELEASE);
    g_ul_removing = false;
    flog(UL_LOG, "upscale: Upscaler OFF: the game's slot 10 is back (slot-10 calls through the hook %llu, %llu inside "
                 "resets)\n",
         (unsigned long long)__atomic_load_n(&g_ul_s10_calls, __ATOMIC_ACQUIRE),
         (unsigned long long)__atomic_load_n(&g_ul_s10_reset_calls, __ATOMIC_ACQUIRE));
}

/* every launch starts native, as main: Upscaler OFF, output 1440p, the launch render, no hook. The switches are
 * cleared through the switch cache, so the menu shows OFF / 1440P too; the menu's thread (menu_install) and the
 * bring-up (ul_install) both call it, whichever comes first does it */
static void ul_start_native(void)
{
    static int done = 0;
    if (__atomic_exchange_n(&done, 1, __ATOMIC_ACQ_REL))
        return;
    if (sw_on(UL_FLAG_KEEP)) /* Keep after restart: the picks stay; ul_poll takes them once the renderer is up */
    {
        flog(UL_LOG, "upscale: Keep after restart ON: Upscaler %s, output %s, render %s from the last session\n",
             sw_on(UL_FLAG_TAA) ? "GAME TAA" : "OFF", sw_on(UL_FLAG_OUT4K) ? "4K" : "1440p",
             sw_on(UL_FLAG_720) ? "720" : sw_on(UL_FLAG_1080) ? "1080" : "as launched");
        return;
    }
    sw_set(UL_FLAG_TAA, false);
    sw_set(UL_FLAG_OUT4K, false);
    sw_set(UL_FLAG_1080, false);
    sw_set(UL_FLAG_720, false);
    flog(UL_LOG, "upscale: starts native each launch (Upscaler OFF, 1440p); Upscaling switches it live\n");
}

/* at bring-up, after mv_install_hook: can the slot-10 hook go in (the fallback upscaler only)? In only with GAME TAA,
 * live (ul_poll) */
static void ul_install(void)
{
    ul_start_native();
    const uint64_t cur = *(volatile uint64_t *)(uintptr_t)UL_SLOT10;
    const uint64_t active = *(volatile uint64_t *)(uintptr_t)MV_ACTIVE_ADDR;
    if (cur != UL_SLOT10_ORIG || active != MV_OBJ_FALLBACK)
    {
        flog(UL_LOG, "upscale: slot 10 holds %#llx (expected %#llx), active upscaler %#llx: no live upscaler - no "
                     "Upscaler switch or render resolution row\n",
             (unsigned long long)cur, (unsigned long long)UL_SLOT10_ORIG, (unsigned long long)active);
        return;
    }
    const uint64_t up = MV_OBJ_FALLBACK;
    const uint32_t s90 = ul_ld32(up, 0x90), rh = ul_ld32(up, 0x48);
    if (s90 < 0x3e000000u || s90 > 0x3f800000u || rh < 360u || rh > 2160u) /* 0.125..1.0, a sane height */
    {
        flog(UL_LOG, "upscale: the upscaler's render scale %#x / height %u look wrong: no live upscaler\n", s90, rh);
        return;
    }
    g_ul_orig10 = cur;
    g_ul_boot_s90 = s90;
    g_ul_boot_rh = rh;
    g_ul_boot_s94 = ul_ld32(up, 0x94);
    /* the 4K output only from the game's own 1440p launch (render and post chain 2/3) */
    __atomic_store_n(&g_ul_out_ok, s90 == UL_POST_1440 && g_ul_boot_s94 == UL_POST_1440, __ATOMIC_RELEASE);
    flog(UL_LOG, "upscale: Output: %s (launch scales %#x / %#x)\n",
         g_ul_out_ok ? "1440P / 4K through the game's reset" : "no - the game did not launch at its own 1440p", s90,
         g_ul_boot_s94);
    __atomic_store_n(&g_ul_ready, true, __ATOMIC_RELEASE);
    flog(UL_LOG, "upscale: Upscaler OFF: slot 10 left as the game's; launched with scales %#x / %#x, render %ux%u, "
                 "post %ux%u\n",
         s90, ul_ld32(up, 0x94), ul_ld32(up, 0x44), rh, ul_ld32(up, 0x4c), ul_ld32(up, 0x50));
}

/* for the menu (any thread): 0 the images are made with the wanted mode (or the hook is out), 1 a mode waits for the
 * game's reset (switching), 2 the resets did not take it (given up; OFF: the hook stays in until a later reset of the
 * game's own or the next launch) */
static int ul_menu_state(void)
{
    if (!__atomic_load_n(&g_ul_ready, __ATOMIC_ACQUIRE) || !__atomic_load_n(&g_ul_on, __ATOMIC_ACQUIRE))
        return 0;
    if (__atomic_load_n(&g_ul_stuck, __ATOMIC_ACQUIRE))
        return 2;
    if (__atomic_load_n(&g_ul_mode, __ATOMIC_ACQUIRE) == g_ul_applied)
        return 0;
    return g_ul_tries > UL_MAX_TRIES + UL_SLOW_TRIES ? 2 : 1;
}

/* the game's own reset request, when it is safe to ask (say: log a refusal) */
static bool ul_request_reset(const char *why, bool say)
{
    const uint8_t up = *(volatile uint8_t *)(uintptr_t)UL_RENDERER_UP;
    const uint8_t pend = *(volatile uint8_t *)(uintptr_t)UL_RESET_PENDING;
    const uint8_t inr = *(volatile uint8_t *)(uintptr_t)UL_IN_RESET;
    const uint32_t kind = *(volatile uint32_t *)(uintptr_t)UL_KIND_NOW;
    const uint64_t active = *(volatile uint64_t *)(uintptr_t)MV_ACTIVE_ADDR;
    if (up != 1 || pend != 0 || inr != 0 || kind != 6 || active != MV_OBJ_FALLBACK)
    {
        if (say)
            flog(UL_LOG, "upscale: reset not requested yet (%s): renderer up %u, pending %u, in reset %u, kind %u, "
                         "active %#llx - trying again\n",
                 why, up, pend, inr, kind, (unsigned long long)active);
        return false;
    }
    g_ul_req_tsc = tsc();
    g_ul_req_s10 = __atomic_load_n(&g_ul_s10_reset_calls, __ATOMIC_ACQUIRE); /* the calls inside it: from here */
    g_ul_req_open = true;
    g_ul_resets_req++;
    *(volatile uint8_t *)(uintptr_t)UL_RESET_PENDING = 1; /* what the game's 0x852f9a0 does */
    flog(UL_LOG, "upscale: game reset requested #%llu (%s; wanted %s, images made with %s; slot-10 calls so far %llu, "
                 "%llu inside resets)\n",
         (unsigned long long)g_ul_resets_req, why, ul_name(g_ul_mode), ul_name(g_ul_applied),
         (unsigned long long)__atomic_load_n(&g_ul_s10_calls, __ATOMIC_ACQUIRE),
         (unsigned long long)__atomic_load_n(&g_ul_s10_reset_calls, __ATOMIC_ACQUIRE));
    return true;
}

/* with the live switches (the worker, twice a second) */
/* test build (2026-12-03, the "blurry distance after a live switch" question): the game's texture LOD bias global
 * (bsk193, #188: log2(render / output), -1 more with PSSR; set in the upscaler's set-up, and per frame with PSSR) is
 * logged with the render and post-chain sizes whenever any of them changes. Read-only. */
#define UL_LOD_BIAS (GAME_BASE + 0xe392a48ull)
static void ul_bias_watch(void)
{
    static uint32_t last_bits = 0xffffffffu, last_r = 0, last_p = 0;
    static bool first = true;
    float bias;
    uint32_t bits, r[2], pc[2];
    memcpy(&bias, (const void *)(uintptr_t)UL_LOD_BIAS, 4);
    memcpy(&bits, &bias, 4);
    memcpy(r, (const void *)(uintptr_t)UL_G_RENDER, 8);
    memcpy(pc, (const void *)(uintptr_t)UL_G_POST, 8);
    if (!first && bits == last_bits && r[0] == last_r && pc[0] == last_p)
        return;
    first = false;
    last_bits = bits, last_r = r[0], last_p = pc[0];
    const double ratio = pc[0] ? (double)r[0] / (double)pc[0] : 0.0; /* log2: 1 -> 0, 0.75 -> -0.415, 0.5 -> -1, 1/3 -> -1.585 */
    flog(UL_LOG, "lodbias: the game's texture LOD bias %.3f (%08x) | render %ux%u, post %ux%u (render/post %.3f)\n",
         (double)bias, bits, r[0], r[1], pc[0], pc[1], ratio);
}

static void ul_poll(void)
{
    if (!__atomic_load_n(&g_ul_ready, __ATOMIC_ACQUIRE))
        return;
    ul_bias_watch();
    /* the Upscaler switch */
    const bool taa = sw_on(UL_FLAG_TAA);
    if (taa && !__atomic_load_n(&g_ul_on, __ATOMIC_ACQUIRE))
        ul_hook_in("switched on live");
    else if (taa && (g_ul_removing || g_ul_stuck))
    {
        g_ul_removing = false;
        __atomic_store_n(&g_ul_stuck, false, __ATOMIC_RELEASE);
        g_ul_tries = 0;
        flog(UL_LOG, "upscale: Upscaler GAME TAA again: the hook stays in\n");
    }
    else if (!taa && __atomic_load_n(&g_ul_on, __ATOMIC_ACQUIRE) && !g_ul_removing && !g_ul_stuck)
    {
        g_ul_removing = true;
        g_ul_tries = 0;
        flog(UL_LOG, "upscale: Upscaler OFF picked: %s\n",
             g_ul_applied == UL_KEEP ? "the hook goes out" : "back to the launch render / output first, then the hook out");
    }
    if (!__atomic_load_n(&g_ul_on, __ATOMIC_ACQUIRE))
        return;
    uint32_t m = g_ul_removing || g_ul_stuck ? (uint32_t)UL_KEEP : ul_switch_mode();
    /* test build: a menu pick is taken once it has stood for UL_SETTLE_NS - scrolling 1440 -> 1080 -> 720 is one game
     * reset, not one per step (each reset re-makes the game's full-size images; many of them hurt on a base PS5) */
    {
        static uint32_t raw_last = ~0u;
        static uint64_t raw_since = 0;
        const uint64_t now = tsc();
        if (m != raw_last)
        {
            raw_last = m;
            raw_since = now;
        }
        if (!g_ul_removing && !g_ul_stuck && m != g_ul_mode && TSC_NS(raw_since, now) < UL_SETTLE_NS &&
            g_ul_mode == g_ul_applied)
            m = g_ul_mode; /* not yet: the pick may still change */
    }
    /* test build experiment (folders made over FTP; off by default): /data/ps5-fg-ul-resetloop asks the game for a
     * reset every UL_LOOP_NS with the sizes unchanged; /data/ps5-fg-ul-sizeloop alternates the launch render and 1080
     * every UL_LOOP_NS. Does a reset cost the game something by itself, or only a change of size? */
    {
        static uint64_t loop_next = 0, loops = 0;
        static bool alt = false;
        const bool rl = sw_on("/data/ps5-fg-ul-resetloop"), sl = sw_on("/data/ps5-fg-ul-sizeloop");
        const uint64_t now = tsc();
        if ((rl || sl) && !g_ul_removing && !g_ul_stuck && !g_ul_req_open && g_ul_mode == g_ul_applied)
        {
            if (!loop_next)
                loop_next = now + NS_TO_TSC(UL_LOOP_NS);
            else if (now >= loop_next)
            {
                loop_next = now + NS_TO_TSC(UL_LOOP_NS);
                loops++;
                if (sl)
                {
                    alt = !alt;
                    flog(UL_LOG, "upscale: size loop #%llu -> %s\n", (unsigned long long)loops,
                         ul_name(alt ? UL_1080 : UL_KEEP));
                }
                else
                {
                    flog(UL_LOG, "upscale: reset loop #%llu (sizes unchanged: %s)\n", (unsigned long long)loops,
                         ul_name(g_ul_applied));
                    (void)ul_request_reset("reset loop (same sizes)", true);
                }
            }
        }
        else if (!rl && !sl)
            loop_next = 0;
        if (sl)
            m = alt ? UL_1080 : UL_KEEP;
    }
    /* test build (2026-12-03, base PS5): from 4K output straight to a lower render at 1440p output, the distance stays
     * hazy until the game restarts (some post-chain image is not re-made right in that one step; 720 / 1080 / native
     * afterwards do not fix it). From 4K to the launch render first, then the lower render, it is clear. So: a 4K mode
     * goes to the launch render first (one more reset, ~1 s), and the next poll takes the mode picked. */
    static bool detour = false;          /* on the way out of 4K through the launch render */
    static uint64_t detour_hold_end = 0; /* the launch render runs until then: the game draws frames at it first */
    if (!g_ul_removing && !g_ul_stuck && (g_ul_applied & UL_OUT4K) && !(m & UL_OUT4K) && m != UL_KEEP)
    {
        if (!detour)
            flog(UL_LOG, "upscale: leaving 4K output for %s: the launch render first for %u ms (straight there leaves "
                         "the distance hazy), then %s\n",
                 ul_name(m), (unsigned)(UL_DETOUR_NS / 1000000ull), ul_name(m));
        detour = true;
        detour_hold_end = 0;
        m = UL_KEEP;
    }
    else if (detour)
    {
        if (m & UL_OUT4K || m == UL_KEEP || g_ul_removing || g_ul_stuck)
            detour = false; /* the pick changed meanwhile: nothing to hold */
        else if (g_ul_applied != UL_KEEP || g_ul_req_open)
            m = UL_KEEP; /* the launch render's reset has not run yet */
        else
        {
            const uint64_t now = tsc();
            if (!detour_hold_end)
                detour_hold_end = now + NS_TO_TSC(UL_DETOUR_NS);
            if (now < detour_hold_end)
                m = UL_KEEP;
            else
            {
                detour = false;
                flog(UL_LOG, "upscale: the launch render ran %u ms after 4K: now %s\n",
                     (unsigned)(UL_DETOUR_NS / 1000000ull), ul_name(m));
            }
        }
    }
    if (m != g_ul_mode)
    {
        flog(UL_LOG, "upscale: render resolution / output %s -> %s (images made with %s)\n", ul_name(g_ul_mode),
             ul_name(m), ul_name(g_ul_applied));
        __atomic_store_n(&g_ul_mode, m, __ATOMIC_RELEASE);
        g_ul_tries = 0;
    }
    /* the reset ran (the game cleared both bytes) */
    static uint64_t s10_seen = 0;
    const uint64_t s10 = __atomic_load_n(&g_ul_s10_reset_calls, __ATOMIC_ACQUIRE);
    if (g_ul_req_open && *(volatile uint8_t *)(uintptr_t)UL_RESET_PENDING == 0 &&
        *(volatile uint8_t *)(uintptr_t)UL_IN_RESET == 0)
    {
        g_ul_req_open = false;
        __atomic_add_fetch(&g_ul_resets_done, 1u, __ATOMIC_RELEASE); /* mvfg_poll looks for the UI layer again */
        flog(UL_LOG, "upscale: the game's reset ran within %.0f ms of the request; slot-10 calls inside resets %llu -> "
                     "%llu (all calls incl. size queries %llu); images now made with %s (latches %llu)%s\n",
             (double)TSC_NS(g_ul_req_tsc, tsc()) / 1e6, (unsigned long long)g_ul_req_s10, (unsigned long long)s10,
             (unsigned long long)__atomic_load_n(&g_ul_s10_calls, __ATOMIC_ACQUIRE), ul_name(g_ul_applied),
             (unsigned long long)__atomic_load_n(&g_ul_latches, __ATOMIC_ACQUIRE),
             s10 == g_ul_req_s10 ? " - NO slot-10 call inside it: the mode was not taken" : "");
    }
    if (s10 != s10_seen)
    {
        s10_seen = s10;
        flog(UL_LOG, "upscale: slot 10 inside a reset (#%llu, %s): scales %#x / %#x; globals render %ux%u, post %ux%u\n",
             (unsigned long long)s10, ul_name(g_ul_s10_last[0]), g_ul_s10_last[1],
             g_ul_s10_last[2], *(volatile uint32_t *)(uintptr_t)UL_G_RENDER,
             *(volatile uint32_t *)(uintptr_t)(UL_G_RENDER + 4), *(volatile uint32_t *)(uintptr_t)UL_G_POST,
             *(volatile uint32_t *)(uintptr_t)(UL_G_POST + 4));
    }
    /* the wanted mode is not the one the images were made with: ask for the game's reset */
    if (!g_ul_req_open && g_ul_mode != g_ul_applied)
    {
        static uint32_t said_for = ~0u;
        static int said_slow = -1;
        const uint64_t now = tsc();
        const int tries = g_ul_tries;
        if (tries < UL_MAX_TRIES || (tries < UL_MAX_TRIES + UL_SLOW_TRIES && now >= g_ul_next_try))
        {
            if (tries < UL_MAX_TRIES)
                said_slow = -1;
            else if (said_slow != (int)g_ul_mode)
            {
                said_slow = (int)g_ul_mode;
                flog(UL_LOG, "upscale: %d resets did not take %s: trying again every %llu s for a minute\n",
                     UL_MAX_TRIES, ul_name(g_ul_mode), (unsigned long long)(UL_SLOW_NS / 1000000000ull));
            }
            if (ul_request_reset(tries ? "the last reset did not take the mode, again" : "render resolution changed",
                                 said_for != g_ul_mode))
            {
                g_ul_tries = tries + 1;
                g_ul_next_try = now + NS_TO_TSC(UL_SLOW_NS);
            }
            said_for = g_ul_mode;
        }
        else if (tries == UL_MAX_TRIES + UL_SLOW_TRIES)
        {
            g_ul_tries = tries + 1;
            said_slow = -1;
            flog(UL_LOG, "upscale: %d resets did not take %s: giving up until it is changed again (a reset of the "
                         "game's own still takes it)\n",
                 UL_MAX_TRIES + UL_SLOW_TRIES, ul_name(g_ul_mode));
            if (g_ul_removing)
            {
                g_ul_removing = false;
                __atomic_store_n(&g_ul_stuck, true, __ATOMIC_RELEASE);
                flog(UL_LOG, "upscale: Upscaler OFF: the launch render did not come back live - the hook stays in, "
                             "passing %s through, until the next launch (OFF applies then)\n",
                     ul_name(g_ul_applied));
            }
        }
    }
    /* stuck (OFF picked, the resets did not take the launch render), and a later reset took it after all (the game's
     * own, e.g. HDR switched: the hook latches the wanted UL_KEEP inside any reset) - finish OFF now */
    if (__atomic_load_n(&g_ul_stuck, __ATOMIC_ACQUIRE) && !taa && g_ul_applied == UL_KEEP)
    {
        __atomic_store_n(&g_ul_stuck, false, __ATOMIC_RELEASE);
        g_ul_removing = true;
        flog(UL_LOG, "upscale: Upscaler OFF: a later reset took the launch render - the hook goes out now\n");
    }
    /* OFF: the images are at the launch render again and no reset is pending or running - the game's pointer back */
    if (g_ul_removing && !g_ul_req_open && g_ul_mode == UL_KEEP && g_ul_applied == UL_KEEP &&
        *(volatile uint8_t *)(uintptr_t)UL_RESET_PENDING == 0 && *(volatile uint8_t *)(uintptr_t)UL_IN_RESET == 0)
        ul_hook_out();
    const uint64_t n = __atomic_load_n(&g_ul_changes, __ATOMIC_ACQUIRE);
    if (n != g_ul_logged)
    {
        ul_sizes c = {};
        for (int tries = 0; tries < 100; tries++)
        {
            const uint64_t s0 = __atomic_load_n(&g_ul_seq, __ATOMIC_ACQUIRE);
            if (s0 & 1)
                continue;
            memcpy(&c, (const void *)&g_ul_cur, sizeof(c));
            if (__atomic_load_n(&g_ul_seq, __ATOMIC_ACQUIRE) == s0)
                break;
        }
        g_ul_logged = n;
        flog(UL_LOG,
             "upscale: render %ux%u, post %ux%u, returned %ux%u (%s; scales %#x / %#x; apply call %llu; size cuts "
             "%llu)\n",
             c.rw, c.rh, c.pw, c.ph, c.tw, c.th, ul_name(g_ul_applied), c.s90, c.s94, (unsigned long long)c.call,
             (unsigned long long)g_ul_size_cuts);
    }
}
