#include "presence.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "audio_router.h"
#include "bt_gateway.h"
#include "gateway_state.h"
#include "link_uart.h"
#include "uac_lark.h"

#define PRESENCE_PERIOD_MS 1000U

static const char *TAG = "s31_presence";
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static s31_presence_t s_model;
static uint32_t s_changes;
static bool s_beeped;
static uint32_t s_last_beep_ms;
#if CONFIG_LARKBRIDGE_TEST_IMAGE
static volatile int s_test_mic = -1;

void s31_presence_test_force_mic(int forced)
{
    s_test_mic = forced;
    ESP_LOGW(TAG, "TEST: mic signal %s", forced < 0 ? "from the Lark" : forced ? "forced on" : "forced off");
}
#endif

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void presence_task(void *context)
{
    (void)context;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(PRESENCE_PERIOD_MS));
        s31_gateway_snapshot_t gateway;
        s31_gateway_get_snapshot(&gateway);
        s31_bt_status_t bt;
        s31_bt_get_status(&bt);
        s31_presence_input_t in = {
            .car_link_up = s31_link_output_car_connected(),
            .mic_signal = s31_uac_lark_take_signal_window(),
            /* VoIP apps (Discord, WhatsApp...) often open HFP call audio (SCO)
             * without the phone's call indicators; open SCO counts as a call. */
            .call_active = gateway.session.call_active || bt.hfp_audio_connected,
            .now_ms = now_ms(),
            .car_calls = s31_link_output_call_fwd(),
            .phone_action = s31_bt_phone_action_wants_hfp(),
        };
#if CONFIG_LARKBRIDGE_TEST_IMAGE
        if (s_test_mic >= 0) {
            in.mic_signal = s_test_mic != 0;
        }
#endif
        /* The call's mic: a USB mic as soon as a window shows it transmitting, the
         * car's mic (forwarded calls) after one silent window. Faster than mic_live,
         * which waits 10 s before it calls the mic gone. */
        s31_audio_router_set_usb_mic_on(in.mic_signal);
        bool car_before;
        bool mic_before;
        bool calls_before;
        uint32_t events;
        s31_presence_t after;
        portENTER_CRITICAL(&s_mux);
        car_before = s_model.car_present;
        mic_before = s_model.mic_live;
        calls_before = s_model.car_calls;
        events = s31_presence_update(&s_model, &in);
        if (events & S31_PRESENCE_EV_WANTED_CHANGED) {
            ++s_changes;
        }
        after = s_model;
        portEXIT_CRITICAL(&s_mux);

        if (after.car_present != car_before || after.mic_live != mic_before ||
            after.car_calls != calls_before) {
            ESP_LOGI(TAG, "car %s, mic %s%s", after.car_present ? "present" : "absent",
                     after.mic_live ? "live" : "off", after.car_calls ? ", car runs calls" : "");
        }
        if (events & S31_PRESENCE_EV_GRACE_START) {
            bool beep = !s_beeped || (uint32_t)(in.now_ms - s_last_beep_ms) >=
                                         (uint32_t)S31_ALERT_BEEP_MIN_GAP_MS;
            if (beep) {
                s31_audio_router_beep(S31_ALERT_BEEP_HZ, S31_ALERT_BEEP_MS);
                s_beeped = true;
                s_last_beep_ms = in.now_ms;
            }
            ESP_LOGW(TAG, "mic lost in a call: %u ms until the call would move to the phone%s",
                     (unsigned)s31_presence_grace_remaining_ms(&after, in.now_ms),
                     beep ? "" : " (beep skipped: one per minute)");
        }
        if (events & S31_PRESENCE_EV_GRACE_CANCEL) {
            ESP_LOGI(TAG, "mic grace cancelled");
        }
        if (events & S31_PRESENCE_EV_GRACE_EXPIRED) {
            ESP_LOGW(TAG, "mic grace expired: call moves to the phone");
        }
        if (events & S31_PRESENCE_EV_WANTED_CHANGED) {
            ESP_LOGI(TAG, "wanted profiles: %s%s", s31_presence_name(after.wanted),
                     CONFIG_LARKBRIDGE_S31_ADAPTIVE_PROFILES ? "" : " (observe only)");
        }
    }
}

esp_err_t s31_presence_start(void)
{
    s31_presence_init(&s_model, now_ms());
    if (xTaskCreate(presence_task, "s31_presence", 3072U, NULL, 3U, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

s31_presence_profiles_t s31_presence_wanted(void)
{
    portENTER_CRITICAL(&s_mux);
    s31_presence_profiles_t wanted = s_model.wanted;
    portEXIT_CRITICAL(&s_mux);
    return wanted;
}

void s31_presence_get_stats(s31_presence_stats_t *stats)
{
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_mux);
    stats->car_present = s_model.car_present;
    stats->mic_live = s_model.mic_live;
    stats->mic_signal = s_model.mic_raw;
    stats->in_call = s_model.in_call;
    stats->car_calls = s_model.car_calls;
    stats->rearm_pending = s_model.rearm_pending;
    stats->slow_return = s_model.slow_return;
    stats->wanted = s_model.wanted;
    stats->grace_ms = s31_presence_grace_remaining_ms(&s_model, now);
    stats->changes = s_changes;
    portEXIT_CRITICAL(&s_mux);
}
