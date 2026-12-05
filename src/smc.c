#include "smc.h"

#include <IOKit/IOKitLib.h>
#include <stdint.h>
#include <string.h>

// Layout of the AppleSMC user client structure (shared by all public SMC tools).
typedef struct {
    char major, minor, build, reserved;
    uint16_t release;
} SmcVersion;

typedef struct {
    uint16_t version, length;
    uint32_t cpu_limit, gpu_limit, mem_limit;
} SmcPowerLimit;

typedef struct {
    uint32_t size;
    uint32_t type;
    uint8_t attributes;
} SmcKeyInfo;

typedef struct {
    uint32_t key;
    SmcVersion version;
    SmcPowerLimit limit;
    SmcKeyInfo info;
    uint8_t result;
    uint8_t status;
    uint8_t command;
    uint32_t data32;
    uint8_t bytes[32];
} SmcParam;

enum { SMC_USER_CLIENT_METHOD = 2, CMD_READ_BYTES = 5, CMD_READ_KEY_INFO = 9 };

static io_connect_t conn;

static uint32_t fourcc(const char k[4]) {
    return ((uint32_t)(uint8_t)k[0] << 24) | ((uint32_t)(uint8_t)k[1] << 16) |
           ((uint32_t)(uint8_t)k[2] << 8) | (uint32_t)(uint8_t)k[3];
}

static bool call(SmcParam *in, SmcParam *out) {
    size_t out_size = sizeof(*out);
    kern_return_t kr = IOConnectCallStructMethod(conn, SMC_USER_CLIENT_METHOD, in, sizeof(*in),
                                                 out, &out_size);
    return kr == KERN_SUCCESS && out->result == 0;
}

bool smc_open(void) {
    if (conn) return true;
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"));
    if (!svc) return false;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) {
        conn = 0;
        return false;
    }
    return true;
}

void smc_close(void) {
    if (conn) IOServiceClose(conn);
    conn = 0;
}

bool smc_read(const char key[4], double *out) {
    if (!conn) return false;
    SmcParam in, res;
    memset(&in, 0, sizeof in);
    memset(&res, 0, sizeof res);
    in.key = fourcc(key);
    in.command = CMD_READ_KEY_INFO;
    if (!call(&in, &res)) return false;

    SmcKeyInfo info = res.info;
    if (info.size == 0 || info.size > 4) return false; // only numeric keys are supported

    memset(&in, 0, sizeof in);
    memset(&res, 0, sizeof res);
    in.key = fourcc(key);
    in.info.size = info.size;
    in.command = CMD_READ_BYTES;
    if (!call(&in, &res)) return false;

    uint8_t b[4] = {0};
    memcpy(b, res.bytes, info.size);
#if defined(__x86_64__)
    // Intel SMCs store integers big-endian; Apple Silicon uses little-endian throughout.
    if (info.type != fourcc("flt ") && info.size > 1) {
        for (uint32_t i = 0; i < info.size / 2; i++) {
            uint8_t t = b[i];
            b[i] = b[info.size - 1 - i];
            b[info.size - 1 - i] = t;
        }
    }
#endif
    if (info.type == fourcc("flt ") && info.size == 4) {
        float f;
        memcpy(&f, b, 4);
        *out = f;
    } else if (info.type == fourcc("si8 ") && info.size == 1) {
        *out = (int8_t)b[0];
    } else if (info.type == fourcc("ui8 ") && info.size == 1) {
        *out = b[0];
    } else if (info.type == fourcc("si16") && info.size == 2) {
        int16_t v;
        memcpy(&v, b, 2);
        *out = v;
    } else if (info.type == fourcc("ui16") && info.size == 2) {
        uint16_t v;
        memcpy(&v, b, 2);
        *out = v;
    } else if (info.type == fourcc("si32") && info.size == 4) {
        int32_t v;
        memcpy(&v, b, 4);
        *out = v;
    } else if (info.type == fourcc("ui32") && info.size == 4) {
        uint32_t v;
        memcpy(&v, b, 4);
        *out = v;
    } else {
        return false;
    }
    return true;
}
