/* menu_fps.h - the pause and map menus' frame rate (the Tuning page's Menus row): when the game is in a menu, and how
 * many vblanks a frame takes there. Pure logic, no console code (host test: tests/run_menu_fps_test.sh); the module's
 * side is menu_fps_poll in loop_label_inline.inc.
 *
 * In a pause or map menu the game draws no 3D frame: its upscaler is not called while its flips go on. Seen from the
 * twice-a-second switches poll: a menu after MENU_STILL_POLLS polls in a row with at least MENU_MIN_FLIPS flips and no
 * 3D frame (~1 s: a cut or a short black frame between scenes is not one), back at the first poll with
 * MENU_BACK_CALLS 3D frames or more (a frame or two of the world behind a menu is not the game). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MENU_STILL_POLLS 2
#define MENU_MIN_FLIPS 5 /* in a poll: the game is flipping, not stopped or loading in the dark */
#define MENU_BACK_CALLS 3

struct menu_fps_state {
    bool fast; /* in a menu, at the row's rate */
    int still; /* polls in a row that looked like a menu */
};

/* one poll: on = the row is on and frame generation runs; d3d, dflips = 3D frames (upscaler calls) and flips since the
 * last poll. Returns the new state's fast. */
static inline bool menu_fps_step(struct menu_fps_state *st, bool on, uint64_t d3d, uint64_t dflips)
{
    if (!on)
        st->fast = false, st->still = 0;
    else if (!st->fast)
    {
        st->still = d3d == 0 && dflips >= MENU_MIN_FLIPS ? st->still + 1 : 0;
        st->fast = st->still >= MENU_STILL_POLLS;
    }
    else if (d3d >= MENU_BACK_CALLS)
        st->fast = false, st->still = 0;
    return st->fast;
}

/* vblanks a frame in a menu: the row's rate rounded to whole vblanks of the screen (hz), at least one, and never fewer
 * than the game's own frame needs (game_vb: a stock 1/30 s step keeps the game's pace) */
static inline uint64_t menu_fps_vblanks(double hz, uint32_t fps, uint64_t game_vb)
{
    uint64_t k = hz > 0.0 && fps ? (uint64_t)(hz / (double)fps + 0.5) : 1u;
    if (k < 1u)
        k = 1u;
    return k > game_vb ? k : game_vb;
}
