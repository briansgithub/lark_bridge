#include <stdio.h>
#include <stdlib.h>

#include "output_fake_call.h"

static int failures;

#define CHECK(cond)                                                         \
    do {                                                                    \
        if (!(cond)) {                                                      \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                     \
        }                                                                   \
    } while (0)

static void test_answer_only_connects_a_ringing_call(void)
{
    fake_call_step_t s = fake_call_on_car(FAKE_CALL_INCOMING, FAKE_CALL_CAR_ANSWER);
    CHECK(s.accept && s.next == FAKE_CALL_ACTIVE);
    /* The stack has already sent OK for ATA; other states just stay put. */
    s = fake_call_on_car(FAKE_CALL_IDLE, FAKE_CALL_CAR_ANSWER);
    CHECK(s.accept && s.next == FAKE_CALL_IDLE);
    s = fake_call_on_car(FAKE_CALL_ALERTING, FAKE_CALL_CAR_ANSWER);
    CHECK(s.accept && s.next == FAKE_CALL_ALERTING);
}

static void test_hangup_ends_every_state(void)
{
    for (int st = FAKE_CALL_IDLE; st <= FAKE_CALL_ACTIVE; ++st) {
        fake_call_step_t s = fake_call_on_car((fake_call_state_t)st, FAKE_CALL_CAR_HANGUP);
        CHECK(s.accept && s.next == FAKE_CALL_IDLE);
    }
}

static void test_dial_only_from_idle(void)
{
    fake_call_step_t s = fake_call_on_car(FAKE_CALL_IDLE, FAKE_CALL_CAR_DIAL);
    CHECK(s.accept && s.next == FAKE_CALL_DIALING);
    for (int st = FAKE_CALL_INCOMING; st <= FAKE_CALL_ACTIVE; ++st) {
        s = fake_call_on_car((fake_call_state_t)st, FAKE_CALL_CAR_DIAL);
        CHECK(!s.accept && s.next == (fake_call_state_t)st);
    }
}

static void test_indicators_match_hfp(void)
{
    fake_call_ind_t i = fake_call_indicators(FAKE_CALL_IDLE, false);
    CHECK(i.num_active == 0 && i.call == 0 && i.callsetup == 0 && i.clcc_status == -1);
    i = fake_call_indicators(FAKE_CALL_INCOMING, true);
    CHECK(i.call == 0 && i.callsetup == 1 && i.clcc_status == 4 && i.clcc_incoming == 1);
    i = fake_call_indicators(FAKE_CALL_DIALING, false);
    CHECK(i.callsetup == 2 && i.clcc_status == 2 && i.clcc_incoming == 0);
    i = fake_call_indicators(FAKE_CALL_ALERTING, false);
    CHECK(i.callsetup == 3 && i.clcc_status == 3);
    /* An active call keeps the direction it started with. */
    i = fake_call_indicators(FAKE_CALL_ACTIVE, true);
    CHECK(i.num_active == 1 && i.call == 1 && i.callsetup == 0 && i.clcc_status == 0 &&
          i.clcc_incoming == 1);
    i = fake_call_indicators(FAKE_CALL_ACTIVE, false);
    CHECK(i.clcc_incoming == 0);
}

int main(void)
{
    test_answer_only_connects_a_ringing_call();
    test_hangup_ends_every_state();
    test_dial_only_from_idle();
    test_indicators_match_hfp();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    puts("fake call tests passed");
    return EXIT_SUCCESS;
}
