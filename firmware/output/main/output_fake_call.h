#ifndef OUTPUT_FAKE_CALL_H
#define OUTPUT_FAKE_CALL_H

#include <stdbool.h>

/* Car call-button probe (test image only): the 32UE's hands-free gateway plays a
 * phone with one fake call, so the car's call buttons and screens can be logged
 * in every call state. Nothing reaches the real phone. Pure logic, host-tested. */

typedef enum {
    FAKE_CALL_IDLE = 0,
    FAKE_CALL_INCOMING,  /* ringing toward the car */
    FAKE_CALL_DIALING,   /* outgoing, before the far end rings */
    FAKE_CALL_ALERTING,  /* outgoing, far end ringing */
    FAKE_CALL_ACTIVE
} fake_call_state_t;

typedef enum {
    FAKE_CALL_CAR_ANSWER = 0, /* ATA */
    FAKE_CALL_CAR_HANGUP,     /* AT+CHUP */
    FAKE_CALL_CAR_DIAL,       /* ATD<number>, ATD>mem or AT+BLDN */
} fake_call_car_cmd_t;

typedef struct {
    bool accept;             /* false: the car gets ERROR (dial while busy) */
    fake_call_state_t next;
} fake_call_step_t;

/* What a phone would do with a command from the car in state `state`. */
fake_call_step_t fake_call_on_car(fake_call_state_t state, fake_call_car_cmd_t cmd);

/* The HFP indicators that describe `state`. */
typedef struct {
    int num_active;      /* calls in progress */
    int call;            /* +CIEV call: 0/1 */
    int callsetup;       /* +CIEV callsetup: 0 idle, 1 incoming, 2 dialing, 3 alerting */
    int clcc_status;     /* +CLCC stat, or -1 for no entry */
    int clcc_incoming;   /* +CLCC dir: 1 incoming, 0 outgoing */
} fake_call_ind_t;

fake_call_ind_t fake_call_indicators(fake_call_state_t state, bool incoming_origin);

/* The car's +CLCC list: the shown call, plus (forwarding) the phone's second call
 * while its call indicator is 1: `setup2` its callsetup (1 waiting, 2 dialing,
 * 3 alerting) and `held` its callheld (1 held+active, 2 held only). */
typedef struct {
    int status;   /* +CLCC stat */
    int incoming; /* +CLCC dir */
} fake_call_entry_t;

typedef struct {
    int count;
    fake_call_entry_t call[2];
} fake_call_list_t;

fake_call_list_t fake_call_list(fake_call_ind_t shown, int setup2, int held);

const char *fake_call_state_name(fake_call_state_t state);

/* Call forwarding: the car state that shows the phone's indicators. One call
 * only: an active call wins over a second call being set up (call waiting and
 * the brief callsetup a VoIP app shows while it re-registers stay hidden), and
 * no phone link means no call. *incoming is set for a ringing call. */
fake_call_state_t fake_call_from_phone(bool phone_up, int call, int callsetup, bool *incoming);

/* The second-call callsetup to show the car while its call is active. When the
 * car's call has just become active (became_active), a callsetup still non-zero
 * belongs to that call (a phone reports call=1 before callsetup=0 when a call is
 * answered), not to a second one: it is hidden (*stale) until the phone reports
 * callsetup=0. Only an outgoing callsetup (2, 3) that rises after that is shown as a
 * second call: a waiting incoming call (1) is never shown (no three-way calling). */
int fake_call_second_setup(bool became_active, int callsetup, bool *stale);

#endif
