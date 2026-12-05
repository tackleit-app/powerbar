// A single power reading and the pure logic that interprets it.
#ifndef POWERBAR_READING_H
#define POWERBAR_READING_H

#include <stdbool.h>

typedef enum {
    SRC_SMC,   // live SMC counters, refreshed about once per second
    SRC_IOREG, // battery driver telemetry, refreshed about once per minute
} Source;

typedef struct {
    bool has_battery;
    bool external;          // charger connected
    bool charging;          // macOS says the battery is charging
    bool full;              // battery reports fully charged
    int percent;            // state of charge, -1 if unknown
    long not_charging_code; // ChargerData.NotChargingReason (0 = no hold)

    double adapter_w;       // charger rating as negotiated (W), 0 if unknown
    double adapter_v;       // negotiated voltage (V)

    double in_w;            // power drawn from the charger (W)
    double load_w;          // power used by the computer itself (W)
    double battery_w;       // + into the battery, - out of it (W)
    double battery_v;       // battery voltage (V)
    double battery_a;       // battery current (A), + charging

    int minutes_to_full;    // -1 if unknown
    int minutes_to_empty;   // -1 if unknown
    int cycles;             // -1 if unknown
    double health_pct;      // full-charge vs design capacity, -1 if unknown

    Source source;
} Reading;

typedef enum {
    ST_NO_BATTERY,
    ST_ON_BATTERY,
    ST_FULL,
    ST_CHARGING,
    ST_HELD_BY_MACOS,     // charger works, macOS deliberately does not charge
    ST_ON_HOLD_DRAINING,  // charger connected, macOS holds charging, battery drains
    ST_CHARGER_TOO_WEAK,  // charger delivers its rating and it is not enough
    ST_NO_POWER_FROM_CHARGER, // charger connected but supplies (almost) nothing
} State;

// Battery power below this (W) counts as draining, above +this as charging.
#define BATTERY_DEADBAND_W 0.3

State classify(const Reading *r);
const char *state_title(State s);  // short label for the menu bar dropdown
const char *state_hint(State s);   // one sentence on what to do, or NULL
bool state_is_warning(State s);

#endif
