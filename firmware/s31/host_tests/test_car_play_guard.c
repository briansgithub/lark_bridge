#include "car_play_guard.h"

#include <stdio.h>

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            return 1;                                                              \
        }                                                                          \
    } while (0)

int main(void)
{
    uint32_t age = 0U;

    /* No end recorded yet: every key goes to the phone. */
    CHECK(!car_play_guard_drop(0U, true, 1000U, &age));

    /* Music off before: the car's Plays at +2.5, +7.5 and +13 s are dropped. */
    uint32_t off = car_play_guard_pack(100000U, false);
    CHECK(car_play_guard_drop(off, true, 102500U, &age));
    CHECK(age == 2500U);
    CHECK(car_play_guard_drop(off, true, 107500U, NULL));
    CHECK(car_play_guard_drop(off, true, 113000U, NULL));
    /* The window ends at 15 s: a press after it is the driver's own. */
    CHECK(car_play_guard_drop(off, true, 114999U, NULL));
    CHECK(!car_play_guard_drop(off, true, 115000U, NULL));
    CHECK(!car_play_guard_drop(off, true, 120000U, &age));
    CHECK(age == 20000U);

    /* Only Play: Pause and the rest always go through. */
    CHECK(!car_play_guard_drop(off, false, 102500U, NULL));

    /* Music on before: the car's Play resumes it. */
    uint32_t on = car_play_guard_pack(100000U, true);
    CHECK(!car_play_guard_drop(on, true, 102500U, NULL));

    /* The end time keeps its value up to the 2 dropped low bits. */
    uint32_t odd = car_play_guard_pack(100003U, false);
    CHECK(car_play_guard_drop(odd, true, 100003U, &age));
    CHECK(age == 3U);

    /* now_ms wraps past 2^32 inside the window. */
    uint32_t late = car_play_guard_pack(0xFFFFF000U, false);
    CHECK(car_play_guard_drop(late, true, 0x00000800U, &age));
    CHECK(age == 0x1800U);
    CHECK(!car_play_guard_drop(late, true, 0xFFFFF000U + CAR_PLAY_GUARD_MS, NULL));

    puts("car_play_guard: all passed");
    return 0;
}
