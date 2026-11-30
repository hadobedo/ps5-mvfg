/* m2inj.c - launch-time injector for the RegisterBuffers2 ride-along (2026-11-26, AI-assisted).
 *
 * The game restarts (new pid) on rest/wake and on display changes, so we cannot arm an already-running instance before it
 * registers. Instead: run this first. It polls fast for the game process, and the instant one appears with its dynamic
 * link ready, it installs the ride-along hook - aiming to beat the game's own startup RegisterBuffers2. Then it waits for
 * that registration, reports whether our buffers appended, and restores.
 *
 * Owner flow: close the game, run this, then launch the game. One run does it.
 */
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <ps5/mdbg.h>

#include "reghook_blob.h"
#include "reg_shared.h"
#include "fw_profiles.h"
#include "../one/game_patches.h" /* the "GPU memory -1 GiB" patch's sites: the tile heap's size */
#ifndef ONE_60
#define ONE_60 0 /* the one payload sets it: 1 = the Lossless Scaling build, 0 = the motion-vector build */
#endif

#define TITLE_ID "PPSA38500"
#define AUTHID_DEBUGGER UINT64_C(0x4800000000010003)
#define VA_REG_STUB 0x8f678e0u
#define VA_REG_GOT 0xa3eaa28u
#define VA_CAVE 0x8f6a600u      /* moved: vi-patch uses parts of 0x8f692e0..0x8f6c000 */
#define VA_CAVE_END 0x8f6b580u /* cave + 0xf80: one-payload's world-wait stub follows (vi-patch's next block is at 0x8f6b880) */
#define VA_DATA 0xe7c6000u
#define VA_EBOOT_END 0xe7c8000u
#define BUF_BYTES 33423360ULL
/* NBUF = how many of OUR buffers we append to the game's 2 (total registered = 2 + NBUF). 4 is the
 * frame loop's need (2 gen/real pairs) and the proven 11.40 value. On 13.00 that total (6) blanks
 * video-out; build -DNBUF=1..3 to bisect the count where the picture survives (diagnostic: the
 * frame loop needs 4, so a working low count means the limit, not a usable config). Capped at 6 by
 * the reghook blob and by the shared struct's arrays. */
/* NBUF / MOD_MEM_TYPE / REGHOOK_ALLOC: -D overrides of the firmware row (fw_profiles.h), for diagnostic builds */
static const struct fw_profile *g_fw; /* picked in main() */
static unsigned g_nbuf(void) {
#ifdef NBUF
    return NBUF;
#else
    return g_fw ? g_fw->nbuf : 4;
#endif
}
#define POLL_MS 30
#define WAIT_LAUNCH_S 120
/* how long main() watches for the launch: WAIT_LAUNCH_S, or < 0 = no limit (the one payload sets that when the
 * auto-launcher armed it: it is sent before the game starts and waits for whenever the player launches it) */
int m2inj_wait_launch_s = WAIT_LAUNCH_S;
#define WAIT_REG_S 90

typedef struct app_info {
    uint32_t app_id;
    uint64_t unknown1;
    uint32_t app_type;
    char title_id[10];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

#ifdef M2INJ_LOG
/* the one payload (native/one) defines this: every m2inj line also goes to its loader log, which players can read */
void M2INJ_LOG(const char *line);
#endif
static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fputs(line, stdout);
    fflush(stdout);
    klog_printf("m2inj: %s", line);
#ifdef M2INJ_LOG
    M2INJ_LOG(line);
#endif
}
static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}
static void raise_rights(void) {
    static const uint8_t caps[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    const pid_t self = getpid();
    if (kernel_get_ucred_authid(self) != AUTHID_DEBUGGER) {
        (void)kernel_set_ucred_authid(self, AUTHID_DEBUGGER);
        (void)kernel_set_ucred_caps(self, caps);
    }
}
static pid_t find_game(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0)
        return -1;
    len += len / 4;
    uint8_t *buf = malloc(len);
    if (!buf || sysctl(mib, 4, buf, &len, NULL, 0) != 0) {
        free(buf);
        return -1;
    }
    pid_t found = 0;
    for (uint8_t *p = buf; p + sizeof(int) <= buf + len;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0)
            break;
        app_info_t ai;
        memset(&ai, 0, sizeof(ai));
        if (sceKernelGetAppInfo(ki->ki_pid, &ai) == 0 && strstr(ki->ki_comm, "eboot") != NULL)
            for (size_t o = 0; o + 9 <= sizeof(ai); o++)
                if (memcmp((const char *)&ai + o, TITLE_ID, 9) == 0)
                    found = ki->ki_pid;
        p += ki->ki_structsize;
    }
    free(buf);
    return found;
}
static int proc_alive(pid_t pid) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid};
    static unsigned char buf[8192];
    size_t len = sizeof(buf);
    return (sysctl(mib, 4, buf, &len, NULL, 0) == 0 && len != 0 && ((struct kinfo_proc *)buf)->ki_pid == pid);
}
static int proc_stopped(pid_t pid) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid};
    static unsigned char buf[8192];
    size_t len = sizeof(buf);
    if (sysctl(mib, 4, buf, &len, NULL, 0) != 0 || len == 0)
        return -1;
    return ((struct kinfo_proc *)buf)->ki_stat == 4;
}
static int rd(pid_t pid, uintptr_t addr, void *dst, size_t n) {
    memset(dst, 0, n);
    return mdbg_copyout(pid, (intptr_t)addr, dst, n);
}
static int wr(pid_t pid, uintptr_t addr, const void *src, size_t n) {
    uint8_t tmp[16];
    if (n <= sizeof(tmp)) {
        if (kernel_proc_copyin(pid, src, (intptr_t)addr, n) == 0 && rd(pid, addr, tmp, n) == 0 &&
            memcmp(tmp, src, n) == 0)
            return 0;
        if (mdbg_copyin(pid, src, (intptr_t)addr, n) == 0 && rd(pid, addr, tmp, n) == 0 && memcmp(tmp, src, n) == 0)
            return 0;
        return -1;
    }
    uint8_t *back = malloc(n);
    if (!back)
        return -1;
    int ok = (kernel_proc_copyin(pid, src, (intptr_t)addr, n) == 0 && rd(pid, addr, back, n) == 0 &&
              memcmp(back, src, n) == 0);
    if (!ok)
        ok = (mdbg_copyin(pid, src, (intptr_t)addr, n) == 0 && rd(pid, addr, back, n) == 0 && memcmp(back, src, n) == 0);
    free(back);
    return ok ? 0 : -1;
}
/* A write into the game's code pages: the bytes around [addr, addr + n) are read from the game first and the write is
 * made from that copy, so a kernel that copies more than n (seen on a PS5 Pro, 13.60: the payload's own data after
 * the source buffer landed in the cave gap) only writes back the game's own bytes. */
static int wr_code(pid_t pid, uintptr_t addr, const void *src, size_t n) {
    const uintptr_t lo = addr & ~(uintptr_t)0xfff, hi = (addr + n + 0xfff) & ~(uintptr_t)0xfff;
    uint8_t *page = malloc(hi - lo);
    if (!page)
        return -1;
    int r = -1;
    if (rd(pid, lo, page, hi - lo) == 0) {
        memcpy(page + (addr - lo), src, n);
        r = wr(pid, addr, page + (addr - lo), n);
    }
    free(page);
    return r;
}
static int game_stop(pid_t pid) {
    const int stopped = (kill(pid, SIGSTOP) == 0);
    if (stopped)
        for (int i = 0; i < 50 && proc_stopped(pid) != 1; i++)
            sleep_ms(2);
    return stopped;
}
static void game_cont(pid_t pid, int stopped) {
    if (stopped)
        for (int i = 0; i < 10; i++) {
            kill(pid, SIGCONT);
            sleep_ms(3);
            if (proc_stopped(pid) == 0)
                break;
        }
}
static int set_got(pid_t pid, uintptr_t got, uint64_t value) {
    const int stopped = game_stop(pid);
    const int r = wr(pid, got, &value, 8);
    game_cont(pid, stopped);
    return r;
}
static uintptr_t lib_sym(pid_t pid, const char *const *libs, int nlibs, const char *sym) {
    for (int i = 0; i < nlibs; i++) {
        uint32_t h = 0;
        if (kernel_dynlib_handle(pid, libs[i], &h) == 0) {
            const intptr_t a = kernel_dynlib_dlsym(pid, h, sym);
            if (a)
                return (uintptr_t)a;
        }
    }
    return 0;
}

/* base PS5 / Slim: the game takes its whole direct-memory range - startup heaps, a burst of 64 KiB chunks,
 * then one contiguous tile heap - so the frame generation's memory has to come out of the tile heap (tile_shrink below).
 * A PS5 Pro has room to spare. One setting, the in-game menu's "GPU memory" item (Game patches page), read at launch:
 *   AUTO (no switch): 0 on a Pro, else 1280 MiB for the motion-vector build (its ring, snapshots and LSFG fallback) or
 *     640 for the Lossless Scaling build;
 *   -1 GIB (/data/ps5-fg-patch-gpumem): 1024, the game patch - the one payload writes it first (patches.inc), and
 *     tile_shrink then finds the heap already lowered; without the one payload tile_shrink writes the same value;
 *   STOCK (/data/ps5-fg-gpumem-stock): 0, nothing changed. */
/* Fails closed: when the console cannot be identified it counts as a PS5 Pro (no tile-heap cut, the PSSR-live copy
 * refused), never as a base PS5. A Pro cannot run firmware below 10.00 (it shipped with 10.xx), so there a missing
 * sceKernelHasTrinityMode means a base console. /data/ps5-fg-console-base or -console-pro decides only when it cannot
 * tell. */
static int data_flag(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}
#define PRO_FIRST_FW 0x10000000u
static int console_is_pro(void) {
    static int cached = -1;
    if (cached >= 0)
        return cached;
    static const char *const libs[] = {"libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx"};
    const uintptr_t f = lib_sym(getpid(), libs, 3, "sceKernelHasTrinityMode");
    const uint32_t fw = kernel_get_fw_version() & 0xffff0000u;
    if (f) {
        cached = ((int (*)(void))f)() ? 1 : 0;
        out("console: %s (sceKernelHasTrinityMode)\n", cached ? "PS5 Pro" : "base PS5 / Slim");
    } else if (fw && fw < PRO_FIRST_FW) {
        cached = 0;
        out("console: base PS5 / Slim (firmware %#x is older than any PS5 Pro firmware; no sceKernelHasTrinityMode)\n", fw);
    } else {
        /* only here, where detection cannot tell, does a switch decide */
        const int forced = data_flag("/data/ps5-fg-console-base") ? 0 : data_flag("/data/ps5-fg-console-pro") ? 1 : -1;
        cached = forced == 0 ? 0 : 1;
        if (forced == 0 || forced == 1)
            out("console: %s (/data/ps5-fg-console-%s; no sceKernelHasTrinityMode on firmware %#x)\n",
                cached ? "PS5 Pro" : "base PS5 / Slim", cached ? "pro" : "base", fw);
        else
            out("console: could not tell (no sceKernelHasTrinityMode on firmware %#x): treated as a PS5 Pro, the safe side. "
                "On a base PS5 / Slim create /data/ps5-fg-console-base\n", fw);
    }
    return cached;
}
#define GPUMEM_PATCH_FLAG "/data/ps5-fg-patch-gpumem"
#define GPUMEM_STOCK_FLAG "/data/ps5-fg-gpumem-stock"
static uint64_t reserve_mib(void) {
    if (data_flag(GPUMEM_PATCH_FLAG))
        return 1024;
    if (data_flag(GPUMEM_STOCK_FLAG))
        return 0;
    return console_is_pro() ? 0 : (ONE_60 ? 640 : 1280);
}

/* base PS5 (2026-11-29): the game fills its whole direct range; the one adjustable piece is the tile heap, whose size
 * sits at 10 eboot sites (the same table the FPS unlocker patches for base_highres): the sites of game_patches.h's
 * "gpumem" patch. After unlockfps has run, all 10 are set to (their common value - reserve), leaving that much free at
 * the top for our buffers + module + pool. */
#define TILE_GP_BASE 0x400000u /* game_patches.h addresses are the eboot's at its usual base */
static const struct gp_patch *tile_patch(void) {
    for (int i = 0; i < GP_COUNT; i++)
        if (strcmp(GP_PATCHES[i].id, "gpumem") == 0 && GP_PATCHES[i].nlines == 10)
            return &GP_PATCHES[i];
    return 0;
}
/* 1 = the game may already have sized its tile heap from these sites, so they must not change any more: it has
 * registered and hook2 has seen its big (>= 4 GiB) block, or it has registered and hook2 is not there to tell. */
static int tile_block_sized(pid_t pid, uintptr_t base) {
    static struct reg_shared s;
    if (rd(pid, base + VA_DATA, &s, sizeof(s)) != 0 || s.magic != REG_MAGIC)
        return 1;
    if (s.seen_calls == 0)
        return 0; /* the block follows the startup registration */
    if (!s.h2_installed || s.h2_seq > s.h2_n)
        return 1; /* no hook2, or its log is full (more calls than entries): the block may be in the part not logged */
    const uint64_t n = s.h2_n < 64 ? s.h2_n : 64;
    for (uint64_t i = 0; i < n; i++)
        if (s.h2[i].size >= UINT64_C(0x100000000))
            return 1;
    return 0;
}
static int tile_shrink_stopped(pid_t pid, uintptr_t base, int late);
/* late = the second pass (after the FPS unlocker's own write): skipped once the game has sized its block. The game is
 * stopped for the whole check + write, so it cannot size the block in between. */
static int tile_shrink(pid_t pid, uintptr_t base, int late) {
    if (reserve_mib() == 0)
        return 1; /* nothing to write (a Pro, or GPU memory STOCK): the game is not even stopped */
    if (!tile_patch()) {
        out("tile heap: game_patches.h has no 10-site \"gpumem\" patch: not touching it\n");
        return 0;
    }
    const int stopped = game_stop(pid);
    const int r = tile_shrink_stopped(pid, base, late);
    game_cont(pid, stopped);
    return r;
}
static uint64_t g_tile_written = 0; /* the size this payload wrote to the sites (0 = none yet) */
static int tile_shrink_stopped(pid_t pid, uintptr_t base, int late) {
    const uint64_t mib = reserve_mib();
    if (late && tile_block_sized(pid, base)) {
        out("tile heap: second pass skipped (the game has already sized its block, or that cannot be told)\n");
        return 1;
    }
    const struct gp_patch *tp = tile_patch();
    uint32_t site[10];
    uint64_t v[10];
    for (int i = 0; i < 10; i++) {
        site[i] = tp->lines[i].addr - TILE_GP_BASE;
        if (tp->lines[i].len != 8 || rd(pid, base + site[i], &v[i], 8) != 0) {
            out("tile heap: could not read site %#x\n", site[i]);
            return 0;
        }
    }
    for (int i = 1; i < 10; i++)
        if (v[i] != v[0]) {
            out("tile heap: sites disagree (%#llx at %#x vs %#llx): not touching them\n", (unsigned long long)v[i],
                site[i], (unsigned long long)v[0]);
            return 0;
        }
    /* still what this payload wrote: the second pass has nothing to do (with a small reserve, e.g. 640 for Lossless
     * Scaling, our own value is above the "already lowered" line below and would be shrunk twice) */
    if (g_tile_written && v[0] == g_tile_written) {
        out("tile heap: still %llu MiB as written: nothing to do\n", (unsigned long long)(v[0] >> 20));
        return 1;
    }
    /* already lowered by a game patch (patches/PPSA38500.xml "GPU memory -1 GiB": 6236 -> 5212 MiB): the room is there,
     * shrinking again would only take streaming memory from the game. Stock is 6236 MiB, 5812 with a higher base
     * resolution; anything under 5300 MiB has been changed by something else. */
    if (v[0] < UINT64_C(0x14b400000)) {
        out("tile heap: already %llu MiB (lowered earlier, by this payload or a game patch): not touching it\n", (unsigned long long)(v[0] >> 20));
        return 1;
    }
    const uint64_t r = mib << 20;
    if (v[0] < UINT64_C(0x100000000) || v[0] > UINT64_C(0x200000000)) {
        out("tile heap: unexpected size %#llx: not touching it\n", (unsigned long long)v[0]);
        return 0;
    }
    if (r >= v[0] || v[0] - r < UINT64_C(0xc0000000)) {
        out("tile heap: reserve %llu MiB would leave the game less than 3072 MiB of its %llu: not touching it\n",
            (unsigned long long)mib, (unsigned long long)(v[0] >> 20));
        return 0;
    }
    const uint64_t nv = (v[0] - r) & ~UINT64_C(0x1fffff);
    int ok = 1;
    for (int i = 0; i < 10 && ok; i++)
        ok = wr_code(pid, base + site[i], &nv, 8) == 0; /* immediates in the game's code */
    if (ok)
        g_tile_written = nv;
    out("tile heap: %llu -> %llu MiB at all 10 sites (%s); %llu MiB left free for frame generation\n",
        (unsigned long long)(v[0] >> 20), (unsigned long long)(nv >> 20), ok ? "ok" : "WRITE FAILED",
        (unsigned long long)mib);
    return ok;
}

#ifdef M2INJ_VERIFY
/* the one payload (native/one) defines this: 1 = the game's code is the build these addresses are for */
int M2INJ_VERIFY(int pid, uintptr_t base);
#endif
#ifdef M2INJ_PATCH
/* the one payload (native/one/patches.inc) defines this: apply the game patches switched on, once per new game process
 * and before anything else (the game check included); 0 = the game's code is not readable yet */
int M2INJ_PATCH(int pid);
#endif

/* Try to install the hook on `pid`. Returns 1 if installed (or already ours), 0 if the process is not ready yet,
 * -1 (M2INJ_VERIFY builds only) if the game is not the build these addresses are for - nothing written. */
static int try_install(pid_t pid, uintptr_t *data_out) {
    const uintptr_t base = (uintptr_t)kernel_dynlib_mapbase_addr(pid, 0);
    if (!base)
        return 0;
    uint8_t stub[6];
    if (rd(pid, base + VA_REG_STUB, stub, 6) != 0 || stub[0] != 0xff || stub[1] != 0x25)
        return 0;
    int32_t disp = 0;
    memcpy(&disp, stub + 2, 4);
    const uintptr_t got = base + VA_REG_STUB + 6 + (intptr_t)disp;
    if (got != base + VA_REG_GOT)
        return 0;
    const uintptr_t cave = base + VA_CAVE, data = base + VA_DATA;
    uint64_t cur = 0;
    if (rd(pid, got, &cur, 8) != 0)
        return 0;
    *data_out = data;
    if (cur == cave)
        return 1; /* already hooked */
    if (!cur || (cur >= base && cur < base + VA_EBOOT_END))
        return 0; /* GOT not linked yet */
#ifdef M2INJ_VERIFY
    if (!M2INJ_VERIFY((int)pid, base))
        return -1;
#endif

    const char *const kl[] = {"libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx"};
    const uintptr_t fa = lib_sym(pid, kl, 3, "sceKernelAllocateDirectMemory");
    const uintptr_t fm = lib_sym(pid, kl, 3, "sceKernelMapDirectMemory");
    const uintptr_t fmm = lib_sym(pid, kl, 3, "mmap"); /* CPU/flexible memory for the module region */
    const uintptr_t fdms = lib_sym(pid, kl, 3, "sceKernelGetDirectMemorySize");
    const uintptr_t fav = lib_sym(pid, kl, 3, "sceKernelAvailableDirectMemorySize");
    const uintptr_t fmp = lib_sym(pid, kl, 3, "mprotect");
    if (!fa || !fm)
        return 0;

    static uint8_t blob[VA_CAVE_END - VA_CAVE];
    memcpy(blob, reghook_blob, reghook_blob_len);
    int nph = 0;
    for (unsigned i = 0; i + 8 <= reghook_blob_len; i++) {
        uint64_t v;
        memcpy(&v, blob + i, 8);
        if (v == REG_PLACEHOLDER) {
            uint64_t da = data;
            memcpy(blob + i, &da, 8);
            nph++;
        }
    }
    if (nph < 1) {
        out("ABORT: placeholder x%d (need >=1)\n", nph);
        return 0;
    }
    out("blob placeholders patched: %d\n", nph);
    struct reg_shared s;
    memset(&s, 0, sizeof(s));
    s.magic = REG_MAGIC;
    s.orig_register = cur;
    s.fn_alloc = fa;
    s.fn_map = fm;
    s.fn_mmap = fmm;
    s.fn_dms = fdms;
    s.fn_avail = fav;
    /* The 6.2 GiB startup allocation goes through a second direct-memory implementation (GOT slot
     * base+REG_VA_GOT2). Use the slot's live resolved value if it is resolved now. If it is still lazy (or
     * points into the eboot), leave fn_alloc2 = 0: the reghook re-reads the slot at registration and skips
     * hook2 if it is still unresolved. The old fallback, 0x800299610, was 13.00's system-library address -
     * on any other firmware (11.60) it is a wild jump at the game's 6.2 GiB allocation. Without hook2 the
     * module region + pool are taken late by the SetFlip hook (threadblob a_sf), the 11.40 path. */
    uint64_t v2 = 0;
    (void)rd(pid, base + REG_VA_GOT2, &v2, 8);
    s.fn_alloc2 = fw_alloc2_at_arm(g_fw, v2, base, REG_VA_EBOOT_END);
    out("second allocator GOT %#lx = %#lx -> fn_alloc2 %#lx (%s)\n", (unsigned long)(base + REG_VA_GOT2),
        (unsigned long)v2, (unsigned long)s.fn_alloc2,
        !s.fn_alloc2 ? "unresolved: re-read at registration" : s.fn_alloc2 == v2 ? "resolved" : "firmware fallback");

    s.fn_mprotect = fmp;
    s.got2 = base + REG_VA_GOT2;
    s.hook2_addr = base + VA_CAVE + REG_HOOK2_OFF;
    s.want_expand = 1;
    s.nbuf = g_nbuf();
    s.buf_bytes = BUF_BYTES;
#ifdef MIRROR_REC
    s.mirror_rec = 1; /* our appended record copies the game's buffer-0 record fields (13.00 diag) */
#endif
    /* 13.00: the SetFlip hook (threadblob a_sf, the game's flip thread) allocates the module region +
     * pool LATE, where it works and doesn't starve the game. So the reghook allocates NOTHING here
     * (an early direct alloc black-screens, and a big one crashes the game). -DREGHOOK_ALLOC=1 re-enables
     * the old early pre-alloc. */
    s.want_mod_region = g_fw->want_mod_region;
#ifdef REGHOOK_ALLOC
    s.want_mod_region = 1;
#endif
    /* module-region memory: DIRECT of this type (the driver needs GPU-window memory, handoff fix #1);
     * 0xFF = mmap/CPU. 12 = the proven 11.40 recipe and what PS5SX2 uses on this console for CPU-heavy
     * memory and JIT code. 2 (the 13.00-native workaround) is NOT CPU-cached here: under the backport
     * shim the module's code ran ~15x slow from it (76 compiles ~3 min vs ~11 s on 11.40, run
     * fg60-run4). Under the shim type 12 keeps the picture (bp_helper protects scan-out); natively
     * any early direct alloc black-screened 13.00. Build -DMOD_MEM_TYPE=N to try another. */
#ifdef MOD_MEM_TYPE
    s.mod_mem_type = MOD_MEM_TYPE;
#else
    s.mod_mem_type = g_fw->mod_mem_type;
#endif
#ifdef NO_LATE_ALLOC
    s.late_done = 1; /* control build: hook2 only logs the game's requests, it allocates nothing of ours */
#endif
    s.buf_reserve = reserve_mib() << 20;
    s.console_pro = (uint64_t)console_is_pro();
    if (wr(pid, data, &s, sizeof(s)) != 0 || wr_code(pid, cave, blob, reghook_blob_len) != 0)
        return 0;
    if (set_got(pid, got, cave) != 0)
        return 0;
    out("hooked pid %d (installed before/at startup)\n", pid);
    (void)fdms;
    return 1;
}

int main(void) {
    if (m2inj_wait_launch_s < 0)
        out("m2inj: launch-time injector, armed: waiting for the game launch (no time limit)...\n");
    else
        out("m2inj: launch-time injector. Close the game, then launch it now. Waiting up to %d s...\n",
            m2inj_wait_launch_s);
    raise_rights();
    const uint32_t fw = kernel_get_fw_version();
    g_fw = fw_profile_for(fw);
    if (!g_fw) {
        char list[160] = ""; /* the rows this build has, from the table itself */
        for (size_t i = 0; i < sizeof(FW_PROFILES) / sizeof(FW_PROFILES[0]); i++)
            snprintf(list + strlen(list), sizeof(list) - strlen(list), "%s%s", i ? ", " : "", FW_PROFILES[i].name);
        out("firmware %#x has no profile in fw_profiles.h (supported: %s): nothing done\nm2inj: done\n", fw, list);
        return 3; /* M2INJ_NO_PROFILE: the one payload explains it */
    }
    out("firmware %#x -> profile %s%s\n", fw, g_fw->name,
        g_fw == &FW_GENERIC ? " (no row for this firmware: the generic values, UNTESTED)"
                            : (g_fw->tested ? "" : " (UNTESTED on this firmware)"));
    pid_t hooked = 0;
    uintptr_t data = 0;
    const int forever = m2inj_wait_launch_s < 0;
    const int iters = forever ? 0 : m2inj_wait_launch_s * 1000 / POLL_MS;
#ifdef M2INJ_PATCH
    pid_t patched = 0;
#endif
    for (int i = 0; (forever || i < iters) && !hooked; i++) {
        pid_t pid = find_game();
#ifdef M2INJ_PATCH
        if (pid > 0 && pid != patched) {
            if (!M2INJ_PATCH((int)pid)) {
                sleep_ms(POLL_MS);
                continue;
            }
            patched = pid;
        }
#endif
        const int t = pid > 0 ? try_install(pid, &data) : 0;
        if (t < 0) {
            out("this game is not the build these addresses were made for: nothing written\nm2inj: done\n");
            return 2;
        }
        if (t > 0)
            hooked = pid;
        else
            sleep_ms(POLL_MS);
        if (!forever && i % (8000 / POLL_MS) == (8000 / POLL_MS) - 1)
            out("...still watching for a fresh game launch (%ds)\n", (i + 1) * POLL_MS / 1000);
    }
    if (!hooked) {
        out("no game process became hookable in time\nm2inj: done\n");
        return 1;
    }
    out("waiting for the game's startup registration (up to %d s)...\n", WAIT_REG_S);
    struct reg_shared s;
    const int riters = WAIT_REG_S * 1000 / POLL_MS;
    /* the tile heap: right away (some consoles register within a second of launch, and the game's big block follows),
     * and again 3 s in, after the FPS unlocker's own write to the same places (it patches within ~0.2 s of launch). A
     * second pass on an already lowered heap changes nothing (tile_shrink's "already lowered" guard), and none is made
     * once the game has sized its block (tile_block_sized). */
    const int tile_on = reserve_mib() != 0; /* a Pro / reserve 0: no passes, no stops, no wait */
    if (!tile_on)
        out("tile heap: unchanged (reserve 0: %s)\n", console_is_pro() ? "a PS5 Pro has room" : "GPU memory STOCK in the menu");
    (void)tile_shrink(hooked, data - VA_DATA, 0);
    int tile_done = !tile_on;
    for (int i = 0; i < riters; i++) {
        if (!proc_alive(hooked)) {
            out("the game process ended before registering\nm2inj: done\n");
            return 1;
        }
        rd(hooked, data, &s, sizeof(s));
        if (!tile_done && i * POLL_MS >= 3000) {
            tile_done = 1;
            (void)tile_shrink(hooked, data - VA_DATA, 1);
        }
        if (s.seen_calls > 0)
            break;
        sleep_ms(POLL_MS);
        if (i % (8000 / POLL_MS) == (8000 / POLL_MS) - 1)
            out("...hooked pid %d, waiting for its registration (%ds)\n", hooked, (i + 1) * POLL_MS / 1000);
    }
    if (!tile_done && proc_alive(hooked)) {
        /* registered before the 3 s pass: still give the FPS unlocker's write its second look */
        sleep_ms(3000);
        (void)tile_shrink(hooked, data - VA_DATA, 1);
    }
    rd(hooked, data, &s, sizeof(s));
    out("seen_calls %lu\n", (unsigned long)s.seen_calls);
    if (s.seen_calls == 0) {
        out("the game did not call RegisterBuffers2 within the window (or it registered before we hooked). The hook is\n");
        out("resident; if the game is displaying, it already registered and we lost the race -> need the static approach.\n");
        out("m2inj: done\n");
        return 1;
    }
    out("game call: handle %#lx set %lu start %lu count %lu attr %#lx; game buffers %#lx %#lx\n", (unsigned long)s.last[0],
        (unsigned long)s.last[1], (unsigned long)s.last[2], (unsigned long)s.last[3], (unsigned long)s.last[4],
        (unsigned long)s.game_bufs[0], (unsigned long)s.game_bufs[1]);
    for (unsigned i = 0; i < g_nbuf(); i++)
        out("  our buf[%u] alloc_rc %ld phys %#lx map_rc %ld virt %#lx\n", i, (long)s.alloc_rc[i],
            (unsigned long)s.buf_phys[i], (long)s.map_rc[i], (unsigned long)s.buf_virt[i]);
    out("game record dump (first 96 bytes of its buffer array, as u64):\n");
    for (int i = 0; i < 12; i += 4)
        out("  [%2d] %#018lx %#018lx %#018lx %#018lx\n", i, (unsigned long)s.raw_rec[i],
            (unsigned long)s.raw_rec[i + 1], (unsigned long)s.raw_rec[i + 2], (unsigned long)s.raw_rec[i + 3]);
    out("module region (pre-allocated early, mem_type %lu): virt %#lx bytes %#lx alloc_rc %#lx map_rc %#lx\n",
        (unsigned long)s.mod_mem_type, (unsigned long)s.mod_region, (unsigned long)s.mod_region_bytes,
        (unsigned long)(uint64_t)s.mod_alloc_rc, (unsigned long)(uint64_t)s.mod_map_rc);
    /* sceKernelAvailableDirectMemorySize(start, end, align, &phys, &size): the hooks pass the out
     * pointers in the opposite order, so the names are swapped - avail_size holds where the largest free run
     * starts and avail_phys how long it is (it starts right after our buffers and ends at dms). */
    out("dms probe: dms %#llx (%lld MiB) avail_rc %#lx; largest free run after our buffers: at phys %#llx, %#llx bytes "
        "(%lld MiB)\n",
        (unsigned long long)s.dms, (long long)(s.dms >> 20), (unsigned long)(uint64_t)s.avail_rc,
        (unsigned long long)s.avail_size, (unsigned long long)s.avail_phys, (long long)(s.avail_phys >> 20));
    out("top placement: top_use %#llx; pool at %#llx phys %#llx\n", (unsigned long long)s.top_use,
        (unsigned long long)s.pool_base, (unsigned long long)s.pool_phys);
    out("second-allocator hook: installed %lu got2 %#lx -> hook2 %#lx (fn %#llx, mprotect %#lx)\n",
        (unsigned long)s.h2_installed, (unsigned long)s.got2, (unsigned long)s.hook2_addr,
        (unsigned long long)s.fn_alloc2, (unsigned long)s.fn_mprotect);
    out("device-memory pool (early, type %d): base %#lx bytes %#lx alloc_rc %#lx map_rc %#lx\n", MOD_POOL_TYPE,
        (unsigned long)s.pool_base, (unsigned long)s.pool_bytes, (unsigned long)(uint64_t)s.pool_alloc_rc,
        (unsigned long)(uint64_t)s.pool_map_rc);
    out("combined registration: count %lu, rc %#lx (%ld)%s%s\n", (unsigned long)s.final_count,
        (unsigned long)(uint64_t)s.expand_rc, (long)s.expand_rc, s.fallback ? "  [fell back to the game's own call]" : "",
        s.mirror_rec ? "  [mirror_rec: our record copies the game's]" : "");
    if (s.expanded)
        out("SUCCESS: %lu buffers registered in one call; our %u are at indices %lu..%lu. We can flip them for generated "
            "frames.\n",
            (unsigned long)s.final_count, g_nbuf(), (unsigned long)s.our_start,
            (unsigned long)(s.our_start + g_nbuf() - 1));
    else
        out("combined call refused (game still has its own buffers via fallback). Next: vary our buffer memory type.\n");
    out("m2inj: done\n");
    return 0;
}
