// Unit tests for the CPU and memory arithmetic (no dependence on the current load).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../src/sysstat.h"

static int failures = 0;

static void expect_near(const char *name, double got, double want) {
    if (fabs(got - want) > 1e-9) {
        printf("FAIL %s: got %g, want %g\n", name, got, want);
        failures++;
    } else {
        printf("ok   %s\n", name);
    }
}

int main(void) {
    CpuTicks a = {100, 1000}, b = {350, 2000};
    expect_near("cpu 25 % between snapshots", cpu_pct_between(a, b), 25.0);
    expect_near("cpu idle", cpu_pct_between(a, (CpuTicks){100, 1500}), 0.0);
    expect_near("cpu fully busy", cpu_pct_between(a, (CpuTicks){600, 1500}), 100.0);
    expect_near("no time passed", cpu_pct_between(a, a), -1);
    expect_near("counters restarted (reboot)", cpu_pct_between(b, a), -1);

    // 16 KB pages: app (1000 - 200) + wired 300 + compressed 100 = 1200 pages.
    expect_near("memory used", mem_used_bytes(1000, 200, 300, 100, 16384), 1200.0 * 16384);
    expect_near("purgeable above internal", mem_used_bytes(10, 50, 3, 2, 4096), 5.0 * 4096);

    expect_near("pressure labels", strcmp(mem_pressure_label(4), "critical") == 0 &&
                                       mem_pressure_label(0) == NULL, 1);

    SysStats s;
    sys_sample_now(&s);
    expect_near("live sample has memory", s.mem_used_b > 0 && s.mem_used_b <= s.mem_total_b, 1);
    expect_near("live sample has swap info", s.swap_used_b >= 0, 1);
    expect_near("live sample leaves cpu unknown", s.cpu_pct, -1);

    if (failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("all tests passed\n");
    return 0;
}
