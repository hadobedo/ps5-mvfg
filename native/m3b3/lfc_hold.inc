/* lfc_hold.inc (included by loop_label_inline.inc) - the handshake with ps5-vrr-unlock's LFC (vrr-on.elf, its
 * src/lfc/fghold.h). Below the screen's VRR range LFC pins the display's refresh (the range's MIN = MAX); a refresh
 * measured then (measure_refresh) reads the pinned rate - ~60 Hz on a 120 Hz output - and frame generation keeps one
 * generated frame for the session. So:
 *  - LFC_HOLD_DIR (a folder) is there from just before a measurement until it is done. A count: the bring-up's hold and
 *    the re-measure's (menu.inc, hz_remeasure_in) overlap. LFC stands down while it is there, with the range back.
 *  - LFC_ACTIVE_FILE is there while LFC is armed for the game (LFC touches it about once a second). A measurement waits
 *    for it to go, LFC_WAIT_MS at most from the hold's start, then measures anyway and says so in the log.
 * Without vrr-on nothing waits: the file is not there. The launcher (ps5fg_auto.c) writes its pid to
 * /data/ps5-fg/state/lfc-handshake (LFC then stops reading its log) and clears a folder a crashed game left behind. */
#define LFC_HOLD_DIR "/data/ps5-fg/state/measuring"
#define LFC_ACTIVE_FILE "/data/ps5-vrr-unlock/lfc-active"
#define LFC_ACTIVE_FRESH_S 5 /* LFC touches it every second: older is one a crashed vrr-on left */
#define LFC_WAIT_MS 4000ull
static volatile int g_lfc_holds = 0;
static volatile uint64_t g_lfc_hold_t = 0; /* tsc() the hold began */

/* before the housekeeping thread runs (the bring-up) the folder is made / removed right here; then by that thread */
static void lfc_hold_write(bool on)
{
    if (g_hk_ok)
    {
        sw_set(LFC_HOLD_DIR, on);
        return;
    }
    if (on)
        (void)mkdir(LFC_HOLD_DIR, 0777);
    else
        (void)rmdir(LFC_HOLD_DIR);
    const int i = sw_find(LFC_HOLD_DIR);
    if (i >= 0)
        g_sw[i].on = on ? 1 : 0;
}
static void lfc_hold_begin(void)
{
    if (__atomic_fetch_add(&g_lfc_holds, 1, __ATOMIC_ACQ_REL) == 0)
    {
        g_lfc_hold_t = tsc();
        lfc_hold_write(true);
    }
}
static void lfc_hold_end(void)
{
    if (__atomic_sub_fetch(&g_lfc_holds, 1, __ATOMIC_ACQ_REL) == 0)
        lfc_hold_write(false);
}
/* LFC armed for the game? direct (the bring-up's thread): a stat, fresh files only; else the switch cache (the worker:
 * no /data I/O there; a stale file only costs the wait) */
static bool lfc_armed(bool direct)
{
    if (!direct)
        return sw_on(LFC_ACTIVE_FILE);
    struct stat st;
    if (stat(LFC_ACTIVE_FILE, &st) != 0)
        return false;
    const long age = (long)(time(nullptr) - st.st_mtime);
    return age > -LFC_ACTIVE_FRESH_S && age < LFC_ACTIVE_FRESH_S;
}
static bool lfc_wait_over(void)
{
    return TSC_NS(g_lfc_hold_t, tsc()) >= LFC_WAIT_MS * 1000000ull;
}
/* the bring-up, right before measure_refresh (lsfg_test.cpp): wait for LFC to stand down */
static void lfc_hold_wait(void)
{
    if (!lfc_armed(true))
        return;
    while (lfc_armed(true) && !lfc_wait_over())
        usleep(100000);
    flog("/data/ps5-fg/logs/ps5-worker.txt", "refresh: LFC (ps5-vrr-unlock) %s %llu ms after the hold\n",
         lfc_armed(true) ? "still armed - measured anyway" : "stood down",
         (unsigned long long)(TSC_NS(g_lfc_hold_t, tsc()) / 1000000ull));
}
