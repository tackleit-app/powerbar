#include "reading.h"

State classify(const Reading *r) {
    if (!r->has_battery) return ST_NO_BATTERY;
    if (!r->external) return ST_ON_BATTERY;

    bool draining = r->battery_w < -BATTERY_DEADBAND_W;
    if (draining) {
        // The charger gives what it promised and the computer wants more.
        if (r->adapter_w > 0 && r->in_w >= 0.85 * r->adapter_w) return ST_CHARGER_TOO_WEAK;
        // macOS reports a reason for not charging: optimized charging, charge limit,
        // temperature, or a power negotiation that has not settled yet.
        if (r->not_charging_code != 0) return ST_ON_HOLD_DRAINING;
        return ST_NO_POWER_FROM_CHARGER;
    }
    if (r->charging || r->battery_w > BATTERY_DEADBAND_W) return ST_CHARGING;
    if (r->full) return ST_FULL;
    return ST_HELD_BY_MACOS;
}

const char *state_title(State s) {
    switch (s) {
    case ST_NO_BATTERY: return "No battery";
    case ST_ON_BATTERY: return "On battery";
    case ST_FULL: return "Charger connected, battery full";
    case ST_CHARGING: return "Charging";
    case ST_HELD_BY_MACOS: return "Charger connected, charging paused by macOS";
    case ST_ON_HOLD_DRAINING: return "Charging on hold, battery is draining";
    case ST_CHARGER_TOO_WEAK: return "Charger too weak, battery is draining";
    case ST_NO_POWER_FROM_CHARGER: return "Charger connected but supplies no power";
    }
    return "Unknown";
}

const char *state_hint(State s) {
    switch (s) {
    case ST_HELD_BY_MACOS:
        return "Normal with Optimized Battery Charging or a charge limit.";
    case ST_ON_HOLD_DRAINING:
        return "Battery menu > Charge to Full Now; else unplug for 30 s, try another cable or port.";
    case ST_CHARGER_TOO_WEAK:
        return "Use a charger with more watts, or reduce the load.";
    case ST_NO_POWER_FROM_CHARGER:
        return "Check the cable and the port (lint), try another port or charger.";
    default:
        return 0;
    }
}

bool state_is_warning(State s) {
    return s == ST_ON_HOLD_DRAINING || s == ST_CHARGER_TOO_WEAK || s == ST_NO_POWER_FROM_CHARGER;
}
