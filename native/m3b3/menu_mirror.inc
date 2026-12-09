/* menu_mirror.inc (included by menu.inc, before menu_poll) - the phone mirrors this menu (2026-12, AI-assisted;
 * owner, through the FM thread: the phone's Frame Gen app renders MVFG's own menu instead of rows of its own; every
 * switch rule stays here). The worker (menu_poll), whether the in-game menu is open or not:
 *
 *  - /data/ps5-fg/menu/model.txt: the pages and rows exactly as the menu shows them now (md_build_pages), written
 *    whenever its text changes, at most 4 times a second (a .tmp file, then rename). UTF-8, one record a line, fields
 *    separated by one TAB; in text fields a TAB never appears, a newline is the two characters \n and a backslash \\:
 *      M  v=1  seq=<n>  ack=<cmd seq>  res=<ok|nochange|greyed|hidden|unknown|bad|none>  build=<tag>  open=<0|1>
 *         up=<s since the module started>   (t92: the file is rewritten at least every 5 s; older than ~15 s = no MVFG)
 *      P  <page>  <title>                       pages 0 main, 1 tuning, 2 game patches, 4 upscaling (3, the XML page:
 *                                               not exported yet)
 *      R  <page>  <row-id>  <flags>  <cur>  <npick>  <label>  <val0>|<val1>|...
 *            flags: '-' or any of g greyed, n applies at the next launch, l applies at once, a action / sub-page
 *            row, i info row. cur: the value shown (an index into the values; for a sub-page row the page it opens,
 *            -1 otherwise). npick: the values a press steps through; a value past them (OTHER, CUSTOM) is shown only.
 *      H  <page>  <row-id>  <help>
 *      B  <banner>                              the status banner while it shows (its lines joined by \n), else empty
 *  - /data/ps5-fg/menu/cmd, one line, written by the phone (atomically):
 *      seq=<n> step <row-id> <+1|-1>     as Left / Right on that row
 *      seq=<n> set <row-id> <value>      straight to that value (a value Left / Right would skip is refused)
 *    fields split by spaces or TABs. A seq equal to the last one applied is ignored (the phone: any other number,
 *    e.g. the model's ack + 1); the cmd file found at launch is taken as applied. It goes through menu_pick, the
 *    menu's own Left / Right path (side effects, banners, the switches written by menu_poll), under the pad hook's
 *    lock; the row must be on a page now (not greyed). The model then carries ack=<n> and res. */

#define MM_DIR "/data/ps5-fg/menu"
#define MM_MODEL MM_DIR "/model.txt"
#define MM_CMD MM_DIR "/cmd"
#ifndef MM_BUILD
#define MM_BUILD "test32"
#endif

/* the rows' stable names, by IT_* (menu_draw.h) */
static const char *const MM_SLUG[IT_COUNT] = {
    "preset", "mode", "gen", "rcas", "color", "tuning", "patches", "hud", "uimask", "scene", "guard", "flow",
    "lsfghdr", "save", "overlay", "blur", "skipintro", "weather", "res", "auto", "xml", "output", "render", "upscale",
    "upscaler", "antilag", "taamode", "ulkeep", "lodbias", "fov", "wstory", "lightgfx", "timing", "graph", "progfx",
    "gfxtab"};
static_assert(IT_COUNT == 36, "menu_mirror.inc: a row was added - give it a slug in MM_SLUG");
static const int MM_PAGES[4] = {0, 1, 2, 4};
static const char *const MM_TITLE[MD_PAGES] = {"Frame gen", "Tuning", "Game patches", "Your XML patches", "Upscaling"};

static uint64_t g_mm_ack = 0;
static bool g_mm_ack_set = false;
static const char *g_mm_res = "none";
static uint64_t g_mm_seq = 0, g_mm_next_t = 0, g_mm_cmd_t = 0, g_mm_reread_t = 0;
static char g_mm_buf[32768], g_mm_last[32768];
static size_t g_mm_len = 0;

static bool mm_has(const char *h, const char *needle) /* case-insensitive */
{
    const size_t n = strlen(needle);
    for (; h && *h; h++)
        if (strncasecmp(h, needle, n) == 0)
            return true;
    return false;
}
static void mm_put(const char *fmt, ...)
{
    if (g_mm_len >= sizeof(g_mm_buf) - 1)
        return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(g_mm_buf + g_mm_len, sizeof(g_mm_buf) - g_mm_len, fmt, ap);
    va_end(ap);
    if (n > 0)
        g_mm_len = g_mm_len + (size_t)n < sizeof(g_mm_buf) ? g_mm_len + (size_t)n : sizeof(g_mm_buf) - 1;
}
static void mm_text(const char *t) /* a text field: \n, \\ escaped, TAB as a space */
{
    for (; t && *t && g_mm_len < sizeof(g_mm_buf) - 3; t++)
    {
        if (*t == '\n')
            g_mm_buf[g_mm_len++] = '\\', g_mm_buf[g_mm_len++] = 'n';
        else if (*t == '\\')
            g_mm_buf[g_mm_len++] = '\\', g_mm_buf[g_mm_len++] = '\\';
        else if (*t == '\t' || *t == '\r')
            g_mm_buf[g_mm_len++] = ' ';
        else if (*t == '|')
            g_mm_buf[g_mm_len++] = '/';
        else
            g_mm_buf[g_mm_len++] = *t;
    }
    g_mm_buf[g_mm_len] = 0;
}

/* the body (everything but the M line), under the pad hook's lock */
static void mm_build_body(void)
{
    g_mm_len = 0;
    g_mm_buf[0] = 0;
    for (int k = 0; k < 4; k++)
    {
        const int page = MM_PAGES[k];
        mm_put("P\t%d\t%s\n", page, MM_TITLE[page]);
        int count = 0;
        const md_item *items = md_page_items(page, &count);
        for (int i = 0; i < count && i < MD_MAX_ITEMS; i++)
        {
            const int id = g_md_rowid[page][i];
            if (id < 0 || id >= IT_COUNT)
                continue;
            const md_item &it = items[i];
            char fl[8];
            int f = 0;
            if (it.greyed)
                fl[f++] = 'g';
            if (it.nvals == 0)
                fl[f++] = it.info ? 'i' : 'a';
            else if (mm_has(it.help, "at once"))
                fl[f++] = 'l';
            else if (mm_has(it.help, "next launch") || mm_has(it.help, "restart"))
                fl[f++] = 'n';
            if (!f)
                fl[f++] = '-';
            fl[f] = 0;
            int cur = it.nvals ? g_ival[id] : -1;
            if (it.nvals == 0)
                cur = id == IT_TUNING ? 1 : id == IT_PATCHES ? 2 : id == IT_UPSCALE ? 4 : id == IT_XML ? 3 : -1;
            mm_put("R\t%d\t%s\t%s\t%d\t%d\t", page, MM_SLUG[id], fl, cur, it.nvals);
            mm_text(it.label);
            mm_put("\t");
            for (int v = 0; v < MD_MAX_VALS && (v < it.nvals || (v == it.nvals && it.vals[v])); v++)
            {
                if (!it.vals[v])
                    break;
                if (v)
                    mm_put("|");
                mm_text(it.vals[v]);
            }
            mm_put("\nH\t%d\t%s\t", page, MM_SLUG[id]);
            mm_text(it.help);
            mm_put("\n");
        }
    }
    mm_put("B\t");
    if (menu_note_on())
    {
        mm_text(g_note[0]);
        for (int l = 1; l < 3; l++)
            if (g_note[l][0])
                mm_put("\\n"), mm_text(g_note[l]);
    }
    mm_put("\n");
}

/* a row by its slug, on a page now: its item (false: not shown) */
static bool mm_find(const char *slug, int *id_out, const md_item **it_out)
{
    int id = -1;
    for (int i = 0; i < IT_COUNT && id < 0; i++)
        if (strcmp(MM_SLUG[i], slug) == 0)
            id = i;
    *id_out = id;
    if (id < 0)
        return false;
    for (int k = 0; k < 4; k++)
    {
        const int row = md_row_of(MM_PAGES[k], id);
        if (row >= 0)
        {
            int count = 0;
            const md_item *items = md_page_items(MM_PAGES[k], &count);
            if (row < count)
            {
                *it_out = &items[row];
                return true;
            }
        }
    }
    return false;
}

static void mm_cmd_poll(bool mopen, uint64_t now)
{
    char line[160];
    const ssize_t n = menu_read_file(MM_CMD, line, sizeof(line));
    if (n <= 0)
        return;
    unsigned long long seq = 0;
    char verb[16] = "", slug[32] = "";
    int arg = 0;
    const int got = sscanf(line, "seq=%llu %15s %31s %d", &seq, verb, slug, &arg);
    if (got < 1)
        return;
    if (!g_mm_ack_set) /* the file found at launch: already applied */
    {
        g_mm_ack = seq, g_mm_ack_set = true;
        return;
    }
    if (seq == g_mm_ack)
        return;
    g_mm_ack = seq;
    const char *res = "bad";
    if (got == 4 && (strcmp(verb, "step") == 0 || strcmp(verb, "set") == 0))
    {
        mpad_lock();
        /* closed: the rows from the switches as they are now first (as when the menu opens, TEST 5S) */
        if (!mopen && g_menu_values == g_menu_values_applied && g_menu_style_req == g_menu_style_done)
        {
            menu_read_values();
            menu_refresh();
        }
        int id = -1;
        const md_item *it = nullptr;
        if (!mm_find(slug, &id, &it))
            res = id < 0 ? "unknown" : "hidden";
        else if (it->greyed || it->nvals < 2)
            res = "greyed";
        else
        {
            const int before = g_ival[id];
            const bool step = verb[1] == 't';
            const bool ok = menu_pick(id, *it, step ? (arg < 0 ? -1 : 1) : 0, step ? -1 : arg, now);
            res = !ok ? "nochange" : g_ival[id] != before || id == IT_PRESET ? "ok" : "nochange";
        }
        mpad_unlock();
    }
    g_mm_res = res;
    flog("/data/ps5-fg/logs/ps5-worker.txt", "menu mirror: cmd %llu %s %s %d -> %s\n", seq, verb, slug, arg, res);
}

static void mm_poll(bool mopen)
{
    const uint64_t now = tsc();
    if (g_mm_cmd_t && now < g_mm_cmd_t)
        return;
    g_mm_cmd_t = now + NS_TO_TSC(250000000ull);
    static bool dir_made = false;
    if (!dir_made)
        (void)mkdir(MM_DIR, 0777), dir_made = true;
    mm_cmd_poll(mopen, now);
    /* closed: a switch written from outside (FTP, the phone's old rows) shows up in the model within 2 s */
    if (!mopen && now >= g_mm_reread_t)
    {
        g_mm_reread_t = now + NS_TO_TSC(2000000000ull);
        mpad_lock();
        if (g_menu_values == g_menu_values_applied && g_menu_style_req == g_menu_style_done)
        {
            menu_read_values();
            menu_refresh();
        }
        mpad_unlock();
    }
    if (now < g_mm_next_t)
        return;
    mpad_lock();
    mm_build_body();
    mpad_unlock();
    static uint64_t ack_written = ~0ull;
    static const char *res_written = nullptr;
    static int open_written = -1;
    static uint64_t hb_t = 0; /* t92: rewritten at least every 5 s (up= moves), so the phone can tell a live MVFG from a
                               * model.txt left by an earlier session */
    if (g_mm_len == strlen(g_mm_last) && memcmp(g_mm_buf, g_mm_last, g_mm_len) == 0 && ack_written == g_mm_ack &&
        res_written == g_mm_res && open_written == (int)mopen && now < hb_t)
        return;
    hb_t = now + NS_TO_TSC(5000000000ull);
    memcpy(g_mm_last, g_mm_buf, g_mm_len + 1);
    ack_written = g_mm_ack, res_written = g_mm_res, open_written = mopen;
    g_mm_next_t = now + NS_TO_TSC(250000000ull);
    char head[160];
    const int hn = snprintf(head, sizeof(head), "M\tv=1\tseq=%llu\tack=%llu\tres=%s\tbuild=%s\topen=%d\tup=%llu\n",
                            (unsigned long long)++g_mm_seq, (unsigned long long)g_mm_ack, g_mm_res, MM_BUILD, mopen ? 1 : 0,
                            (unsigned long long)(ev_ms() / 1000ull));
    const int fd = open(MM_MODEL ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return;
    bool ok = write(fd, head, (size_t)hn) == hn;
    ok = ok && write(fd, g_mm_buf, g_mm_len) == (ssize_t)g_mm_len;
    close(fd);
    if (ok)
        rename(MM_MODEL ".tmp", MM_MODEL);
}
/* the housekeeping thread's call (loop_label_inline.inc hk_thread), once menu_poll has handed it over */
static void mm_hk_poll(void) { mm_poll(g_menu_open); }
