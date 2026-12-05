// Unit tests for the state classification (no hardware access).
#include <stdio.h>
#include <string.h>

#include "../src/reading.h"

static int failures = 0;

static Reading on_charger(double adapter_w, double in_w, double load_w, double battery_w) {
    Reading r;
    memset(&r, 0, sizeof r);
    r.has_battery = true;
    r.external = true;
    r.percent = 80;
    r.adapter_w = adapter_w;
    r.in_w = in_w;
    r.load_w = load_w;
    r.battery_w = battery_w;
    return r;
}

static void expect(const char *name, Reading r, State want) {
    State got = classify(&r);
    if (got != want) {
        printf("FAIL %s: got \"%s\", want \"%s\"\n", name, state_title(got), state_title(want));
        failures++;
    } else {
        printf("ok   %s\n", name);
    }
}

int main(void) {
    Reading r;

    memset(&r, 0, sizeof r);
    expect("desktop without battery", r, ST_NO_BATTERY);

    r = on_charger(0, 0, 9, -9);
    r.external = false;
    expect("unplugged", r, ST_ON_BATTERY);

    r = on_charger(70, 31, 12, 19);
    r.charging = true;
    expect("charging", r, ST_CHARGING);

    r = on_charger(70, 31, 12, 19);
    expect("battery gains power without IsCharging", r, ST_CHARGING);

    r = on_charger(70, 9, 9, 0);
    r.full = true;
    expect("full", r, ST_FULL);

    r = on_charger(100, 9, 9, 0.1);
    r.not_charging_code = 0x1000000;
    expect("optimized charging hold, charger powers the Mac", r, ST_HELD_BY_MACOS);

    // Seen on a MacBook Pro M1 with a 100 W charger: 0 W in, battery drains, hold code set.
    r = on_charger(100, 0.0, 4.25, -3.98);
    r.not_charging_code = 16785408;
    expect("hold while draining", r, ST_ON_HOLD_DRAINING);

    r = on_charger(30, 29, 45, -16);
    expect("charger too weak", r, ST_CHARGER_TOO_WEAK);

    r = on_charger(45, 0.3, 6, -5.7);
    expect("charger gives nothing, no hold code", r, ST_NO_POWER_FROM_CHARGER);

    r = on_charger(45, 1, 1.2, -0.2);
    r.not_charging_code = 0;
    expect("tiny drain within deadband is not a warning", r, ST_HELD_BY_MACOS);

    if (failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("all tests passed\n");
    return 0;
}
