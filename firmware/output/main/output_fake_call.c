#include "output_fake_call.h"

#include <stddef.h>

fake_call_step_t fake_call_on_car(fake_call_state_t state, fake_call_car_cmd_t cmd)
{
    fake_call_step_t step = {true, state};
    switch (cmd) {
    case FAKE_CALL_CAR_ANSWER:
        if (state == FAKE_CALL_INCOMING) {
            step.next = FAKE_CALL_ACTIVE;
        }
        break;
    case FAKE_CALL_CAR_HANGUP:
        step.next = FAKE_CALL_IDLE;
        break;
    case FAKE_CALL_CAR_DIAL:
        if (state == FAKE_CALL_IDLE) {
            step.next = FAKE_CALL_DIALING;
        } else {
            step.accept = false;
        }
        break;
    default:
        step.accept = false;
        break;
    }
    return step;
}

fake_call_ind_t fake_call_indicators(fake_call_state_t state, bool incoming_origin)
{
    fake_call_ind_t ind = {0, 0, 0, -1, incoming_origin ? 1 : 0};
    switch (state) {
    case FAKE_CALL_INCOMING:
        ind.callsetup = 1;
        ind.clcc_status = 4; /* incoming */
        ind.clcc_incoming = 1;
        break;
    case FAKE_CALL_DIALING:
        ind.callsetup = 2;
        ind.clcc_status = 2;
        ind.clcc_incoming = 0;
        break;
    case FAKE_CALL_ALERTING:
        ind.callsetup = 3;
        ind.clcc_status = 3;
        ind.clcc_incoming = 0;
        break;
    case FAKE_CALL_ACTIVE:
        ind.num_active = 1;
        ind.call = 1;
        ind.clcc_status = 0;
        break;
    case FAKE_CALL_IDLE:
    default:
        break;
    }
    return ind;
}

fake_call_list_t fake_call_list(fake_call_ind_t shown, int setup2, int held)
{
    fake_call_list_t list = {0};
    if (shown.clcc_status < 0) {
        return list;
    }
    list.call[0].status = shown.clcc_status;
    list.call[0].incoming = shown.clcc_incoming;
    list.count = 1;
    if (!shown.call) {
        return list;
    }
    if (held == 2) {
        list.call[0].status = 1; /* held: the second call is being set up */
    }
    if (setup2 >= 1 && setup2 <= 3) {
        list.call[1].status = setup2 == 1 ? 5 : setup2; /* waiting / dialing / alerting */
        list.call[1].incoming = setup2 == 1 ? 1 : 0;
        list.count = 2;
    } else if (held == 1) {
        list.call[1].status = 1; /* one active, one held */
        list.call[1].incoming = 0;
        list.count = 2;
    }
    return list;
}

fake_call_state_t fake_call_from_phone(bool phone_up, int call, int callsetup, bool *incoming)
{
    if (incoming != NULL) {
        *incoming = false;
    }
    if (!phone_up) {
        return FAKE_CALL_IDLE;
    }
    if (call == 1) {
        return FAKE_CALL_ACTIVE;
    }
    switch (callsetup) {
    case 1:
        if (incoming != NULL) {
            *incoming = true;
        }
        return FAKE_CALL_INCOMING;
    case 2:
        return FAKE_CALL_DIALING;
    case 3:
        return FAKE_CALL_ALERTING;
    default:
        return FAKE_CALL_IDLE;
    }
}

int fake_call_second_setup(bool became_active, int callsetup, bool *stale)
{
    if (became_active && callsetup != 0) {
        *stale = true;
    }
    if (callsetup == 0) {
        *stale = false;
    }
    /* A waiting incoming call (1) stays hidden: this AG offers no three-way calling,
     * so the car cannot answer or hold it, and PipeWire keeps a "waiting" call after
     * callsetup=0 and an AT+CLCC without it (case 16, 9 Pro). */
    return (*stale || callsetup == 1) ? 0 : callsetup;
}

const char *fake_call_state_name(fake_call_state_t state)
{
    switch (state) {
    case FAKE_CALL_IDLE:
        return "idle";
    case FAKE_CALL_INCOMING:
        return "incoming";
    case FAKE_CALL_DIALING:
        return "dialing";
    case FAKE_CALL_ALERTING:
        return "alerting";
    case FAKE_CALL_ACTIVE:
        return "active";
    default:
        return "?";
    }
}
