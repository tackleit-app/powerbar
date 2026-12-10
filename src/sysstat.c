// CPU, memory and swap usage from Mach host statistics and sysctl.
#include "sysstat.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/vm_page_size.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

// The kernel's CPU tick counters advance in batches about once a second, so a short
// measurement lasts at least this long and is extended until the counters move.
#define CPU_SHORT_WINDOW_S 0.5
#define CPU_SHORT_WINDOW_MAX_S 2.5
// A previous run counts as recent within these bounds (s); the upper one covers the
// longest menu bar refresh interval (1 h) plus slack.
#define CPU_STATE_MIN_AGE_S 1.0
#define CPU_STATE_MAX_AGE_S 3900.0

static mach_port_t host(void) {
    static mach_port_t h = MACH_PORT_NULL;
    if (h == MACH_PORT_NULL) h = mach_host_self();
    return h;
}

bool cpu_ticks(CpuTicks *t) {
    host_cpu_load_info_data_t info;
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(host(), HOST_CPU_LOAD_INFO, (host_info_t)&info, &count) != KERN_SUCCESS)
        return false;
    uint64_t user = info.cpu_ticks[CPU_STATE_USER], sys = info.cpu_ticks[CPU_STATE_SYSTEM],
             nice = info.cpu_ticks[CPU_STATE_NICE], idle = info.cpu_ticks[CPU_STATE_IDLE];
    t->busy = user + sys + nice;
    t->total = t->busy + idle;
    return true;
}

double cpu_pct_between(CpuTicks a, CpuTicks b) {
    if (b.total <= a.total || b.busy < a.busy) return -1;
    double pct = 100.0 * (double)(b.busy - a.busy) / (double)(b.total - a.total);
    return pct > 100 ? 100 : pct;
}

double mem_used_bytes(uint64_t internal, uint64_t purgeable, uint64_t wired, uint64_t compressed,
                      uint64_t page_size) {
    uint64_t app = internal > purgeable ? internal - purgeable : 0;
    return (double)(app + wired + compressed) * (double)page_size;
}

const char *mem_pressure_label(int level) {
    switch (level) {
    case 1: return "normal";
    case 2: return "warning";
    case 4: return "critical";
    default: return NULL;
    }
}

void sys_sample_now(SysStats *s) {
    memset(s, 0, sizeof *s);
    s->cpu_pct = -1;
    s->swap_used_b = -1;

    if (getloadavg(s->load, 3) != 3) s->load[0] = s->load[1] = s->load[2] = -1;
    int ncpu = 0;
    size_t len = sizeof ncpu;
    if (sysctlbyname("hw.logicalcpu", &ncpu, &len, NULL, 0) == 0 && ncpu > 0) s->ncpu = ncpu;

    uint64_t memsize = 0;
    len = sizeof memsize;
    if (sysctlbyname("hw.memsize", &memsize, &len, NULL, 0) == 0) s->mem_total_b = (double)memsize;

    vm_statistics64_data_t vm;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host(), HOST_VM_INFO64, (host_info64_t)&vm, &count) == KERN_SUCCESS)
        s->mem_used_b = mem_used_bytes(vm.internal_page_count, vm.purgeable_count, vm.wire_count,
                                       vm.compressor_page_count, vm_kernel_page_size);

    int pressure = 0;
    len = sizeof pressure;
    if (sysctlbyname("kern.memorystatus_vm_pressure_level", &pressure, &len, NULL, 0) == 0)
        s->mem_pressure = pressure;

    struct xsw_usage swap;
    len = sizeof swap;
    if (sysctlbyname("vm.swapusage", &swap, &len, NULL, 0) == 0) {
        s->swap_used_b = (double)swap.xsu_used;
        s->swap_total_b = (double)swap.xsu_total;
    }
}

// ---------- CPU average between one-shot runs ----------

// Per-user temporary folder ($TMPDIR, else the Darwin per-user folder; never shared /tmp).
static bool state_path(char *out, size_t n) {
    const char *tmp = getenv("TMPDIR");
    char user_tmp[PATH_MAX];
    if (!tmp || !tmp[0]) {
        size_t got = confstr(_CS_DARWIN_USER_TEMP_DIR, user_tmp, sizeof user_tmp);
        if (got == 0 || got > sizeof user_tmp) return false;
        tmp = user_tmp;
    }
    size_t tl = strlen(tmp);
    int len = snprintf(out, n, "%s%spowerbar-cpu", tmp, tmp[tl - 1] == '/' ? "" : "/");
    return len > 0 && (size_t)len < n;
}

// Seconds of uptime excluding sleep, like the CPU tick counters; restarts at boot.
static double now_s(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

static bool load_state(const char *path, CpuTicks *t, double *when) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat sb;
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_uid != getuid()) {
        close(fd);
        return false;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return false;
    }
    unsigned long long busy, total;
    bool ok = fscanf(f, "%llu %llu %lf", &busy, &total, when) == 3;
    fclose(f);
    t->busy = busy;
    t->total = total;
    return ok;
}

static void save_state(const char *path, CpuTicks t, double when) {
    char tmp[PATH_MAX + 16];
    int len = snprintf(tmp, sizeof tmp, "%s.XXXXXX", path);
    if (len <= 0 || (size_t)len >= sizeof tmp) return;
    int fd = mkstemp(tmp); // new file, 0600, never follows a planted symlink
    if (fd < 0) return;
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        unlink(tmp);
        return;
    }
    fprintf(f, "%llu %llu %.3f\n", (unsigned long long)t.busy, (unsigned long long)t.total, when);
    if (fclose(f) != 0 || rename(tmp, path) != 0) unlink(tmp);
}

static void sleep_s(double seconds) {
    struct timespec ts = {(time_t)seconds, (long)((seconds - (time_t)seconds) * 1e9)};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

double cpu_pct_short(CpuTicks *start, CpuTicks *end, double *window_s) {
    *window_s = 0;
    if (!cpu_ticks(start)) return -1;
    double t0 = now_s();
    sleep_s(CPU_SHORT_WINDOW_S);
    while (cpu_ticks(end) && end->total == start->total && now_s() - t0 < CPU_SHORT_WINDOW_MAX_S)
        sleep_s(0.1);
    *window_s = now_s() - t0;
    return cpu_pct_between(*start, *end);
}

void sys_sample_once(SysStats *s) {
    char path[PATH_MAX];
    bool have_path = state_path(path, sizeof path);
    CpuTicks prev, start, cur;
    double prev_t = 0, pct = -1, window = 0;
    bool have_prev = have_path && load_state(path, &prev, &prev_t);

    if (cpu_ticks(&cur)) {
        double age = now_s() - prev_t;
        if (have_prev && age >= CPU_STATE_MIN_AGE_S && age <= CPU_STATE_MAX_AGE_S) {
            pct = cpu_pct_between(prev, cur); // -1 after a reboot (counters restarted)
            window = age;
        }
        if (pct < 0) pct = cpu_pct_short(&start, &cur, &window);
        if (have_path) save_state(path, cur, now_s());
    }
    sys_sample_now(s);
    s->cpu_pct = pct;
    s->cpu_window_s = pct >= 0 ? window : 0;
}
