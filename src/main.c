// powerbar: live power readings for MacBooks (charger, system load, battery),
// in the terminal or in the menu bar through SwiftBar.
#include <CoreFoundation/CoreFoundation.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "reading.h"
#include "sample.h"
#include "sysstat.h"

#ifndef POWERBAR_VERSION
#define POWERBAR_VERSION "dev"
#endif

extern char **environ;

static const char *PLUGIN_NAME_PREFIX = "powerbar.";
static const char *SWIFTBAR_ID = "com.ameba.SwiftBar";
static const char *PREFS_ID = "com.tackleit.powerbar";

static volatile sig_atomic_t stop_requested = 0;
static void on_signal(int sig) {
    (void)sig;
    stop_requested = 1;
}

static void usage(FILE *f) {
    fprintf(f,
            "powerbar %s: how many watts come from the charger, how many the Mac uses,\n"
            "and how many go into (or come out of) the battery, plus average CPU, memory\n"
            "and swap use. No sudo needed.\n"
            "\n"
            "Usage:\n"
            "  powerbar                  one reading\n"
            "  powerbar -w [SECONDS]     live view (default every 1 s); Ctrl+C prints averages\n"
            "  powerbar --csv [SECONDS]  CSV rows, e.g. powerbar --csv 5 > power.csv\n"
            "  powerbar -n COUNT ...     stop after COUNT readings (with -w or --csv)\n"
            "  powerbar --slow           use only the battery driver (refreshes once a minute)\n"
            "  powerbar --swiftbar       output for a SwiftBar menu bar plugin\n"
            "  powerbar plugin install [--interval SECONDS]   add powerbar to the menu bar\n"
            "  powerbar plugin uninstall                       remove it from the menu bar\n"
            "  powerbar menubar [ITEMS]  show or choose what the menu bar shows at all times,\n"
            "                            ITEMS: comma-separated power,battery,cpu,memory,swap\n"
            "  powerbar menubar toggle ITEM                    turn one item on or off\n"
            "  powerbar --version\n"
            "\n"
            "CPU is averaged since the previous run (or over about 1 s), with the 1, 5 and 15 min load;\n"
            "memory is counted like Activity Monitor's Memory Used.\n"
            "\n"
            "Menu bar: brew install --cask swiftbar && powerbar plugin install\n",
            POWERBAR_VERSION);
}

// ---------- formatting ----------

static void fmt_minutes(char *buf, size_t n, int m) {
    if (m < 0) {
        buf[0] = 0;
        return;
    }
    if (m < 60) snprintf(buf, n, "%d min", m);
    else snprintf(buf, n, "%d h %02d min", m / 60, m % 60);
}

static void headline(const Reading *r, State s, char *buf, size_t n) {
    char t[32];
    int len = snprintf(buf, n, "%s", state_title(s));
    if (r->percent >= 0 && len > 0 && (size_t)len < n)
        len += snprintf(buf + len, n - len, " · %d %%", r->percent);
    if (s == ST_CHARGING && r->minutes_to_full > 0) {
        fmt_minutes(t, sizeof t, r->minutes_to_full);
        if (len > 0 && (size_t)len < n) snprintf(buf + len, n - len, ", full in %s", t);
    } else if (!r->external && r->minutes_to_empty > 0) {
        fmt_minutes(t, sizeof t, r->minutes_to_empty);
        if (len > 0 && (size_t)len < n) snprintf(buf + len, n - len, ", %s left", t);
    }
}

// Detail lines shared by the terminal and the SwiftBar dropdown.
static int detail_lines(const Reading *r, char lines[][128], int max) {
    int k = 0;
    if (k < max) {
        if (r->external && r->adapter_w > 0)
            snprintf(lines[k++], 128, "From charger   %6.1f W   (charger %.0f W, %.1f V)", r->in_w,
                     r->adapter_w, r->adapter_v);
        else
            snprintf(lines[k++], 128, "From charger   %6.1f W", r->in_w);
    }
    if (k < max) snprintf(lines[k++], 128, "Mac uses       %6.1f W", r->load_w);
    if (r->has_battery && k < max)
        snprintf(lines[k++], 128, "Battery        %+6.1f W   (%.2f V, %+.2f A)", r->battery_w,
                 r->battery_v, r->battery_a);
    if (r->has_battery && (r->health_pct >= 0 || r->cycles >= 0) && k < max) {
        char h[32] = "", c[32] = "";
        if (r->health_pct >= 0) snprintf(h, sizeof h, "%.0f %% of design", r->health_pct);
        if (r->cycles >= 0) snprintf(c, sizeof c, "%s%d cycles", h[0] ? ", " : "", r->cycles);
        snprintf(lines[k++], 128, "Health         %s%s", h, c);
    }
    return k;
}

#define GiB (1024.0 * 1024.0 * 1024.0)

// "927 MB" below 1 GB, else "11.2 GB"; right-aligned in width characters.
static void fmt_size(char *buf, size_t n, double bytes, int width) {
    if (bytes < GiB) snprintf(buf, n, "%*.0f MB", width, bytes / (1024.0 * 1024.0));
    else snprintf(buf, n, "%*.1f GB", width, bytes / GiB);
}

static void fmt_window(char *buf, size_t n, double s) {
    if (s < 10) snprintf(buf, n, "%.1f s", s);
    else if (s < 90) snprintf(buf, n, "%.0f s", s);
    else snprintf(buf, n, "%.0f min", s / 60);
}

// CPU, memory and swap lines, aligned with detail_lines().
static int sys_lines(const SysStats *st, char lines[][128], int max) {
    int k = 0;
    char a[48], b[48];
    if (k < max && (st->cpu_pct >= 0 || st->load[0] >= 0)) {
        char cpu[24] = "     ?  ", extra[96] = "";
        int len = 0;
        if (st->cpu_pct >= 0) {
            snprintf(cpu, sizeof cpu, "%6.0f %%", st->cpu_pct);
            fmt_window(a, sizeof a, st->cpu_window_s);
            len = snprintf(extra, sizeof extra, "average over %s", a);
        }
        if (st->load[0] >= 0 && len >= 0 && (size_t)len < sizeof extra) {
            len += snprintf(extra + len, sizeof extra - len, "%sload %.2f %.2f %.2f", len ? "; " : "",
                            st->load[0], st->load[1], st->load[2]);
            if (st->ncpu > 0 && (size_t)len < sizeof extra)
                snprintf(extra + len, sizeof extra - len, " on %d cores", st->ncpu);
        }
        snprintf(lines[k++], 128, "CPU            %s   (%s)", cpu, extra);
    }
    if (k < max && st->mem_used_b > 0) {
        fmt_size(a, sizeof a, st->mem_used_b, 6);
        const char *pressure = mem_pressure_label(st->mem_pressure);
        if (st->mem_total_b > 0) {
            snprintf(b, sizeof b, "%.0f GB", st->mem_total_b / GiB);
            snprintf(lines[k++], 128, "Memory         %s  (of %s, %.0f %%%s%s)", a, b,
                     100.0 * st->mem_used_b / st->mem_total_b, pressure ? ", pressure " : "",
                     pressure ? pressure : "");
        } else {
            snprintf(lines[k++], 128, "Memory         %s", a);
        }
    }
    if (k < max && st->swap_used_b >= 0) {
        fmt_size(a, sizeof a, st->swap_used_b, 6);
        if (st->swap_total_b > 0) {
            fmt_size(b, sizeof b, st->swap_total_b, 0);
            snprintf(lines[k++], 128, "Swap           %s  (of %s allocated)", a, b);
        } else {
            snprintf(lines[k++], 128, "Swap           %s", a);
        }
    }
    return k;
}

static const char *source_label(Source s) {
    return s == SRC_SMC ? "SMC, live (about 1 s)" : "battery driver (refreshes about once a minute)";
}

// ---------- modes ----------

static int print_once(const Reading *r, const SysStats *st) {
    State s = classify(r);
    char head[160], lines[6][128];
    headline(r, s, head, sizeof head);
    printf("%s\n", head);
    int k = detail_lines(r, lines, 6);
    for (int i = 0; i < k; i++) printf("  %s\n", lines[i]);
    k = sys_lines(st, lines, 6);
    for (int i = 0; i < k; i++) printf("  %s\n", lines[i]);
    if (r->not_charging_code && r->external)
        printf("  macOS charging hold code: %ld\n", r->not_charging_code);
    const char *hint = state_hint(s);
    if (hint) printf("  Hint: %s\n", hint);
    printf("  Source: %s\n", source_label(r->source));
    return 0;
}

static void sleep_interruptible(double seconds) {
    struct timespec ts = {(time_t)seconds, (long)((seconds - (time_t)seconds) * 1e9)};
    while (!stop_requested && nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static int run_loop(bool csv, double interval, long count, bool allow_smc) {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (csv)
        printf("time,percent,charger_connected,state,charger_w,mac_w,battery_w,battery_v,"
               "battery_a,source,cpu_pct,mem_used_gb,swap_used_gb\n");
    else
        printf("%-8s  %9s  %9s  %9s  %5s  %5s  %8s  %8s  %s\n", "time", "charger", "mac",
               "battery", "batt", "cpu", "memory", "swap", "state");

    double sum_in = 0, sum_load = 0, sum_batt = 0, wh_in = 0, wh_load = 0;
    double sum_mem = 0, sum_swap = 0, max_swap = 0, last_cpu = -1;
    long n = 0, n_mem = 0, n_swap = 0;
    // CPU per row covers the time since the previous row; the session average covers
    // first_ticks..prev_ticks. Both start with a short measurement at session start.
    CpuTicks first_ticks = {0, 0}, prev_ticks = {0, 0};
    struct timespec t0, prev, now;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    prev = t0;

    while (!stop_requested && (count <= 0 || n < count)) {
        Reading r;
        if (!sample(&r, allow_smc)) {
            fprintf(stderr, "powerbar: no battery and no SMC power data on this Mac\n");
            return 2;
        }
        SysStats st;
        sys_sample_now(&st);
        CpuTicks ticks;
        if (n == 0) {
            double window;
            last_cpu = cpu_pct_short(&first_ticks, &prev_ticks, &window);
            if (last_cpu < 0) first_ticks.total = prev_ticks.total = 0;
        } else if (prev_ticks.total && cpu_ticks(&ticks) && ticks.total > prev_ticks.total) {
            last_cpu = cpu_pct_between(prev_ticks, ticks);
            prev_ticks = ticks;
        } else if (!prev_ticks.total && cpu_ticks(&prev_ticks)) {
            first_ticks = prev_ticks;
        }
        // The tick counters advance about once a second; with shorter intervals a row
        // without new ticks repeats the last value.
        st.cpu_pct = last_cpu;
        State s = classify(&r);
        clock_gettime(CLOCK_MONOTONIC, &now);
        double dt_h = ((now.tv_sec - prev.tv_sec) + (now.tv_nsec - prev.tv_nsec) / 1e9) / 3600.0;
        if (n > 0) {
            wh_in += r.in_w * dt_h;
            wh_load += r.load_w * dt_h;
        }
        prev = now;

        time_t wall = time(NULL);
        char ts[32];
        strftime(ts, sizeof ts, csv ? "%Y-%m-%dT%H:%M:%S" : "%H:%M:%S", localtime(&wall));
        char cpu[16] = "", mem[16] = "", swap[16] = "";
        if (csv) {
            if (st.cpu_pct >= 0) snprintf(cpu, sizeof cpu, "%.1f", st.cpu_pct);
            if (st.mem_used_b > 0) snprintf(mem, sizeof mem, "%.2f", st.mem_used_b / GiB);
            if (st.swap_used_b >= 0) snprintf(swap, sizeof swap, "%.2f", st.swap_used_b / GiB);
            printf("%s,%d,%d,%s,%.2f,%.2f,%.2f,%.3f,%.3f,%s,%s,%s,%s\n", ts, r.percent,
                   r.external ? 1 : 0, state_title(s), r.in_w, r.load_w, r.battery_w, r.battery_v,
                   r.battery_a, r.source == SRC_SMC ? "smc" : "ioreg", cpu, mem, swap);
        } else {
            snprintf(cpu, sizeof cpu, st.cpu_pct >= 0 ? "%4.0f%%" : "    ?", st.cpu_pct);
            if (st.mem_used_b > 0) fmt_size(mem, sizeof mem, st.mem_used_b, 5);
            if (st.swap_used_b >= 0) fmt_size(swap, sizeof swap, st.swap_used_b, 5);
            printf("%-8s  %7.1f W  %7.1f W  %+7.1f W  %4d%%  %5s  %8s  %8s  %s\n", ts, r.in_w,
                   r.load_w, r.battery_w, r.percent, cpu, mem, swap, state_title(s));
        }
        if (st.mem_used_b > 0) {
            sum_mem += st.mem_used_b;
            n_mem++;
        }
        if (st.swap_used_b >= 0) {
            sum_swap += st.swap_used_b;
            if (st.swap_used_b > max_swap) max_swap = st.swap_used_b;
            n_swap++;
        }

        sum_in += r.in_w;
        sum_load += r.load_w;
        sum_batt += r.battery_w;
        n++;
        if (count > 0 && n >= count) break;
        sleep_interruptible(interval);
    }

    if (!csv && n > 0) {
        double secs = (prev.tv_sec - t0.tv_sec) + (prev.tv_nsec - t0.tv_nsec) / 1e9;
        fprintf(stdout,
                "\nAverage over %ld readings (%.0f s): charger %.1f W, Mac %.1f W, battery %+.1f W\n"
                "Energy: %.2f Wh from the charger, %.2f Wh used by the Mac\n",
                n, secs, sum_in / n, sum_load / n, sum_batt / n, wh_in, wh_load);
        char cpu[32] = "?", mem[32] = "?", swap[32] = "?", peak[32] = "";
        double avg_cpu = first_ticks.total ? cpu_pct_between(first_ticks, prev_ticks) : -1;
        if (avg_cpu >= 0) snprintf(cpu, sizeof cpu, "%.0f %%", avg_cpu);
        if (n_mem) fmt_size(mem, sizeof mem, sum_mem / n_mem, 0);
        if (n_swap) {
            fmt_size(swap, sizeof swap, sum_swap / n_swap, 0);
            fmt_size(peak, sizeof peak, max_swap, 0);
        }
        printf("Average system use: CPU %s, memory %s, swap %s%s%s%s\n", cpu, mem, swap,
               n_swap ? " (peak " : "", n_swap ? peak : "", n_swap ? ")" : "");
    }
    return 0;
}

static void self_path(char *out, size_t n) {
    // Prefer the PATH entry (e.g. /opt/homebrew/bin/powerbar): it survives brew upgrades.
    const char *path = getenv("PATH");
    if (path) {
        char *copy = strdup(path), *save = NULL;
        for (char *dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
            char cand[PATH_MAX];
            snprintf(cand, sizeof cand, "%s/powerbar", dir);
            if (access(cand, X_OK) == 0 && cand[0] == '/') {
                snprintf(out, n, "%s", cand);
                free(copy);
                return;
            }
        }
        free(copy);
    }
    uint32_t size = (uint32_t)n;
    if (_NSGetExecutablePath(out, &size) != 0) snprintf(out, n, "powerbar");
}

static const char *battery_symbol(int pct) {
    if (pct < 0) return "battery.100";
    if (pct < 13) return "battery.0";
    if (pct < 38) return "battery.25";
    if (pct < 63) return "battery.50";
    if (pct < 88) return "battery.75";
    return "battery.100";
}

// ---------- what the menu bar shows at all times ----------

enum { MB_POWER = 1, MB_BATTERY = 2, MB_CPU = 4, MB_MEMORY = 8, MB_SWAP = 16 };
#define MB_DEFAULT MB_POWER

static const struct {
    const char *name, *alias, *label;
    int bit;
} MB_ITEMS[] = {
    {"power", "watts", "Power (W)", MB_POWER}, {"battery", "percent", "Battery %", MB_BATTERY},
    {"cpu", NULL, "CPU", MB_CPU},              {"memory", "ram", "Memory", MB_MEMORY},
    {"swap", NULL, "Swap", MB_SWAP},
};
#define MB_COUNT (int)(sizeof MB_ITEMS / sizeof MB_ITEMS[0])

static int mb_bit(const char *name, size_t len) {
    for (int i = 0; i < MB_COUNT; i++) {
        const char *a = MB_ITEMS[i].alias;
        if ((strlen(MB_ITEMS[i].name) == len && !strncmp(MB_ITEMS[i].name, name, len)) ||
            (a && strlen(a) == len && !strncmp(a, name, len)))
            return MB_ITEMS[i].bit;
    }
    return 0;
}

// Parses "power,cpu,swap". Returns false and names the first unknown item in bad.
static bool mb_parse(const char *list, int *mask, char *bad, size_t bad_n) {
    *mask = 0;
    for (const char *p = list; *p;) {
        while (*p == ',' || *p == ' ') p++;
        if (!*p) break;
        size_t len = strcspn(p, ", ");
        int bit = mb_bit(p, len);
        if (!bit) {
            if (bad) snprintf(bad, bad_n, "%.*s", (int)len, p);
            return false;
        }
        *mask |= bit;
        p += len;
    }
    return true;
}

static void mb_format(int mask, char *out, size_t n) {
    out[0] = 0;
    size_t len = 0;
    for (int i = 0; i < MB_COUNT && len < n; i++)
        if (mask & MB_ITEMS[i].bit)
            len += snprintf(out + len, n - len, "%s%s", len ? "," : "", MB_ITEMS[i].name);
}

static int mb_load(void) {
    CFStringRef app = CFStringCreateWithCString(NULL, PREFS_ID, kCFStringEncodingUTF8);
    CFPropertyListRef v = CFPreferencesCopyAppValue(CFSTR("MenuBarItems"), app);
    int mask = MB_DEFAULT;
    if (v && CFGetTypeID(v) == CFStringGetTypeID()) {
        char raw[256];
        int m;
        if (CFStringGetCString((CFStringRef)v, raw, sizeof raw, kCFStringEncodingUTF8) &&
            mb_parse(raw, &m, NULL, 0))
            mask = m;
    }
    if (v) CFRelease(v);
    CFRelease(app);
    return mask;
}

static bool mb_save(int mask) {
    char list[128];
    mb_format(mask, list, sizeof list);
    CFStringRef app = CFStringCreateWithCString(NULL, PREFS_ID, kCFStringEncodingUTF8);
    CFStringRef val = CFStringCreateWithCString(NULL, list, kCFStringEncodingUTF8);
    CFPreferencesSetAppValue(CFSTR("MenuBarItems"), val, app);
    bool ok = CFPreferencesAppSynchronize(app);
    CFRelease(val);
    CFRelease(app);
    return ok;
}

// Compact size for the menu bar: "903M", "1.2G", "11G".
static void fmt_size_short(char *buf, size_t n, double bytes) {
    if (bytes < GiB) snprintf(buf, n, "%.0fM", bytes / (1024.0 * 1024.0));
    else if (bytes < 10 * GiB) snprintf(buf, n, "%.1fG", bytes / GiB);
    else snprintf(buf, n, "%.0fG", bytes / GiB);
}

static void append(char *buf, size_t n, const char *part) {
    size_t len = strlen(buf);
    if (len < n) snprintf(buf + len, n - len, "%s%s", len ? "  " : "", part);
}

// The always-visible menu bar text: the chosen items, e.g. "31→12W  CPU 23%  RAM 11G".
static void menubar_title(const Reading *r, const SysStats *st, State s, int mask, char *out,
                          size_t n) {
    char part[48];
    out[0] = 0;
    if (mask & MB_POWER) {
        if (state_is_warning(s) || s == ST_CHARGING)
            snprintf(part, sizeof part, "%.0f→%.0fW", r->in_w, r->load_w);
        else
            snprintf(part, sizeof part, "%.0fW", r->load_w);
        append(out, n, part);
    }
    if ((mask & MB_BATTERY) && r->has_battery && r->percent >= 0) {
        snprintf(part, sizeof part, "%d%%", r->percent);
        append(out, n, part);
    }
    if ((mask & MB_CPU) && st->cpu_pct >= 0) {
        snprintf(part, sizeof part, "CPU %.0f%%", st->cpu_pct);
        append(out, n, part);
    }
    if ((mask & MB_MEMORY) && st->mem_used_b > 0) {
        char sz[16];
        fmt_size_short(sz, sizeof sz, st->mem_used_b);
        snprintf(part, sizeof part, "RAM %s", sz);
        append(out, n, part);
    }
    if ((mask & MB_SWAP) && st->swap_used_b >= 0) {
        char sz[16];
        fmt_size_short(sz, sizeof sz, st->swap_used_b);
        snprintf(part, sizeof part, "Swap %s", sz);
        append(out, n, part);
    }
}

static int print_swiftbar(const Reading *r, const SysStats *st) {
    State s = classify(r);
    const char *red = "#e0443e";
    int mask = mb_load();
    char title[160], icon[48];
    menubar_title(r, st, s, mask, title, sizeof title);
    if (!title[0]) menubar_title(r, st, s, MB_POWER, title, sizeof title);
    if (state_is_warning(s))
        snprintf(icon, sizeof icon, "exclamationmark.triangle.fill color=%s", red);
    else if (s == ST_CHARGING)
        snprintf(icon, sizeof icon, "bolt.fill");
    else if (r->external)
        snprintf(icon, sizeof icon, "powerplug.fill");
    else
        snprintf(icon, sizeof icon, "%s", battery_symbol(r->percent));
    printf("%s | sfimage=%s\n", title, icon);

    printf("---\n");
    char head[160], lines[6][128];
    headline(r, s, head, sizeof head);
    if (state_is_warning(s)) printf("%s | color=%s\n", head, red);
    else printf("%s\n", head);
    int k = detail_lines(r, lines, 6);
    for (int i = 0; i < k; i++) printf("%s | font=Menlo size=12\n", lines[i]);
    const char *hint = state_hint(s);
    if (hint) printf("%s | size=12\n", hint);
    printf("Source: %s | size=11 color=gray\n", source_label(r->source));
    printf("---\n");
    k = sys_lines(st, lines, 6);
    for (int i = 0; i < k; i++) {
        bool warn = i == 1 && st->mem_pressure >= 2;
        printf("%s | font=Menlo size=12%s%s\n", lines[i], warn ? " color=" : "", warn ? red : "");
    }
    if (k) printf("---\n");
    char self[PATH_MAX];
    self_path(self, sizeof self);
    printf("Live view in Terminal | bash=\"%s\" param1=-w terminal=true\n", self);
    printf("Show in menu bar\n");
    for (int i = 0; i < MB_COUNT; i++)
        printf("--%s | bash=\"%s\" param1=menubar param2=toggle param3=%s terminal=false "
               "refresh=true checked=%s\n",
               MB_ITEMS[i].label, self, MB_ITEMS[i].name, (mask & MB_ITEMS[i].bit) ? "true" : "false");
    printf("Refresh | refresh=true\n");
    return 0;
}

// ---------- SwiftBar plugin install ----------

static bool swiftbar_installed(void) {
    char p[PATH_MAX];
    const char *home = getenv("HOME");
    if (access("/Applications/SwiftBar.app", F_OK) == 0) return true;
    snprintf(p, sizeof p, "%s/Applications/SwiftBar.app", home ? home : "");
    return access(p, F_OK) == 0;
}

static int run_cmd(char *const argv[]) {
    pid_t pid;
    if (posix_spawn(&pid, argv[0], NULL, NULL, argv, environ) != 0) return -1;
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static bool mkdirs(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
            *p = '/';
        }
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

// Returns SwiftBar's plugin folder, configuring a default one if SwiftBar has none yet.
static bool plugin_dir(char *out, size_t n, bool create) {
    const char *home = getenv("HOME");
    if (!home) return false;
    CFStringRef app = CFStringCreateWithCString(NULL, SWIFTBAR_ID, kCFStringEncodingUTF8);
    CFPropertyListRef v = CFPreferencesCopyAppValue(CFSTR("PluginDirectory"), app);
    bool ok = false;
    if (v && CFGetTypeID(v) == CFStringGetTypeID()) {
        char raw[PATH_MAX];
        if (CFStringGetCString((CFStringRef)v, raw, sizeof raw, kCFStringEncodingUTF8)) {
            if (raw[0] == '~') snprintf(out, n, "%s%s", home, raw + 1);
            else snprintf(out, n, "%s", raw);
            ok = true;
        }
    }
    if (v) CFRelease(v);
    if (!ok && create) {
        snprintf(out, n, "%s/Library/Application Support/SwiftBar/Plugins", home);
        CFStringRef dir = CFStringCreateWithCString(NULL, out, kCFStringEncodingUTF8);
        CFPreferencesSetAppValue(CFSTR("PluginDirectory"), dir, app);
        CFPreferencesAppSynchronize(app);
        CFRelease(dir);
        ok = true;
    }
    CFRelease(app);
    if (ok && create && !mkdirs(out)) return false;
    return ok;
}

// Removes earlier powerbar plugins (powerbar.<interval>.sh) from the folder.
static int remove_plugins(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int removed = 0;
    size_t plen = strlen(PLUGIN_NAME_PREFIX);
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t len = strlen(e->d_name);
        if (strncmp(e->d_name, PLUGIN_NAME_PREFIX, plen) != 0 || len < plen + 3 ||
            strcmp(e->d_name + len - 3, ".sh") != 0)
            continue;
        char p[PATH_MAX];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (unlink(p) == 0) removed++;
    }
    closedir(d);
    return removed;
}

static void refresh_swiftbar(void) {
    char *argv[] = {"/usr/bin/open", "-g", "swiftbar://refreshallplugins", NULL};
    run_cmd(argv);
}

static int plugin_install(int interval) {
    char dir[PATH_MAX], self[PATH_MAX], file[PATH_MAX];
    if (!plugin_dir(dir, sizeof dir, true)) {
        fprintf(stderr, "powerbar: cannot find or create the SwiftBar plugin folder\n");
        return 1;
    }
    remove_plugins(dir);
    self_path(self, sizeof self);
    snprintf(file, sizeof file, "%s/%s%ds.sh", dir, PLUGIN_NAME_PREFIX, interval);
    FILE *f = fopen(file, "w");
    if (!f) {
        fprintf(stderr, "powerbar: cannot write %s: %s\n", file, strerror(errno));
        return 1;
    }
    fprintf(f,
            "#!/bin/bash\n"
            "# <xbar.title>powerbar</xbar.title>\n"
            "# <xbar.version>%s</xbar.version>\n"
            "# <xbar.author>TackleIt</xbar.author>\n"
            "# <xbar.desc>Live charger, Mac and battery power.</xbar.desc>\n"
            "# <swiftbar.hideAbout>true</swiftbar.hideAbout>\n"
            "# <swiftbar.hideRunInTerminal>true</swiftbar.hideRunInTerminal>\n"
            "# Installed by `powerbar plugin install`; remove with `powerbar plugin uninstall`.\n"
            "export PATH=\"/opt/homebrew/bin:/usr/local/bin:$PATH\"\n"
            "if command -v powerbar >/dev/null; then exec powerbar --swiftbar; fi\n"
            "exec \"%s\" --swiftbar\n",
            POWERBAR_VERSION, self);
    fclose(f);
    chmod(file, 0755);
    printf("Installed menu bar plugin: %s (refresh every %d s)\n", file, interval);

    if (!swiftbar_installed()) {
        printf("SwiftBar is not installed. Install it to see powerbar in the menu bar:\n"
               "  brew install --cask swiftbar && open -a SwiftBar\n");
        return 0;
    }
    char *open_app[] = {"/usr/bin/open", "-g", "-a", "SwiftBar", NULL};
    run_cmd(open_app);
    refresh_swiftbar();
    printf("SwiftBar refreshed. Tip: SwiftBar > Preferences > Launch at Login.\n");
    return 0;
}

static int plugin_uninstall(void) {
    char dir[PATH_MAX];
    if (!plugin_dir(dir, sizeof dir, false)) {
        printf("SwiftBar has no plugin folder; nothing to remove.\n");
        return 0;
    }
    int n = remove_plugins(dir);
    printf(n ? "Removed the powerbar menu bar plugin.\n" : "No powerbar plugin found in %s\n", dir);
    if (n && swiftbar_installed()) refresh_swiftbar();
    return 0;
}

static int menubar_cmd(int argc, char **argv) {
    int mask = mb_load();
    char list[128], bad[64];
    if (argc >= 3) {
        int m;
        if (!strcmp(argv[2], "toggle") && argc == 4) {
            int bit = mb_bit(argv[3], strlen(argv[3]));
            if (!bit) {
                fprintf(stderr, "powerbar: unknown item %s (power, battery, cpu, memory, swap)\n",
                        argv[3]);
                return 1;
            }
            mask ^= bit;
        } else if (!strcmp(argv[2], "toggle")) {
            fprintf(stderr, "powerbar: toggle needs one item: power, battery, cpu, memory, swap\n");
            return 1;
        } else if (argc == 3 && mb_parse(argv[2], &m, bad, sizeof bad)) {
            mask = m;
        } else {
            fprintf(stderr, "powerbar: unknown item %s (power, battery, cpu, memory, swap)\n",
                    argc == 3 ? bad : argv[2]);
            return 1;
        }
        if (!mb_save(mask)) {
            fprintf(stderr, "powerbar: cannot save the setting\n");
            return 1;
        }
        // From the SwiftBar menu, SwiftBar refreshes the plugin itself.
        if (!getenv("SWIFTBAR") && swiftbar_installed()) refresh_swiftbar();
    }
    mb_format(mask, list, sizeof list);
    printf("Menu bar shows: %s%s\n", list[0] ? list : "power",
           list[0] ? "" : " (nothing chosen, so power)");
    if (argc < 3)
        printf("Change: powerbar menubar power,cpu,memory,swap (items: power, battery, cpu, "
               "memory, swap)\n       or use \"Show in menu bar\" in the powerbar menu.\n");
    return 0;
}

// ---------- main ----------

static bool parse_seconds(const char *s, double *out) {
    if (!s) return false;
    char *end;
    double v = strtod(s, &end);
    if (end == s || *end || v <= 0) return false;
    *out = v;
    return true;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "plugin") == 0) {
        if (argc >= 3 && strcmp(argv[2], "install") == 0) {
            int interval = 5;
            for (int i = 3; i < argc; i++) {
                double v;
                if (strcmp(argv[i], "--interval") == 0 && parse_seconds(argv[i + 1], &v) &&
                    v >= 1 && v <= 3600) {
                    interval = (int)v;
                    i++;
                } else {
                    fprintf(stderr, "powerbar: --interval needs 1..3600 seconds\n");
                    return 1;
                }
            }
            return plugin_install(interval);
        }
        if (argc == 3 && strcmp(argv[2], "uninstall") == 0) return plugin_uninstall();
        usage(stderr);
        return 1;
    }

    if (argc >= 2 && strcmp(argv[1], "menubar") == 0) return menubar_cmd(argc, argv);

    enum { ONCE, WATCH, CSV, SWIFTBAR } mode = ONCE;
    double interval = 1;
    long count = 0;
    bool allow_smc = true;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-w") || !strcmp(a, "--watch") || !strcmp(a, "--csv")) {
            mode = strcmp(a, "--csv") ? WATCH : CSV;
            if (i + 1 < argc && parse_seconds(argv[i + 1], &interval)) i++;
        } else if (!strcmp(a, "-n") && i + 1 < argc) {
            count = strtol(argv[++i], NULL, 10);
        } else if (!strcmp(a, "--slow")) {
            allow_smc = false;
        } else if (!strcmp(a, "--swiftbar")) {
            mode = SWIFTBAR;
        } else if (!strcmp(a, "--version")) {
            printf("powerbar %s\n", POWERBAR_VERSION);
            return 0;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "powerbar: unknown option %s\n\n", a);
            usage(stderr);
            return 1;
        }
    }

    if (mode == WATCH || mode == CSV) return run_loop(mode == CSV, interval, count, allow_smc);

    Reading r;
    if (!sample(&r, allow_smc)) {
        if (mode == SWIFTBAR) {
            printf("⚡? | color=gray\n---\nNo battery or power data on this Mac\n");
            return 0;
        }
        fprintf(stderr, "powerbar: no battery and no SMC power data on this Mac\n");
        return 2;
    }
    SysStats st;
    sys_sample_once(&st);
    return mode == SWIFTBAR ? print_swiftbar(&r, &st) : print_once(&r, &st);
}
