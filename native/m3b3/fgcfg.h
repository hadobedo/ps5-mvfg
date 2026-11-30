/* fgcfg.h - one settings file for the frame generation, /data/ps5-mvfg/config.ini.
 *
 *   # comments start with # or ;
 *   mvfg = on                 # motion-vector frame generation (off: Lossless Scaling)
 *   hud_mask = on
 *   transition_permille = 120
 *
 * Values: on/off, yes/no, true/false, or a number. The file is read again whenever its modification time changes, so a
 * change applies live (the switches are polled twice a second). A key the file does not set falls back to the switch
 * this repo used before (a file or directory /data/ps5-fg-<name>), so existing setups keep working.
 * Used by the in-game module (C++) and the payload (C). Header-only: each user gets its own copy of the cache. */
#pragma once
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifndef FGCFG_PATH
#define FGCFG_PATH "/data/ps5-mvfg/config.ini"
#endif
#define FGCFG_MAX 64

struct fgcfg_entry
{
    char key[40];
    int value;
};
static struct fgcfg_entry g_fgcfg[FGCFG_MAX];
static int g_fgcfg_n = 0;
static long long g_fgcfg_mtime = -1;

__attribute__((unused)) static int fgcfg_value(const char *v, int *out)
{
    if (!strcmp(v, "on") || !strcmp(v, "yes") || !strcmp(v, "true"))
        return *out = 1, 1;
    if (!strcmp(v, "off") || !strcmp(v, "no") || !strcmp(v, "false"))
        return *out = 0, 1;
    int sign = 1, n = 0, digits = 0;
    if (*v == '-')
        sign = -1, v++;
    for (; *v >= '0' && *v <= '9'; v++, digits++)
        n = n * 10 + (*v - '0');
    if (!digits || *v)
        return 0;
    return *out = sign * n, 1;
}

__attribute__((unused)) static void fgcfg_reload(void)
{
    struct stat st;
    if (stat(FGCFG_PATH, &st) != 0)
    {
        g_fgcfg_n = 0;
        g_fgcfg_mtime = -1;
        return;
    }
    const long long mt = (long long)st.st_mtime * 1000000000ll + (long long)st.st_mtim.tv_nsec;
    if (mt == g_fgcfg_mtime)
        return;
    g_fgcfg_mtime = mt;
    g_fgcfg_n = 0;
    FILE *f = fopen(FGCFG_PATH, "r");
    if (!f)
        return;
    char line[160];
    while (g_fgcfg_n < FGCFG_MAX && fgets(line, sizeof(line), f))
    {
        char *c = strpbrk(line, "#;\r\n");
        if (c)
            *c = 0;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k == ' ' || *k == '\t')
            k++;
        while (*v == ' ' || *v == '\t')
            v++;
        for (char *e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); *--e = 0)
            ;
        for (char *e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); *--e = 0)
            ;
        int val = 0;
        if (!*k || strlen(k) >= sizeof(g_fgcfg[0].key) || !fgcfg_value(v, &val))
            continue;
        strcpy(g_fgcfg[g_fgcfg_n].key, k);
        g_fgcfg[g_fgcfg_n].value = val;
        g_fgcfg_n++;
    }
    fclose(f);
}

/* the key's value, or def when the file does not set it */
__attribute__((unused)) static int fgcfg_int(const char *key, int def)
{
    fgcfg_reload();
    for (int i = 0; i < g_fgcfg_n; i++)
        if (!strcmp(g_fgcfg[i].key, key))
            return g_fgcfg[i].value;
    return def;
}
__attribute__((unused)) static int fgcfg_bool(const char *key, int def) { return fgcfg_int(key, def) != 0; }
/* the old switch: a file or directory /data/ps5-fg-<name> */
__attribute__((unused)) static int fgcfg_legacy(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}
/* the old number files (/data/ps5-fg-transition, /data/ps5-fg-reserve-mb.txt): their number, or def */
__attribute__((unused)) static int fgcfg_legacy_int(const char *path, int def)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1)
        v = def;
    fclose(f);
    return v;
}
