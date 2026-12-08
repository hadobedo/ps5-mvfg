/* Host test for menu_fps.h: when the game is in a pause or map menu, and the vblanks a frame takes there.
 *   bash native/m3b3/tests/run_menu_fps_test.sh */
#include <stdio.h>

#include "../menu_fps.h"

static int g_fail;
#define CHECK(c, ...)                                                                                                   \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

int main(void) {
    struct menu_fps_state st = {false, 0};

    /* gameplay at 30 real fps: 15 3D frames and 15 flips a poll - never a menu */
    for (int i = 0; i < 10; i++)
        CHECK(!menu_fps_step(&st, true, 15, 15), "gameplay poll %d", i);

    /* a menu: no 3D frame, the flips go on - one poll is not enough, the second is */
    CHECK(!menu_fps_step(&st, true, 0, 15), "one still poll: not yet");
    CHECK(menu_fps_step(&st, true, 0, 15), "two still polls: a menu");
    /* the world behind the menu for a frame or two: still the menu */
    CHECK(menu_fps_step(&st, true, 2, 60), "two 3D frames: still the menu");
    CHECK(menu_fps_step(&st, true, 0, 60), "still the menu");
    /* back in the game */
    CHECK(!menu_fps_step(&st, true, 3, 40), "three 3D frames: back");
    CHECK(st.still == 0, "the count starts again");

    /* a cut or a short black frame between scenes (one still poll) does not count, and breaks a run */
    CHECK(!menu_fps_step(&st, true, 0, 15), "one still poll");
    CHECK(!menu_fps_step(&st, true, 12, 15), "3D again");
    CHECK(!menu_fps_step(&st, true, 0, 15), "one still poll again: the count started over");

    /* no flips (stopped, or loading in the dark): not a menu */
    st = (struct menu_fps_state){false, 0};
    for (int i = 0; i < 5; i++)
        CHECK(!menu_fps_step(&st, true, 0, MENU_MIN_FLIPS - 1), "too few flips, poll %d", i);

    /* the row OFF (or frame generation stopped): never, and turning it off in a menu leaves it at once */
    st = (struct menu_fps_state){false, 0};
    for (int i = 0; i < 5; i++)
        CHECK(!menu_fps_step(&st, false, 0, 30), "row off, poll %d", i);
    CHECK(!menu_fps_step(&st, true, 0, 30) && menu_fps_step(&st, true, 0, 30), "row on: a menu");
    CHECK(!menu_fps_step(&st, false, 0, 30) && st.still == 0, "row off in a menu: out at once");

    /* vblanks a frame: the row's rate in whole vblanks */
    CHECK(menu_fps_vblanks(119.88, 120, 0) == 1, "120 at 119.88 Hz: every vblank");
    CHECK(menu_fps_vblanks(119.88, 60, 0) == 2, "60 at 119.88 Hz: two");
    CHECK(menu_fps_vblanks(120.0, 60, 0) == 2, "60 at 120 Hz: two");
    CHECK(menu_fps_vblanks(59.94, 60, 0) == 1, "60 at 59.94 Hz: every vblank");
    CHECK(menu_fps_vblanks(59.94, 120, 0) == 1, "120 at 60 Hz: the screen's rate");
    CHECK(menu_fps_vblanks(100.0, 60, 0) == 2, "60 at 100 Hz: two (50 fps, not faster than asked)");
    /* never fewer than the game's frame needs: a stock 1/30 s step keeps 30 */
    CHECK(menu_fps_vblanks(59.94, 60, 2) == 2, "stock step at 60 Hz: two");
    CHECK(menu_fps_vblanks(119.88, 120, 4) == 4, "stock step at 120 Hz: four");
    /* nothing measured: one */
    CHECK(menu_fps_vblanks(0.0, 60, 0) == 1, "no refresh: one");
    CHECK(menu_fps_vblanks(60.0, 0, 0) == 1, "no rate: one");

    printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
