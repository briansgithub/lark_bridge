#include "car_play_guard.h"

#include <stdio.h>

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            return 1;                                                              \
        }                                                                          \
    } while (0)

/* Feed one Play (or other key) and keep the new state. */
static bool key(uint32_t *state, bool is_play, uint32_t now_ms, uint32_t *age_ms)
{
    car_play_guard_result_t r = car_play_guard_key(*state, is_play, now_ms);
    *state = r.next;
    if (age_ms != NULL) {
        *age_ms = r.age_ms;
    }
    return r.drop;
}

int main(void)
{
    uint32_t s;
    uint32_t age = 0U;

    /* No end recorded yet: every key goes to the phone. */
    s = 0U;
    CHECK(!key(&s, true, 1000U, &age));
    CHECK(s == 0U && age == 0U);

    /* Music off before: the CR-V's three presses (car 12-15 timing) are dropped, then the guard is
     * over and the driver's Play goes through at once. */
    s = car_play_guard_pack(100000U, false);
    CHECK(key(&s, true, 102620U, &age));
    CHECK(age == 2620U && car_play_guard_drops(s) == 1U);
    CHECK(key(&s, true, 107630U, &age));
    /* The new anchor is the dropped press, up to 15 ms early (low 4 bits dropped). */
    CHECK(age >= 5010U && age <= 5025U && car_play_guard_drops(s) == 2U);
    CHECK(key(&s, true, 112640U, NULL));
    CHECK(s == 0U);
    CHECK(!key(&s, true, 112900U, NULL));

    /* The first window: any Play before 4 s is dropped, a Play at 4 s is the driver's. */
    s = car_play_guard_pack(100000U, false);
    CHECK(key(&s, true, 100000U, NULL));
    s = car_play_guard_pack(100000U, false);
    CHECK(key(&s, true, 103999U, NULL));
    s = car_play_guard_pack(100000U, false);
    CHECK(!key(&s, true, 104000U, NULL));
    CHECK(s == 0U);

    /* The retry slot is 4.5 to 5.5 s after the previous dropped press (at 102608, a multiple of
     * 16 ms, so the anchor is exact). */
    s = car_play_guard_pack(100000U, false);
    CHECK(key(&s, true, 102608U, NULL));
    uint32_t after_one = s;
    CHECK(!key(&s, true, 102608U + 4499U, NULL)); /* the driver's, between the car's presses */
    CHECK(s == 0U);                               /* ...and it ends the guard */
    s = after_one;
    CHECK(key(&s, true, 102608U + 4500U, NULL));
    s = after_one;
    CHECK(key(&s, true, 102608U + 5499U, NULL));
    s = after_one;
    CHECK(!key(&s, true, 102608U + 5500U, NULL)); /* the car would have pressed by now */
    CHECK(s == 0U);

    /* The car does not press: the guard is over 4 s after the end. */
    s = car_play_guard_pack(100000U, false);
    CHECK(!key(&s, false, 104000U, NULL));
    CHECK(s == 0U);

    /* Only Play: Pause and the rest go through and keep the guard as it is. */
    s = car_play_guard_pack(100000U, false);
    uint32_t armed = s;
    CHECK(!key(&s, false, 102500U, NULL));
    CHECK(s == armed);
    CHECK(key(&s, true, 102600U, NULL));

    /* Music on before: the car's Play resumes it, and the guard is over. */
    s = car_play_guard_pack(100000U, true);
    CHECK(!key(&s, true, 102600U, NULL));
    CHECK(s == 0U);

    /* The anchor keeps its value up to the 4 dropped low bits (at most 15 ms early). */
    s = car_play_guard_pack(100015U, false);
    CHECK(key(&s, true, 100015U, &age));
    CHECK(age == 15U);

    /* now_ms wraps past 2^32 inside the windows. */
    s = car_play_guard_pack(0xFFFFF800U, false);
    CHECK(key(&s, true, 0x00000400U, &age));
    CHECK(age == 0xC00U);
    CHECK(key(&s, true, 0x00000400U + 5000U, &age));
    CHECK(age == 5000U);

    puts("car_play_guard: all passed");
    return 0;
}
