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

static void test_phone_state_maps_to_car(void)
{
    bool in = true;
    CHECK(fake_call_from_phone(false, 1, 0, &in) == FAKE_CALL_IDLE && !in);
    CHECK(fake_call_from_phone(true, 0, 0, &in) == FAKE_CALL_IDLE && !in);
    CHECK(fake_call_from_phone(true, 0, 1, &in) == FAKE_CALL_INCOMING && in);
    CHECK(fake_call_from_phone(true, 0, 2, &in) == FAKE_CALL_DIALING && !in);
    CHECK(fake_call_from_phone(true, 0, 3, &in) == FAKE_CALL_ALERTING);
    CHECK(fake_call_from_phone(true, 1, 0, &in) == FAKE_CALL_ACTIVE);
    /* A second call setting up while one is active keeps the car on the active call. */
    CHECK(fake_call_from_phone(true, 1, 1, &in) == FAKE_CALL_ACTIVE && !in);
    CHECK(fake_call_from_phone(true, 1, 3, NULL) == FAKE_CALL_ACTIVE);
    CHECK(fake_call_from_phone(true, 0, 7, NULL) == FAKE_CALL_IDLE);
    /* Every mapped state round-trips through the indicators. */
    fake_call_ind_t i = fake_call_indicators(fake_call_from_phone(true, 0, 3, NULL), false);
    CHECK(i.call == 0 && i.callsetup == 3);
}

/* Case D (Pixel 9 Pro): the car dials again during an active call. */
static void test_second_call_list(void)
{
    fake_call_ind_t active = fake_call_indicators(FAKE_CALL_ACTIVE, false);
    fake_call_list_t l = fake_call_list(active, 0, 0);
    CHECK(l.count == 1 && l.call[0].status == 0);
    /* Second outgoing call alerting, first on hold. */
    l = fake_call_list(active, 3, 2);
    CHECK(l.count == 2 && l.call[0].status == 1 && l.call[1].status == 3 &&
          l.call[1].incoming == 0);
    /* Dialing before the phone holds the first call. */
    l = fake_call_list(active, 2, 0);
    CHECK(l.count == 2 && l.call[0].status == 0 && l.call[1].status == 2);
    /* A waiting incoming call. */
    l = fake_call_list(active, 1, 0);
    CHECK(l.count == 2 && l.call[1].status == 5 && l.call[1].incoming == 1);
    /* One active, one held. */
    l = fake_call_list(active, 0, 1);
    CHECK(l.count == 2 && l.call[0].status == 0 && l.call[1].status == 1);
    /* No call: nothing listed, whatever the overlay says. */
    l = fake_call_list(fake_call_indicators(FAKE_CALL_IDLE, false), 3, 2);
    CHECK(l.count == 0);
    /* An unanswered call ignores the overlay. */
    l = fake_call_list(fake_call_indicators(FAKE_CALL_ALERTING, false), 3, 2);
    CHECK(l.count == 1 && l.call[0].status == 3);
}

/* 9 Pro, case 15: the car answers a ringing call; the phone reports call=1 with
 * callsetup still 1, then callsetup=0. That callsetup is not a waiting call. */
static void test_answered_call_setup_is_not_a_second_call(void)
{
    bool stale = false;
    CHECK(fake_call_second_setup(true, 1, &stale) == 0 && stale);  /* call=1, setup=1 */
    CHECK(fake_call_second_setup(false, 1, &stale) == 0 && stale); /* repeated snapshot */
    CHECK(fake_call_second_setup(false, 0, &stale) == 0 && !stale);
    /* case 16: a real waiting call stays hidden too (no three-way calling; PipeWire
     * would keep it as a phantom "waiting" call) */
    CHECK(fake_call_second_setup(false, 1, &stale) == 0 && !stale);
    CHECK(fake_call_second_setup(false, 0, &stale) == 0);
    stale = false; /* an outgoing call answered: alerting (3) left over */
    CHECK(fake_call_second_setup(true, 3, &stale) == 0 && stale);
    CHECK(fake_call_second_setup(false, 0, &stale) == 0 && !stale);
    stale = false; /* case D: car dials during an active call */
    CHECK(fake_call_second_setup(false, 2, &stale) == 2);
    CHECK(fake_call_second_setup(false, 3, &stale) == 3);
    CHECK(fake_call_second_setup(true, 0, &stale) == 0 && !stale);
}

int main(void)
{
    test_phone_state_maps_to_car();
    test_answered_call_setup_is_not_a_second_call();
    test_second_call_list();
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
