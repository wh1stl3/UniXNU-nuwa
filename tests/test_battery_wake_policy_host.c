/* Host unit test for NuwaBatteryPolicy.h and NuwaUcsiCore.h backoff. */
#include <assert.h>
#include <stdio.h>
#include "NuwaBatteryPolicy.h"
#include "NuwaUcsiCore.h"

int main(void) {
    struct nuwa_battery_notify_state ns;
    nuwa_battery_notify_init(&ns);
    ShengBatterySnapshot s;
    memset(&s, 0, sizeof(s));
    s.present = 1;
    s.external_known = 1;
    s.external = 1;
    s.status_known = 1;
    s.charging = 1;
    s.percent = 80;
    s.voltage_mv = 4100;
    s.current_ma = 1200;
    s.temperature_valid = 1;
    s.temperature = 3200;

    /* First snapshot always notifies */
    assert(nuwa_battery_should_notify(&ns, &s, 1, 1000) == 1);
    /* Identical + current jitter + 49mV delta suppressed */
    s.current_ma = 1400;
    s.voltage_mv = 4149;
    assert(nuwa_battery_should_notify(&ns, &s, 1, 2000) == 0);
    assert(nuwa_battery_should_notify(&ns, &s, 0, 500000) == 0); /* dark: no heartbeat */
    /* 50mV delta notifies */
    s.voltage_mv = 4150;
    assert(nuwa_battery_should_notify(&ns, &s, 0, 501000) == 1);
    /* External unplug notifies */
    s.external = 0;
    s.charging = 0;
    assert(nuwa_battery_should_notify(&ns, &s, 0, 502000) == 1);
    /* SOC change notifies */
    s.percent = 79;
    assert(nuwa_battery_should_notify(&ns, &s, 0, 503000) == 1);
    /* Awake heartbeat after 300s */
    assert(nuwa_battery_should_notify(&ns, &s, 1, 804000) == 1);
    assert(ns.notified == 5u && ns.suppressed == 2u);

    /* UCSI backoff: never 20ms */
    struct QcomUcsi u;
    uint8_t out[QCOM_UCSI_MAX_MESSAGE];
    memset(&u, 0, sizeof(u));
    u.polling = 1u;
    u.ready = 0;
    assert(ucsi_poll_delay_ms(&u) == 50u);
    assert(ucsi_tick(&u, out) == 12u);
    u.polling = 1u;
    assert(ucsi_poll_delay_ms(&u) == 100u);
    assert(ucsi_tick(&u, out) == 12u);
    u.polling = 1u;
    assert(ucsi_poll_delay_ms(&u) == 200u);
    assert(ucsi_tick(&u, out) == 12u);
    u.polling = 1u;
    assert(ucsi_poll_delay_ms(&u) == 500u);

    u.ready = 1;
    u.polls = 0u;
    u.poll_elapsed_ms = 0u;
    assert(ucsi_poll_delay_ms(&u) == 250u);
    u.polls = 1u;
    assert(ucsi_poll_delay_ms(&u) == 500u);
    u.polls = 2u;
    assert(ucsi_poll_delay_ms(&u) == 1000u);
    u.polling = 0u;
    assert(ucsi_poll_delay_ms(&u) == 0u);

    printf("TEST_BATTERY_AND_UCSI_POLICY PASS\n");
    return 0;
}
