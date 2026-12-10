// CPU, memory and swap usage of the whole Mac (no sudo needed).
#ifndef POWERBAR_SYSSTAT_H
#define POWERBAR_SYSSTAT_H

#include <stdbool.h>
#include <stdint.h>

// Cumulative CPU time of all cores since boot, in scheduler ticks.
typedef struct {
    uint64_t busy;  // user + system + nice
    uint64_t total; // busy + idle
} CpuTicks;

typedef struct {
    double cpu_pct;     // average CPU use over cpu_window_s (0..100), -1 if unknown
    double cpu_window_s; // length of the window the CPU average covers (s)
    double load[3];     // load average over 1, 5 and 15 min, -1 if unknown
    int ncpu;           // logical cores, 0 if unknown

    double mem_used_b;  // memory used like Activity Monitor: app + wired + compressed (bytes)
    double mem_total_b; // installed memory (bytes), 0 if unknown
    int mem_pressure;   // 1 normal, 2 warning, 4 critical, 0 if unknown

    double swap_used_b;  // bytes, -1 if unknown
    double swap_total_b; // bytes currently allocated for swap files
} SysStats;

bool cpu_ticks(CpuTicks *t);

// Busy share between two snapshots in percent, -1 if b is not later than a.
double cpu_pct_between(CpuTicks a, CpuTicks b);

// Memory used (bytes) from page counts, as Activity Monitor's "Memory Used":
// app memory (internal - purgeable) + wired + compressed.
double mem_used_bytes(uint64_t internal, uint64_t purgeable, uint64_t wired, uint64_t compressed,
                      uint64_t page_size);

// Measures the CPU from now for at least 0.5 s, until the tick counters advance (they
// update about once a second), at most about 2.5 s. Returns the percentage or -1.
double cpu_pct_short(CpuTicks *start, CpuTicks *end, double *window_s);

// Fills everything except the CPU average (cpu_pct = -1).
void sys_sample_now(SysStats *s);

// One-shot reading: the CPU average since the previous one-shot run (e.g. the last menu bar
// refresh, remembered in a small file in the per-user temporary folder), or over a short
// measurement (cpu_pct_short) when there is no recent previous run.
void sys_sample_once(SysStats *s);

const char *mem_pressure_label(int level); // "normal", "warning", "critical" or NULL

#endif
