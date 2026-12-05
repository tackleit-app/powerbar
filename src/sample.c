// Fills a Reading from the battery driver (IORegistry) and, when available, the SMC.
#include "sample.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <string.h>

#include "smc.h"

static bool num(CFDictionaryRef d, const char *key, long long *out) {
    if (!d) return false;
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFTypeRef v = CFDictionaryGetValue(d, k);
    CFRelease(k);
    if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return false;
    // SInt64 also maps the driver's "unsigned" negative currents back to negative numbers.
    return CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, out);
}

static long long num_or(CFDictionaryRef d, const char *key, long long fallback) {
    long long v;
    return num(d, key, &v) ? v : fallback;
}

static bool flag(CFDictionaryRef d, const char *key) {
    if (!d) return false;
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFTypeRef v = CFDictionaryGetValue(d, k);
    CFRelease(k);
    return v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)v);
}

static CFDictionaryRef dict(CFDictionaryRef d, const char *key) {
    if (!d) return NULL;
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFTypeRef v = CFDictionaryGetValue(d, k);
    CFRelease(k);
    return (v && CFGetTypeID(v) == CFDictionaryGetTypeID()) ? (CFDictionaryRef)v : NULL;
}

static int minutes(long long v) { return (v > 0 && v < 65535) ? (int)v : -1; }

static void from_battery_driver(Reading *r) {
    io_service_t svc =
        IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    if (!svc) return;
    CFMutableDictionaryRef p = NULL;
    kern_return_t kr = IORegistryEntryCreateCFProperties(svc, &p, kCFAllocatorDefault, 0);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !p) return;

    r->has_battery = flag(p, "BatteryInstalled") || num_or(p, "CurrentCapacity", -1) >= 0;
    r->external = flag(p, "ExternalConnected");
    r->charging = flag(p, "IsCharging");
    r->full = flag(p, "FullyCharged");
    r->percent = (int)num_or(p, "CurrentCapacity", -1);

    CFDictionaryRef charger = dict(p, "ChargerData");
    r->not_charging_code = (long)num_or(charger, "NotChargingReason", 0);

    CFDictionaryRef adapter = dict(p, "AdapterDetails");
    r->adapter_w = (double)num_or(adapter, "Watts", 0);
    r->adapter_v = num_or(adapter, "AdapterVoltage", 0) / 1000.0;

    long long mv = num_or(p, "Voltage", 0);
    long long ma = num_or(p, "InstantAmperage", num_or(p, "Amperage", 0));
    r->battery_v = mv / 1000.0;
    r->battery_a = ma / 1000.0;
    r->battery_w = r->battery_v * r->battery_a;

    CFDictionaryRef tel = dict(p, "PowerTelemetryData");
    long long in_mw, load_mw;
    r->in_w = num(tel, "SystemPowerIn", &in_mw) ? in_mw / 1000.0 : 0;
    if (num(tel, "SystemLoad", &load_mw)) {
        r->load_w = load_mw / 1000.0;
    } else if (r->battery_w < 0) {
        r->load_w = -r->battery_w; // no telemetry (older Macs): on battery, load = drain
    }
    if (!r->external) r->in_w = 0;

    r->minutes_to_full = minutes(num_or(p, "AvgTimeToFull", -1));
    r->minutes_to_empty = minutes(num_or(p, "AvgTimeToEmpty", -1));
    r->cycles = (int)num_or(p, "CycleCount", -1);

    CFDictionaryRef bd = dict(p, "BatteryData");
    long long full_mah = num_or(bd, "FullChargeCapacity", num_or(p, "AppleRawMaxCapacity", 0));
    long long design_mah = num_or(bd, "DesignCapacity", num_or(p, "DesignCapacity", 0));
    r->health_pct = (full_mah > 0 && design_mah > 0) ? 100.0 * full_mah / design_mah : -1;

    CFRelease(p);
}

// SMC keys verified on Apple Silicon MacBooks: PDTR = power delivered by the charger,
// PSTR = whole-system load, B0AV / B0AC = battery voltage (mV) / current (mA, + charging).
static bool from_smc(Reading *r) {
    if (!smc_open()) return false;
    double in_w, load_w, mv, ma;
    if (!smc_read("PDTR", &in_w) || !smc_read("PSTR", &load_w)) return false;
    r->in_w = r->external ? in_w : 0;
    r->load_w = load_w;
    if (smc_read("B0AV", &mv) && smc_read("B0AC", &ma)) {
        r->battery_v = mv / 1000.0;
        r->battery_a = ma / 1000.0;
        r->battery_w = r->battery_v * r->battery_a;
    }
    return true;
}

bool sample(Reading *r, bool allow_smc) {
    memset(r, 0, sizeof *r);
    r->percent = r->minutes_to_full = r->minutes_to_empty = r->cycles = -1;
    r->health_pct = -1;
    r->source = SRC_IOREG;
    from_battery_driver(r);
    if (allow_smc && from_smc(r)) r->source = SRC_SMC;
    return r->has_battery || r->source == SRC_SMC;
}
