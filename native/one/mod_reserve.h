/* mod_reserve.h - the game's code padding that other mods claim, by their own settings (fork, 2026-12-01).
 *
 * cave.inc places frame generation's code around what is already written when the launch hook goes in. Other mods may
 * write later: VI-Patch's payload patches at the same launch (whoever comes second overwrote the other - our launch hook
 * landed on its FOV / Weather fix / gyro aim code), and its in-game menu switches some features on mid-session. So
 * their pieces are taken from their own settings files instead of from what happens to be written yet:
 *  - VI-Patch (github.com/ZiZc3/VI-Patch, src/patches.h at a65de04): every feature set to 1 in /data/vi-patch/vipatch.txt,
 *    and always (when VI-Patch is installed) the ones its in-game menu can switch on live: Gyro aim, No Bloom, Ultrawide.
 *  - ViceTuner v2 (github.com/HSgod/ps5-fpsunlocker-gta6 v2.1.1, src/offsets.h; GTAVI Unlock FPS renamed): its five
 *    fixed pieces, always (its Web UI switches them on live). Its own frame generation and VRR LFC (fg / lfc) go at
 *    the end of one of the game's own modules (libc.prx and others), else anywhere free in the eboot padding: no fixed
 *    place to keep, and each side only writes into bytes that are still free.
 *  - GTAVI Unlock FPS v1.3x (the same project before v2, without /data/vicetuner): its 120 Hz hook unless
 *    refresh_hz=60, and its frame generation's code area with fg_probe=1 / fg=1.
 * Generated from VI-Patch's patches.h: the lines of each feature overlapping the padding (Custom radio: its whole cave, and its inject-mode radio code: icon hook, no-song-line cave,
 * wave-player cave, written once the radio list is stable). */
#pragma once
#include <stdint.h>

static const struct {
    const char *feature; /* the key in vipatch.txt */
    uint32_t va, len;
} MR_VIPATCH[] = {
    {"First person", 0x8f692e0u, 156u},
    {"No Bloom", 0x8f6bf00u, 90u},
    {"Freecam", 0x8f6b000u, 945u},
    {"Gyro aim", 0x8f6a600u, 512u},
    {"Gyro aim", 0x8f6a800u, 512u},
    {"Gyro aim", 0x8f6aa00u, 351u},
    {"Gyro aim", 0x8f6bc00u, 450u},
    {"120 Hz", 0x8f6be00u, 240u},
    {"Custom radio", 0x8f6b400u, 1152u},
    {"Custom radio", 0x8f6ae70u, 312u},
    {"Custom radio", 0x8f6afe0u, 20u},
    {"Custom radio", 0x8f6b9a0u, 591u},
    {"Weather fix", 0x8f6a400u, 506u},
    {"No clothing", 0x8f69580u, 378u},
    {"No clothing", 0x8f69800u, 893u},
    {"No clothing", 0x8f6a000u, 501u},
    {"No clothing", 0x8f6a39eu, 88u},
    {"No clothing", 0x8f6ae00u, 109u},
    {"Mandy replaces Lucia", 0x8f69700u, 233u},
    {"Mandy replaces Lucia", 0x8f6ac00u, 286u},
    {"Mandy replaces Lucia", 0x8f69b80u, 1127u},
    {"Vicky replaces Lucia", 0x8f69700u, 233u},
    {"Vicky replaces Lucia", 0x8f6ac00u, 286u},
    {"Vicky replaces Lucia", 0x8f69b80u, 1127u},
    {"Unlock hidden settings", 0x8f69400u, 331u},
    {"Unlock hidden settings", 0x8f6b880u, 79u},
    {"Unlock hidden settings", 0x8f6954cu, 49u},
    {"Unlock hidden settings", 0x8f6b8d0u, 129u},
    {"Unlock hidden settings", 0x8f6b954u, 62u},
    {"Ultrawide 21:9", 0x8f6a220u, 76u},
    {"Ultrawide 32:9", 0x8f6a220u, 76u},
    {"FOV", 0x8f6a270u, 302u},
    {"FOV", 0x8f6bfa8u, 80u},
};
#define MR_NVIPATCH (sizeof(MR_VIPATCH) / sizeof(MR_VIPATCH[0]))
/* VI-Patch features its in-game menu can switch on mid-session: reserved whenever VI-Patch is installed */
static const char *const MR_VIPATCH_LIVE[] = {"Gyro aim", "No Bloom", "Ultrawide 21:9", "Ultrawide 32:9"};
#ifndef MR_VIPATCH_CFG /* the host test (tests/cave_inc_test.c) points these at its own files */
#define MR_VIPATCH_CFG "/data/vi-patch/vipatch.txt"
#endif
#ifndef MR_UNLOCKER_CFG
#define MR_UNLOCKER_CFG "/data/gtavi-unlockfps/fps.txt" /* v1.3x; v2 migrates it and leaves it in place */
#endif
#ifndef MR_VICETUNER_CFG
#define MR_VICETUNER_CFG "/data/vicetuner/config.txt" /* v2 */
#endif
/* ViceTuner v2's pieces in the eboot padding (src/offsets.h), one after the other: 0x8f6a800..0x8f6a9b8 */
static const struct {
    const char *what;
    uint32_t va, len;
} MR_VICETUNER[] = {
    {"Timecycle (Visuals) hook", 0x8f6a800u, 160u},
    {"Camera FOV hook", 0x8f6a8b0u, 43u},
    {"Ultrawide aspect hook", 0x8f6a8e0u, 28u},
    {"120 Hz hook", 0x8f6a900u, 111u},
    {"Weather fix", 0x8f6a970u, 72u},
};
#define MR_NVICETUNER (sizeof(MR_VICETUNER) / sizeof(MR_VICETUNER[0]))
#define MR_UNLOCKER_120 0x8f69500u /* its sceVideoOutOpen wrapper (111 bytes; it scans 0x8f68000..0x8f6a000 if taken) */
#define MR_UNLOCKER_120_LEN 0x70u
#define MR_UNLOCKER_FG 0x8f69600u  /* its frame generation code area, to 0x8f6a000 */
#define MR_UNLOCKER_FG_LEN 0xa00u
