#include "bridge_double_play.h"

#include <stdio.h>

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);        \
            return 1;                                                                            \
        }                                                                                        \
    } while (0)

#define PLAY BRIDGE_AVRCP_KEY_PLAY
#define PAUSE BRIDGE_AVRCP_KEY_PAUSE
#define NEXT 0x4BU

int main(void)
{
    bridge_double_play_t s = {0};

    /* Never connected (no guard): a double press 240 ms apart pauses. */
    CHECK(bridge_double_play_key(&s, PLAY, 100000U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 100240U) == PAUSE);
    /* A third press starts over: Play. */
    CHECK(bridge_double_play_key(&s, PLAY, 100480U) == PLAY);
    /* Too slow (the car's own 545 ms pair): Play twice. */
    CHECK(bridge_double_play_key(&s, PLAY, 110000U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 110545U) == PLAY);
    /* At the window edge it still counts. */
    CHECK(bridge_double_play_key(&s, PLAY, 120000U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 120000U + BRIDGE_DOUBLE_PLAY_WINDOW_MS) == PAUSE);
    /* Another key between the presses ends the double press. */
    CHECK(bridge_double_play_key(&s, PLAY, 130000U) == PLAY);
    CHECK(bridge_double_play_key(&s, NEXT, 130100U) == NEXT);
    CHECK(bridge_double_play_key(&s, PLAY, 130200U) == PLAY);
    CHECK(bridge_double_play_key(&s, NEXT, 130300U) == NEXT);

    /* After the car connects: its own Plays (every 5 s, then a quick pair at 11 s) stay Play. */
    bridge_double_play_connected(&s, 200000U);
    CHECK(bridge_double_play_key(&s, PLAY, 200400U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 205400U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 210400U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 210945U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 211100U) == PLAY); /* guarded, even 155 ms apart */
    /* After the guard a double press pauses again. */
    CHECK(bridge_double_play_key(&s, PLAY, 216000U) == PLAY);
    CHECK(bridge_double_play_key(&s, PLAY, 216300U) == PAUSE);

    /* Timer wrap. */
    bridge_double_play_t w = {0};
    CHECK(bridge_double_play_key(&w, PLAY, 0xFFFFFF00U) == PLAY);
    CHECK(bridge_double_play_key(&w, PLAY, 0x00000080U) == PAUSE);
    /* A press at time 0 is still remembered (stored | 1). */
    bridge_double_play_t z = {0};
    CHECK(bridge_double_play_key(&z, PLAY, 0U) == PLAY);
    CHECK(bridge_double_play_key(&z, PLAY, 200U) == PAUSE);

    (void)printf("double play tests passed\n");
    return 0;
}
