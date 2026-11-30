/* checks.inc (included by ps5fg.c) - the safety checks a build for other consoles needs (HANDOFF item 57).
 *  one_verify_game: called by m2inj (M2INJ_VERIFY) the moment the game is linked, BEFORE it writes anything: the
 *    game's code must hash to the build these addresses were made for (fingerprint.h from
 *    native/tools/eboot_fingerprint.py) and the code cave must still be empty. Read-only (mdbg). It reports which
 *    of the regions differs, so a mismatch says where. ONE_DIAG (build.sh DIAG=1, item 58) downgrades a fingerprint
 *    mismatch to a WARNING and also prints the differing bytes - to learn what a tester's build differs in. It does
 *    NOT loosen the per-write guards (m2inj's stub/GOT checks, m3b3c's SetFlip check, the world-wait apply-original
 *    and cave-empty checks, mvview's apply-original check); those stay hard, so nothing is written to a wrong site.
 *    The code cave must still be empty even under ONE_DIAG (a non-empty cave = a module already resident).
 *  tester_dll_ok (ONE_TESTER builds, which carry no Lossless.dll): the player's own Lossless.dll must be in
 *    /data/ps5-lsfg and be the version this was built and tested with. */
#include "fingerprint.h"
#if ONE_DIAG
#include "fingerprint_bytes.h" /* raw game bytes, git-ignored (eboot_fingerprint.py); diagnostic build only */
#endif

int one_verify_game(int pid, uintptr_t base);
int one_console_is_pro(void); /* part_m2inj.c */
/* A backport that leaves the PSSR availability check (region 2) as the game's own import stub: on a base PS5 it answers
 * "no PSSR" anyway, so the game uses the fallback upscaler like on the patched backport. Accepted only when this is the
 * one difference: region 2 holds exactly the original stub and the whole fingerprint is that variant's (seen on a base
 * PS5 on 8.00, and in PRs #5 and #7). Nothing is written to the game for it. */
static const uint8_t FP_PSSR_LIVE_STUB[16] = {0xff, 0x25, 0x0a, 0x33, 0x48, 0x01, 0x68, 0x06,
                                              0x01, 0x00, 0x00, 0xe9, 0x80, 0xef, 0xff, 0xff};
#define FP_HASH_PSSR_LIVE 0x86817823e4ec3798ull
int one_verify_game(int pid, uintptr_t base) {
    static uint8_t buf[0x1000];
    const size_t NREG = sizeof(FP_REGIONS) / sizeof(FP_REGIONS[0]);
    uint64_t h = 0xcbf29ce484222325ull;
    int mismatch = 0, pssr_live = 0;
#if ONE_DIAG
    uint32_t cum = 0; /* offset into FP_BYTES */
#endif
    for (size_t r = 0; r < NREG; r++) {
        const uint32_t n = FP_REGIONS[r].len; /* every region fits in one buf (<= 0xe00) */
        if (n > sizeof(buf) || rd((pid_t)pid, base + FP_REGIONS[r].va, buf, n) != 0) {
            out("game check: could not read the game's code at %#x\n", FP_REGIONS[r].va);
            return 0;
        }
        uint64_t rh = 0xcbf29ce484222325ull;
        for (uint32_t i = 0; i < n; i++) {
            rh = (rh ^ buf[i]) * 0x100000001b3ull;
            h = (h ^ buf[i]) * 0x100000001b3ull;
        }
        if (rh != FP_REGION_FNV[r]) {
            mismatch++;
            if (r == 2 && n == sizeof(FP_PSSR_LIVE_STUB) && memcmp(buf, FP_PSSR_LIVE_STUB, n) == 0)
                pssr_live = 1;
            out("game check: region %u at %#x (+%#x) differs\n", (unsigned)r, FP_REGIONS[r].va, n);
#if ONE_DIAG
            uint32_t d = 0;
            while (d < n && buf[d] == FP_BYTES[cum + d])
                d++;
            char exp[49], act[49];
            for (int k = 0; k < 16 && d + (uint32_t)k < n; k++) {
                snprintf(exp + k * 3, 4, "%02x ", FP_BYTES[cum + d + k]);
                snprintf(act + k * 3, 4, "%02x ", buf[d + k]);
            }
            out("  first differs at +%#x: expected %s| got %s\n", d, exp, act);
#endif
        }
#if ONE_DIAG
        cum += n;
#endif
    }
    int cave_ok = 1;
    for (size_t c = 0; c < sizeof(FP_CAVES) / sizeof(FP_CAVES[0]) && cave_ok; c++) {
        int first = -1;
        for (uint32_t off = 0; off < FP_CAVES[c].len && cave_ok; off += (uint32_t)sizeof(buf)) {
            const uint32_t left = FP_CAVES[c].len - off;
            const uint32_t n = left < sizeof(buf) ? left : (uint32_t)sizeof(buf);
            if (rd((pid_t)pid, base + FP_CAVES[c].va + off, buf, n) != 0) {
                cave_ok = 0;
                break;
            }
            if (first < 0)
                first = buf[0];
            for (uint32_t i = 0; i < n && cave_ok; i++)
                cave_ok = buf[i] == (uint8_t)first;
        }
        if (!cave_ok)
            out("game check: cave %#x +%#x is in use\n", FP_CAVES[c].va, FP_CAVES[c].len);
    }
    int fp_ok = h == FP_HASH && mismatch == 0;
    if (!fp_ok && mismatch == 1 && pssr_live && h == FP_HASH_PSSR_LIVE) {
        if (one_console_is_pro())
            out("game check: this backport leaves the PSSR check live, and on a PS5 Pro the game would use PSSR, not the\n"
                "  upscaler the frame generation reads: switch on \"PSSR off\" in the in-game menu's Game patches page\n"
                "  (L1 + R1 + touchpad) and start the game again, or use patches/PPSA38500.xml / pssroff.elf\n");
        else {
            fp_ok = 1;
            out("game check: the PSSR check is left live by this backport; a base PS5 answers \"no PSSR\", so that is fine\n");
        }
    }
    out("game check: code fingerprint %016lx (expected %016lx), %d region(s) differ, code cave %s\n",
        (unsigned long)h, (unsigned long)FP_HASH, mismatch, cave_ok ? "empty" : "NOT EMPTY");
#if ONE_DIAG
    if (!cave_ok) {
        out("game check: a module is already resident (cave not empty) -> refusing even in diagnostic mode\n");
        return 0;
    }
    if (!fp_ok)
        out("game check: DIAGNOSTIC BUILD - the code differs from the build this was made for, but continuing anyway.\n"
            "  The per-site guards still protect each write; the game may still crash on an unvalidated build.\n");
    else
        out("game check: the build this was made for\n");
    return 1;
#else
    const int ok = fp_ok && cave_ok;
    out("game check: %s\n", ok ? "the build this was made for" : "A DIFFERENT BUILD: not touching it");
    return ok;
#endif
}

#if ONE_TESTER && !ONE_NO_LSFG
#define DLL_PATH "/data/ps5-lsfg/Lossless.dll"
#define DLL_SIZE 7521280ull
#define DLL_FNV 0xf472bfac9b8e3813ull /* Lossless Scaling 3.2.2.0's Lossless.dll */
static int tester_dll_ok(void) {
    const int fd = open(DLL_PATH, O_RDONLY);
    if (fd < 0) {
        out("No Lossless.dll in /data/ps5-lsfg. Copy your own (Lossless Scaling 3.2.2.0, from its Steam folder) there "
            "over FTP, then send this again. Nothing done.\n");
        return 0;
    }
    static uint8_t buf[1 << 16];
    uint64_t h = 0xcbf29ce484222325ull, size = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        size += (uint64_t)n;
        for (ssize_t i = 0; i < n; i++)
            h = (h ^ buf[i]) * 0x100000001b3ull;
    }
    close(fd);
    if (size != DLL_SIZE || h != DLL_FNV) {
        out("This Lossless.dll (%lu bytes, id %016lx) is not the version this build was tested with (Lossless Scaling "
            "3.2.2.0: %lu bytes, id %016lx). Nothing done.\n",
            (unsigned long)size, (unsigned long)h, (unsigned long)DLL_SIZE, (unsigned long)DLL_FNV);
        return 0;
    }
    out("Lossless.dll: Lossless Scaling 3.2.2.0, OK\n");
    return 1;
}
#endif
