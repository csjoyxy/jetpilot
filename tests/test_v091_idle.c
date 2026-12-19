/* test_v091_idle.c — v0.9.1 / Build 36 idle, config reload & SELF accounting regression suite.
 *
 * Covers:
 *   [1] F1: stat-gated config.txt reload (n_cfg_parse unchanged on same stamp, atomic local staging
 *       with rollback on mid-read ferror, single s_config_stamp consumer, should_stop() no repeat fopen)
 *   [2] F2: missing config.txt preserves prior rules & g_applied (no RETURN / no applied wipe),
 *       no sleep(5) hot loop, single WARN on missing & single INFO on recovery
 *   [3] F3: locked-screen backoff sequence 10,10,60,120,180,180..., 5 reset triggers,
 *       LOCKED_MAX_SECS + 30 < JP_SNAPSHOT_TTL_SECS assert, shorter pulse gate priority
 *   [4] SELF: 7 wakeup buckets, DIAG_OFF independent SELF emit, pulse_calc_cpu_ms reuse,
 *       hourly counter zeroing, TSan concurrency on atomic pulse_worker_ms & n_get_list
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static FILE *jp_real_fopen(const char *path, const char *mode) {
    return fopen(path, mode);
}
static int jp_real_ferror(FILE *fp) {
    return ferror(fp);
}

static int g_test_cfg_fopen_count = 0;
static int g_test_inject_ferror = 0;
static FILE *g_test_injected_fp = NULL;

static FILE *jp_test_fopen(const char *path, const char *mode);
static int jp_test_ferror(FILE *fp);

#define JP_TEST_LOG_SINK 1

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define main jp_daemon_main
#define fopen jp_test_fopen
#define ferror jp_test_ferror
#include "jetpilotd.c"
#undef ferror
#undef fopen
#undef main
#pragma GCC diagnostic pop

static FILE *jp_test_fopen(const char *path, const char *mode) {
    FILE *fp = jp_real_fopen(path, mode);
    if (path && strcmp(path, CONFIG_PATH) == 0 && mode && mode[0] == 'r') {
        g_test_cfg_fopen_count++;
        if (g_test_inject_ferror && fp) {
            g_test_injected_fp = fp;
        }
    }
    return fp;
}

static int jp_test_ferror(FILE *fp) {
    if (g_test_inject_ferror && fp && fp == g_test_injected_fp) {
        return 1;
    }
    return jp_real_ferror(fp);
}

/* ---- Captured test log sink ---- */
#define TEST_LOG_MAX 128
static char g_test_logs[TEST_LOG_MAX][1024];
static int g_test_log_count = 0;

static void jp_test_log_sink(const char *line) {
    if (!line) return;
    if (g_test_log_count < TEST_LOG_MAX) {
        snprintf(g_test_logs[g_test_log_count], sizeof(g_test_logs[g_test_log_count]), "%s", line);
        g_test_log_count++;
    }
}

static void test_logs_reset(void) {
    pthread_mutex_lock(&s_log_mutex);
    g_test_log_count = 0;
    memset(g_test_logs, 0, sizeof(g_test_logs));
    pthread_mutex_unlock(&s_log_mutex);
}

static int test_logs_count_substr(const char *needle) {
    int cnt = 0;
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (strstr(g_test_logs[i], needle) != NULL) cnt++;
    }
    pthread_mutex_unlock(&s_log_mutex);
    return cnt;
}

static int test_logs_find_last(const char *needle, char *out, size_t out_sz) {
    int found = 0;
    pthread_mutex_lock(&s_log_mutex);
    for (int i = g_test_log_count - 1; i >= 0; i--) {
        if (strstr(g_test_logs[i], needle) != NULL) {
            snprintf(out, out_sz, "%s", g_test_logs[i]);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&s_log_mutex);
    return found;
}

/* ---- Controllable Darwin / rusage / memorystatus stubs ---- */
static struct rusage_info_v4 g_mock_rusage;
static int g_mock_rusage_rc = 0;

int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
    (void)pid;
    if (buffer && buffersize > 0) ((char *)buffer)[0] = '\0';
    return 0;
}
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize) {
    (void)pid; (void)flavor; (void)arg; (void)buffer; (void)buffersize;
    return 0;
}
int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer) {
    (void)pid; (void)flavor;
    if (g_mock_rusage_rc != 0) return g_mock_rusage_rc;
    if (buffer) memcpy(buffer, &g_mock_rusage, sizeof(g_mock_rusage));
    return 0;
}
int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)flags;
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST && pid == 0) {
        if (!buffer || buffersize == 0) return (int)sizeof(memorystatus_priority_entry_t);
        if (buffersize >= sizeof(memorystatus_priority_entry_t)) {
            memset(buffer, 0, sizeof(memorystatus_priority_entry_t));
            return (int)sizeof(memorystatus_priority_entry_t);
        }
    }
    return 0;
}
int mach_timebase_info(mach_timebase_info_data_t *info) {
    if (info) { info->numer = 1; info->denom = 1; }
    return 0;
}
int sysctl(const int *name, unsigned namelen, void *oldp, size_t *oldlenp,
           const void *newp, size_t newlen) {
    (void)name; (void)namelen; (void)oldp; (void)oldlenp; (void)newp; (void)newlen;
    return 0;
}
int sysctlbyname(const char *name, void *oldp, size_t *oldlenp,
                 const void *newp, size_t newlen) {
    (void)name; (void)oldp; (void)oldlenp; (void)newp; (void)newlen;
    return 0;
}
uint32_t notify_register_file_descriptor(const char *name, int *notify_fd,
                                         int flags, int *notify_token) {
    (void)name; (void)notify_fd; (void)flags; (void)notify_token;
    return 1;
}
uint32_t notify_get_state(int token, uint64_t *state) {
    (void)token;
    if (state) *state = 0;
    return 1;
}
const CFAllocatorRef kCFAllocatorDefault = 0;
const CFBooleanRef kCFBooleanTrue = 0;
const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks = {0, 0, 0, 0};
const CFDictionaryKeyCallBacks kCFTypeDictionaryValueCallBacks = {0, 0, 0, 0};
CFURLRef CFURLCreateFromFileSystemRepresentation(CFAllocatorRef alloc,
        const UInt8 *path, CFIndex pathLen, bool isDirectory) {
    (void)alloc; (void)path; (void)pathLen; (void)isDirectory;
    return 0;
}
CFBundleRef CFBundleCreate(CFAllocatorRef alloc, CFURLRef url) {
    (void)alloc; (void)url;
    return 0;
}
CFStringRef CFBundleGetIdentifier(CFBundleRef bundle) { (void)bundle; return 0; }
bool CFStringGetCString(CFStringRef str, char *buffer, CFIndex bufferSize, unsigned encoding) {
    (void)str; (void)buffer; (void)bufferSize; (void)encoding;
    return 0;
}
CFStringRef CFStringCreateWithCString(CFAllocatorRef alloc, const char *cStr, unsigned encoding) {
    (void)alloc; (void)cStr; (void)encoding;
    return 0;
}
void CFRelease(const void *cf) { (void)cf; }

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", (msg), __LINE__); g_fail++; } \
} while (0)

static void write_file_atomic(const char *path, const char *content) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = jp_real_fopen(tmp, "w");
    if (!f) return;
    fputs(content, f);
    fclose(f);
    rename(tmp, path);
}

static char *read_jetpilotd_source(void) {
    const char *cands[3] = { getenv("JP_SOURCE"), "src/jetpilotd.c", "../src/jetpilotd.c" };
    for (int i = 0; i < 3; i++) {
        if (!cands[i] || !cands[i][0]) continue;
        FILE *f = jp_real_fopen(cands[i], "r");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n <= 0) { fclose(f); continue; }
        char *buf = malloc((size_t)n + 1);
        if (!buf) { fclose(f); continue; }
        size_t rd = fread(buf, 1, (size_t)n, f);
        fclose(f);
        buf[rd] = '\0';
        return buf;
    }
    return NULL;
}

static int count_substr(const char *hay, const char *needle) {
    int c = 0;
    size_t nl = strlen(needle);
    if (!hay || nl == 0) return 0;
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        c++;
        p += nl;
    }
    return c;
}

static void reset_config_test_env(void) {
    mkdir(CONFIG_DIR, 0755);
    unlink(CONFIG_PATH);
    unlink(FLAG_PATH);
    memset(&s_config_stamp, 0, sizeof(s_config_stamp));
    g_config_missing = 0;
    g_config_ever_loaded = 0;
    g_config_stop_requested = 0;
    g_got_sigterm = 0;
    g_nprotect = 0;
    g_ndemote = 0;
    g_has_bid_rules = 0;
    g_napplied = 0;
    g_loglevel = JP_LOG_INFO;
    g_self.n_cfg_parse = 0;
    g_test_cfg_fopen_count = 0;
    g_test_inject_ferror = 0;
    g_test_injected_fp = NULL;
    test_logs_reset();
}

/* [1] F1: stat-gated config.txt reload + atomic staging + should_stop no duplicate fopen */
static void test_f1_config_stat_gate(void) {
    reset_config_test_env();
    write_file_atomic(FLAG_PATH, "run\n");
    write_file_atomic(CONFIG_PATH,
        "protect bid:com.tencent.xin 90\n"
        "demote com.game.foo 20\n"
        "loglevel info\n");

    int changed = -1;
    CHECK(load_config(&changed) == 0 && changed == 1, "F1 initial load succeeds and changed==1");
    CHECK(g_self.n_cfg_parse == 1 && g_test_cfg_fopen_count == 1, "F1 initial parse fopens once");
    CHECK(g_nprotect == 1 && g_ndemote == 1 && g_has_bid_rules == 1, "F1 initial rules loaded");

    /* Unchanged stamp: 5 calls to load_config & should_stop perform ZERO fopens */
    for (int i = 0; i < 5; i++) {
        changed = -1;
        CHECK(load_config(&changed) == 0 && changed == 0, "F1 unchanged returns 0 and changed==0");
        CHECK(should_stop() == 0, "F1 should_stop returns 0 when unchanged");
    }
    CHECK(g_self.n_cfg_parse == 1, "F1 unchanged never increments n_cfg_parse");
    CHECK(g_test_cfg_fopen_count == 1, "F1 unchanged load_config+should_stop does zero extra fopens");

    /* Mid-read ferror on changed file -> fail-closed, NO partial update */
    write_file_atomic(CONFIG_PATH,
        "protect bid:com.new.app 95\n"
        "loglevel warning\n");
    g_test_inject_ferror = 1;
    changed = -1;
    CHECK(load_config(&changed) == -1 && changed == 0, "F1 mid-read ferror fails cleanly");
    CHECK(g_nprotect == 1 && strcmp(g_protect[0].frag, "bid:com.tencent.xin") == 0 &&
          g_ndemote == 1 && g_loglevel == JP_LOG_INFO,
          "F1 mid-read ferror preserves old protect/demote/loglevel with zero half-update");
    g_test_inject_ferror = 0;
    g_test_injected_fp = NULL;

    /* Next load sees open_failed=1, reparses & recovers cleanly */
    changed = -1;
    CHECK(load_config(&changed) == 0 && changed == 1, "F1 retries and succeeds after read_fail clears");
    CHECK(g_nprotect == 1 && strcmp(g_protect[0].frag, "bid:com.new.app") == 0 &&
          g_protect[0].target == 95 && g_ndemote == 0 && g_loglevel == JP_LOG_WARN,
          "F1 new config + loglevel applied atomically");
    uint32_t parses_after_update = g_self.n_cfg_parse;
    int fopens_after_update = g_test_cfg_fopen_count;
    CHECK(should_stop() == 0, "F1 should_stop after update returns 0");
    CHECK(g_test_cfg_fopen_count == fopens_after_update, "F1 should_stop after update zero extra fopen");

    /* Write "stop" into config.txt -> should_stop detects stat change immediately */
    write_file_atomic(CONFIG_PATH, "stop\nprotect bid:com.new.app 95\n");
    CHECK(should_stop() == 1, "F1 should_stop detects newly written stop command");
    CHECK(g_test_cfg_fopen_count == fopens_after_update + 1, "F1 should_stop opened once on stat change");

    /* Reload clears stop when normal config restored */
    write_file_atomic(CONFIG_PATH, "protect bid:com.new.app 95\n");
    CHECK(load_config(&changed) == 0 && changed == 1 && g_config_stop_requested == 0,
          "F1 restoring normal config clears cached stop flag");
    CHECK(should_stop() == 0, "F1 should_stop returns 0 after stop cleared");
    (void)parses_after_update;

    /* Static assertion: s_config_stamp consumed by jp_file_stat_changed only once in jetpilotd.c */
    char *jsrc = read_jetpilotd_source();
    CHECK(jsrc != NULL, "F1 read src/jetpilotd.c for static assertion");
    if (jsrc) {
        CHECK(count_substr(jsrc, "jp_file_stat_changed(CONFIG_PATH, &s_config_stamp") == 1,
              "F1 jetpilotd.c consumes s_config_stamp via jp_file_stat_changed exactly once");
        free(jsrc);
    }

    printf("[1] F1 config stat-gate + atomic parse + should_stop OK\n");
}

/* [2] F2: missing config preserves prior rules + g_applied, no hot loop, 1 WARN + 1 INFO */
static void test_f2_missing_config_preserve_and_logs(void) {
    reset_config_test_env();
    write_file_atomic(FLAG_PATH, "run\n");
    write_file_atomic(CONFIG_PATH, "protect bid:com.tencent.xin 90\n");
    int changed = 0;
    CHECK(load_config(&changed) == 0 && changed == 1, "F2 initial load succeeds");

    /* Simulate active protected pid in g_applied */
    g_napplied = 1;
    memset(&g_applied[0], 0, sizeof(g_applied[0]));
    g_applied[0].pid = 4321;
    g_applied[0].band = 90;
    g_applied[0].orig = 30;
    g_applied[0].orig_known = 1;
    g_applied[0].has_identity = 1;
    snprintf(g_applied[0].bid, sizeof(g_applied[0].bid), "com.tencent.xin");

    /* Delete config.txt -> repeated calls must preserve rules, keep g_applied, log 1 WARN, 0 fopens */
    unlink(CONFIG_PATH);
    test_logs_reset();
    int fopens_before_missing = g_test_cfg_fopen_count;
    for (int i = 0; i < 6; i++) {
        changed = -1;
        CHECK(load_config(&changed) == -1 && changed == 0, "F2 missing config returns -1 and changed==0");
        CHECK(should_stop() == 0, "F2 should_stop stays 0 without fopen while missing");
    }
    CHECK(g_nprotect == 1 && strcmp(g_protect[0].frag, "bid:com.tencent.xin") == 0,
          "F2 missing config keeps previous g_protect rules");
    CHECK(g_config_ever_loaded == 1,
          "F2 g_config_ever_loaded stays 1 after config.txt disappears");
    CHECK(g_napplied == 1 && g_applied[0].pid == 4321 && g_applied[0].band == 90,
          "F2 missing config does NOT trigger RETURN or wipe g_applied");
    CHECK(g_test_cfg_fopen_count == fopens_before_missing,
          "F2 missing config avoids fopen when stat shows absent");
    CHECK(test_logs_count_substr("config.txt missing") == 1,
          "F2 emits exactly 1 WARN across repeated missing checks");

    /* Recreate config.txt -> emits exactly 1 recovery INFO */
    write_file_atomic(CONFIG_PATH, "protect bid:com.tencent.xin 90\n");
    changed = -1;
    CHECK(load_config(&changed) == 0 && changed == 1, "F2 recovery succeeds with changed==1");
    CHECK(test_logs_count_substr("config.txt recovered") == 1,
          "F2 emits exactly 1 INFO on recovery");
    changed = -1;
    CHECK(load_config(&changed) == 0 && changed == 0, "F2 steady after recovery");
    CHECK(test_logs_count_substr("config.txt recovered") == 1 &&
          test_logs_count_substr("config.txt missing") == 1,
          "F2 zero duplicate logs after recovery");

    /* Static check: main loop must no longer sleep(BACKOFF_BASE_SECS) or sleep(5),
     * must keep mempressure_round running on missing config, and must settle SELF before n_slow_round++ */
    char *jsrc = read_jetpilotd_source();
    CHECK(jsrc != NULL, "F2 read src/jetpilotd.c");
    if (jsrc) {
        const char *m = strstr(jsrc, "int main(");
        CHECK(m != NULL && strstr(m, "sleep(BACKOFF_BASE_SECS)") == NULL &&
              strstr(m, "sleep(5)") == NULL,
              "F2 main() no longer sleeps in a 5s hot loop on missing config");
        if (m) {
            const char *p_self = strstr(m, "self_hourly_check(diag_tm.tm_hour, now_mono_start);");
            const char *p_slow = strstr(m, "g_self.n_slow_round++;");
            CHECK(p_self != NULL && p_slow != NULL && p_self < p_slow,
                  "SELF hourly check runs before g_self.n_slow_round++");
            CHECK(strstr(m, "int run_cfg_rules = (!cfg_missing_now || g_config_ever_loaded);") != NULL,
                  "F2 main() uses run_cfg_rules so preserved rules & mempressure_round stay active");
            CHECK(strstr(m, "g_locked_passes = jp_locked_backoff_next_passes(g_locked_passes, g_locked, wait_reason);") != NULL,
                  "F3 main() advances g_locked_passes via jp_locked_backoff_next_passes");
            CHECK(strstr(m, "jp_e2_round_is_idle(") != NULL,
                  "Build 48 main() computes E2 idle via jp_e2_round_is_idle");
        }
        free(jsrc);
    }

    printf("[2] F2 missing config preservation & log edge-trigger OK\n");
}

/* [3] F3: locked-screen backoff sequence, 5 resets, static TTL cap, gate priority */
static void test_f3_locked_backoff(void) {
    const int expected[10] = { 10, 10, 60, 120, 180, 180, 180, 180, 180, 180 };
    for (int i = 0; i < 10; i++) {
        CHECK(jp_locked_backoff_secs(i) == expected[i], "F3 locked backoff step matches 10,10,60,120,180...");
    }
    CHECK(jp_locked_backoff_secs(-1) == 10, "F3 negative passes clamped to 10");
    CHECK(LOCKED_MAX_SECS == 180 && (LOCKED_MAX_SECS + 30) < JP_SNAPSHOT_TTL_SECS,
          "F3 LOCKED_MAX_SECS strictly below JP_SNAPSHOT_TTL_SECS with margin");

    /* All 5 reset conditions */
    CHECK(jp_locked_backoff_should_reset(0, 0, 0, 0, 0) == 0, "F3 pure idle does not reset");
    CHECK(jp_locked_backoff_should_reset(1, 0, 0, 0, 0) == 1, "F3 RAISE/LOWER/DEMOTE/RETURN resets");
    CHECK(jp_locked_backoff_should_reset(0, 1, 0, 0, 0) == 1, "F3 APPMON event resets");
    CHECK(jp_locked_backoff_should_reset(0, 0, 1, 0, 0) == 1, "F3 lock state change resets");
    CHECK(jp_locked_backoff_should_reset(0, 0, 0, 1, 0) == 1, "F3 config change resets");
    CHECK(jp_locked_backoff_should_reset(0, 0, 0, 0, 1) == 1, "F3 bands.req resets");

    /* Shorter pulse gate overrides 180s locked base_secs and reports wait reason */
    time_t mono = 50000;
    time_t wall = time(NULL);
    char today[16];
    struct tm tm_now;
    localtime_r(&wall, &tm_now);
    strftime(today, sizeof(today), "%Y-%m-%d", &tm_now);

    g_pulse_cfg_file_absent = 0;
    g_npulse_rules = 1;
    memset(&g_pulse_rules[0], 0, sizeof(g_pulse_rules[0]));
    snprintf(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.prop.gate");
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 300;
    g_pulse_rules[0].n_min = 10;
    g_pulse_rules[0].daymax = 6;
    g_pulse_rules[0].delay_s = 10;

    g_npulse_app_states = 1;
    memset(&g_pulse_app_states[0], 0, sizeof(g_pulse_app_states[0]));
    snprintf(g_pulse_app_states[0].bid, sizeof(g_pulse_app_states[0].bid), "com.prop.gate");
    snprintf(g_pulse_app_states[0].day_date, sizeof(g_pulse_app_states[0].day_date), "%s", today);
    snprintf(g_pulse_global_today_date, sizeof(g_pulse_global_today_date), "%s", today);
    g_pulse_global_today_count = 0;
    g_pulse_ctrl_global_today_count = 0;
    g_pulse_app_states[0].tracked_pid = 8001;

    /* Branch A: 250ms transition gate beats 180s */
    g_pulse_app_states[0].in_bg = 0;
    g_pulse_app_states[0].appmon_bg_pending_mono = mono - 1;
    int open = 0, reason = -1;
    int wms = pulse_next_wait_ms(mono, 180, &open, &reason);
    CHECK(open == 1 && wms == 250 && reason == JP_WAIT_REASON_GATE_250,
          "F3 250ms gate overrides 180s and reports GATE_250");

    /* Branch B: 5s gate beats 180s */
    g_pulse_app_states[0].appmon_bg_pending_mono = 0;
    g_pulse_app_states[0].in_bg = 1;
    g_pulse_app_states[0].bg_start_mono = mono - 2;
    g_pulse_app_states[0].last_fg_seen_mono = mono - 2;
    g_pulse_app_states[0].first_bg_seen_mono = mono - 2;
    wms = pulse_next_wait_ms(mono, 180, &open, &reason);
    CHECK(open == 1 && wms == 5000 && reason == JP_WAIT_REASON_GATE_5S,
          "F3 5s gate overrides 180s and reports GATE_5S");

    /* Closed gate returns 180s with NORMAL reason */
    g_pulse_app_states[0].in_bg = 0;
    wms = pulse_next_wait_ms(mono, 180, &open, &reason);
    CHECK(open == 0 && wms == 180000 && reason == JP_WAIT_REASON_NORMAL,
          "F3 closed gate uses 180000ms and NORMAL reason");

    /* v0.9.2: gate short sleeps (250ms / 5s) must NOT advance locked backoff passes */
    CHECK(jp_locked_backoff_next_passes(0, 1, JP_WAIT_REASON_GATE_250) == 0 &&
          jp_locked_backoff_next_passes(2, 1, JP_WAIT_REASON_GATE_250) == 2 &&
          jp_locked_backoff_next_passes(0, 1, JP_WAIT_REASON_GATE_5S) == 0 &&
          jp_locked_backoff_next_passes(2, 1, JP_WAIT_REASON_GATE_5S) == 2,
          "F3 gate short sleeps do not advance g_locked_passes");
    CHECK(jp_locked_backoff_next_passes(0, 1, JP_WAIT_REASON_NORMAL) == 1 &&
          jp_locked_backoff_next_passes(1, 1, JP_WAIT_REASON_NORMAL) == 2 &&
          jp_locked_backoff_next_passes(3, 1, JP_WAIT_REASON_NORMAL) == 4 &&
          jp_locked_backoff_next_passes(4, 1, JP_WAIT_REASON_NORMAL) == 4,
          "F3 normal locked sleeps advance 0->1->2->3->4 and cap at 4");
    CHECK(jp_locked_backoff_next_passes(3, 0, JP_WAIT_REASON_NORMAL) == 0,
          "F3 unlocked resets passes to 0");

    /* v0.9.6 Build 48: E2 locked-screen routine reassert must NOT collapse g_slow_period to 30s,
     * while screen-on, non-APPMON, new-proc/config changes, and fast fallback (-1) stay non-idle. */
    CHECK(jp_e2_round_is_idle(0, 1, 5, 0, 1, 1, 1, 1, 1, 0, 0) == 1,
          "B48 !run_cfg_rules always idle");
    /* Screen-on (locked=0): unchanged — any fast or slow action resets backoff */
    CHECK(jp_e2_round_is_idle(1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1) == 1,
          "B48 unlocked fast idle=0 actions -> idle");
    CHECK(jp_e2_round_is_idle(1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1) == 0,
          "B48 unlocked fast reassert -> non-idle (resets to 5s/30s)");
    CHECK(jp_e2_round_is_idle(1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1) == 0,
          "B48 unlocked slow reassert -> non-idle (resets to 5s/30s)");
    /* Locked + APPMON: routine reassert on tracked PIDs stays idle so g_slow_period holds 240s */
    CHECK(jp_e2_round_is_idle(1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 1) == 1,
          "B48 locked+APPMON fast reassert -> idle (keeps 240s slow period)");
    CHECK(jp_e2_round_is_idle(1, 1, 2, 0, 0, 0, 0, 0, 0, 1, 1) == 1,
          "B48 locked+APPMON slow routine reassert (no new proc/cfg) -> idle");
    /* Locked + APPMON exceptions that MUST still reset to 30s */
    CHECK(jp_e2_round_is_idle(1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 1) == 0,
          "B48 locked+APPMON fast downgrade (-1) -> non-idle");
    CHECK(jp_e2_round_is_idle(1, 1, 0, 0, 1, 0, 0, 0, 0, 1, 1) == 0,
          "B48 locked+APPMON slow config_changed -> non-idle");
    CHECK(jp_e2_round_is_idle(1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1) == 0,
          "B48 locked+APPMON slow diag_changed -> non-idle");
    CHECK(jp_e2_round_is_idle(1, 1, 0, 0, 0, 0, 1, 0, 0, 1, 1) == 0,
          "B48 locked+APPMON slow bands_req -> non-idle");
    CHECK(jp_e2_round_is_idle(1, 1, 0, 0, 0, 0, 0, 1, 0, 1, 1) == 0,
          "B48 locked+APPMON slow protected_changed -> non-idle");
    CHECK(jp_e2_round_is_idle(1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 1) == 0,
          "B48 locked+APPMON slow applied_created -> non-idle");
    /* Locked without APPMON: preserves legacy non-idle behavior */
    CHECK(jp_e2_round_is_idle(1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0) == 0 &&
          jp_e2_round_is_idle(1, 1, 1, 0, 0, 0, 0, 0, 0, 1, 0) == 0,
          "B48 locked without APPMON preserves legacy non-idle on reassert");

    /* Multi-round E2 simulation: locked miwatch reassert burst holds g_slow_period at SLOW_MAX_SECS=240,
     * while screen-on reassert immediately drops g_slow_period to SLOW_BASE_SECS=30. */
    {
        int idle_rounds = 3;
        int slow_period = SLOW_MAX_SECS;
        for (int r = 0; r < 20; r++) {
            int is_slow = (r % 4 == 0);
            int is_idle = jp_e2_round_is_idle(1, is_slow, is_slow ? 1 : 0, is_slow ? 0 : 1,
                                              0, 0, 0, 0, 0, 1, 1);
            if (is_idle) {
                if (idle_rounds < 8) idle_rounds++;
                int sp = SLOW_BASE_SECS << idle_rounds;
                slow_period = (sp > SLOW_MAX_SECS) ? SLOW_MAX_SECS : sp;
            } else {
                idle_rounds = 0;
                slow_period = SLOW_BASE_SECS;
            }
            CHECK(slow_period == SLOW_MAX_SECS,
                  "B48 locked high-freq reasserts never drop slow_period below SLOW_MAX_SECS");
        }
        int unlock_idle = jp_e2_round_is_idle(1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1);
        CHECK(unlock_idle == 0, "B48 screen-on fast reassert immediately marks non-idle");
    }

    printf("[3] F3 locked backoff + 5 resets + gate priority + B48 E2 idle OK\n");
}

/* [4] SELF: wakeup buckets, DIAG_OFF independence, pulse_calc_cpu_ms, TSan concurrency */
typedef struct {
    int iterations;
    uint64_t expected_ms_per_iter;
} tsan_worker_arg_t;

static void *tsan_worker_fn(void *arg) {
    tsan_worker_arg_t *w = (tsan_worker_arg_t *)arg;
    for (int i = 0; i < w->iterations; i++) {
        atomic_fetch_add_explicit(&g_self.pulse_worker_ms, w->expected_ms_per_iter, memory_order_relaxed);
        int cnt = 0;
        memorystatus_priority_entry_t *lst = get_list(&cnt);
        if (lst) free(lst);
    }
    return NULL;
}

static uint64_t parse_u64_field(const char *line, const char *key) {
    const char *p = strstr(line, key);
    if (!p) return UINT64_MAX;
    p += strlen(key);
    return strtoull(p, NULL, 10);
}

static void test_self_accounting_and_tsan(void) {
    test_logs_reset();
    g_loglevel = JP_LOG_INFO;
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);

    memset(&g_mock_rusage, 0, sizeof(g_mock_rusage));
    g_mock_rusage_rc = 0;
    g_mock_rusage.ri_user_time = 10000000ULL;     /* 10ms */
    g_mock_rusage.ri_system_time = 5000000ULL;    /* 5ms */
    g_mock_rusage.ri_pkg_idle_wkups = 100ULL;
    g_mock_rusage.ri_interrupt_wkups = 20ULL;
    g_mock_rusage.ri_billed_energy = 500ULL;

    g_locked = 1;
    self_init(1, 1000, 14);

    /* Accumulate 37 minutes locked across two segments inside the hour */
    self_lock_sync(1, 1000);
    self_lock_sync(0, 1000 + 20 * 60);  /* +20m locked */
    self_lock_sync(1, 1000 + 25 * 60);
    g_locked = 1;

    /* Classify all 7 wakeup buckets */
    self_classify_wakeup(0, 0, 0, JP_WAIT_REASON_NORMAL, 0); /* wk_fast = 1 */
    self_classify_wakeup(0, 0, 0, JP_WAIT_REASON_NORMAL, 1); /* wk_slow = 1 */
    self_classify_wakeup(0, 0, 0, JP_WAIT_REASON_GATE_250, 0); /* wk_g250 = 1 */
    self_classify_wakeup(0, 0, 0, JP_WAIT_REASON_GATE_5S, 0);  /* wk_g5 = 1 */
    self_classify_wakeup(0, 1, 0, JP_WAIT_REASON_NORMAL, 1);   /* wk_appmon = 1 */
    self_classify_wakeup(1, 0, 0, JP_WAIT_REASON_NORMAL, 1);   /* wk_lock = 1 */
    self_classify_wakeup(0, 0, 1, JP_WAIT_REASON_NORMAL, 0);   /* wk_cfgmiss = 1 */

    atomic_fetch_add_explicit(&g_self.n_get_list, 5, memory_order_relaxed);
    g_self.n_pidpath = 123;
    g_self.n_cfg_parse = 2;
    g_self.n_slow_round = 11;
    g_self.n_fast_round = 22;
    atomic_fetch_add_explicit(&g_self.pulse_worker_ms, 456, memory_order_relaxed);

    /* Advance mock rusage (+42ms cpu, +15 idle_wk, +3 intr_wk, +88 energy) */
    g_mock_rusage.ri_user_time = 40000000ULL;
    g_mock_rusage.ri_system_time = 17000000ULL;
    g_mock_rusage.ri_pkg_idle_wkups = 115ULL;
    g_mock_rusage.ri_interrupt_wkups = 23ULL;
    g_mock_rusage.ri_billed_energy = 588ULL;

    /* Same hour must NOT emit */
    CHECK(self_hourly_check(14, 1000 + 42 * 60) == 0, "SELF same hour emits nothing");
    CHECK(test_logs_count_substr("SELF ") == 0, "SELF no line on same hour");

    /* Hour changes 14 -> 15 while DIAG_OFF: MUST emit 1 SELF line */
    CHECK(diag_level_now() == DIAG_OFF, "SELF tested under diag_level_now()==DIAG_OFF");
    CHECK(self_hourly_check(15, 1000 + 42 * 60) == 1, "SELF emits on hour rollover under DIAG_OFF");
    char line[1024] = {0};
    CHECK(test_logs_find_last("SELF ", line, sizeof(line)), "SELF line captured");
    CHECK(strstr(line, "SELF h=14 locked_min=37 ") != NULL, "SELF h=14 locked_min=37 matches");
    CHECK(strstr(line, "wk_fast=1 wk_slow=1 wk_g250=1 wk_g5=1 wk_appmon=1 wk_lock=1 wk_cfgmiss=1 ") != NULL,
          "SELF wakeup bucket fields exact");
    CHECK(strstr(line, "get_list=5 pidpath=123 cfg_parse=2 slow=11 fast=22 pulse_ms=456 cpu_ms=42 idle_wk=15 intr_wk=3 energy=88") != NULL,
          "SELF cost + rusage delta fields exact");

    /* Counters must be cleared to 0 after hourly emit */
    CHECK(g_self.wk_timeout_fast == 0 && g_self.wk_timeout_slow == 0 &&
          g_self.wk_gate_250 == 0 && g_self.wk_gate_5s == 0 &&
          g_self.wk_appmon == 0 && g_self.wk_lock == 0 && g_self.wk_cfg_missing == 0 &&
          atomic_load(&g_self.n_get_list) == 0 && g_self.n_pidpath == 0 &&
          g_self.n_cfg_parse == 0 && g_self.n_slow_round == 0 && g_self.n_fast_round == 0 &&
          atomic_load(&g_self.pulse_worker_ms) == 0,
          "SELF resets all counters after hourly emit");

    /* v0.9.6 Build 48 (P3): SELF locked_min carry-over across delayed overnight hour rollovers.
     * Reproduces daemon.log L3973..L3992 (01:00:26 -> 02:00:54 -> 03:08:18 -> 04:21:52 ->
     * 05:00:43 -> 06:12:05 -> 07:00:52) under continuous lock: all 6 hours must report locked_min=60. */
    {
        test_logs_reset();
        g_locked = 1;
        time_t t = 10000;
        self_init(1, t, 1); /* h=1 starts at 01:00:26 */
        const int deltas_sec[6] = { 3628, 4044, 4414, 2331, 4282, 2927 };
        const int next_hrs[6]   = { 2, 3, 4, 5, 6, 7 };
        for (int k = 0; k < 6; k++) {
            t += deltas_sec[k];
            CHECK(self_hourly_check(next_hrs[k], t) == 1, "B48 P3 overnight rollover emits SELF");
            char sline[1024] = {0};
            CHECK(test_logs_find_last("SELF ", sline, sizeof(sline)), "B48 P3 capture SELF line");
            char expect[64];
            snprintf(expect, sizeof(expect), "SELF h=%d locked_min=60 ", k + 1);
            CHECK(strstr(sline, expect) != NULL, "B48 P3 continuous overnight hour keeps locked_min=60");
        }
        /* Mixed case: late flush (73m locked, carries 13m into h=8), then unlocked 20m and locked 27m -> 40m */
        t += 73 * 60;
        CHECK(self_hourly_check(8, t) == 1, "B48 P3 late flush h=7 emits");
        self_lock_sync(1, t);
        self_lock_sync(0, t + 27 * 60); /* +27m locked in h=8 */
        g_locked = 0;
        t += 47 * 60;                   /* +20m unlocked in h=8 (total 60m from 08:00) */
        CHECK(self_hourly_check(9, t) == 1, "B48 P3 mixed h=8 emits");
        char mline[1024] = {0};
        CHECK(test_logs_find_last("SELF ", mline, sizeof(mline)), "B48 P3 capture mixed h=8");
        CHECK(strstr(mline, "SELF h=8 locked_min=40 ") != NULL,
              "B48 P3 late-flush carry + partial lock yields exact locked_min=40");

        /* Multi-hour skip (h=2 -> h=5, 3h sleep): must NOT leak excess into h=5 */
        test_logs_reset();
        g_locked = 1;
        t = 50000;
        self_init(1, t, 2);
        t += 3 * 3600 + 900; /* 3h15m later -> h=5 */
        CHECK(self_hourly_check(5, t) == 1, "B48 P3 skipped-hour emits h=2");
        CHECK(g_self.locked_accum_sec == 0,
              "B48 P3 skipped-hour sleep discards excess carry to avoid inflating h=5");
        /* 25h wraparound (h=5 -> next day h=6, >=7200s): must NOT carry */
        t += 25 * 3600;
        CHECK(self_hourly_check(6, t) == 1, "B48 P3 25h wrap emits h=5");
        CHECK(g_self.locked_accum_sec == 0,
              "B48 P3 >=7200s wraparound discards stale excess carry");
    }

    /* Concurrent worker atomic updates vs main self_hourly_check under TSan */
    test_logs_reset();
    g_locked = 0;
    self_init(0, 2000, 0);
    pthread_t th[4];
    tsan_worker_arg_t arg = { .iterations = 5000, .expected_ms_per_iter = 3 };
    for (int i = 0; i < 4; i++) {
        pthread_create(&th[i], NULL, tsan_worker_fn, &arg);
    }
    int cur_h = 0;
    for (int step = 0; step < 50; step++) {
        cur_h = (cur_h + 1) % 24;
        self_hourly_check(cur_h, 2000 + step);
        usleep(100);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
    }

    uint64_t sum_pulse_ms = atomic_exchange_explicit(&g_self.pulse_worker_ms, 0, memory_order_relaxed);
    uint64_t sum_get_list = atomic_exchange_explicit(&g_self.n_get_list, 0, memory_order_relaxed);
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (strncmp(g_test_logs[i], "SELF ", 5) == 0) {
            uint64_t pm = parse_u64_field(g_test_logs[i], "pulse_ms=");
            uint64_t gl = parse_u64_field(g_test_logs[i], "get_list=");
            if (pm != UINT64_MAX) sum_pulse_ms += pm;
            if (gl != UINT64_MAX) sum_get_list += gl;
        }
    }
    pthread_mutex_unlock(&s_log_mutex);
    CHECK(sum_pulse_ms == 4ULL * 5000ULL * 3ULL, "SELF TSan atomic pulse_worker_ms sum exact");
    CHECK(sum_get_list == 4ULL * 5000ULL, "SELF TSan atomic n_get_list sum exact");

    printf("[4] SELF hourly accounting + DIAG_OFF + TSan concurrency OK\n");
}

int main(void) {
    test_f1_config_stat_gate();
    test_f2_missing_config_preserve_and_logs();
    test_f3_locked_backoff();
    test_self_accounting_and_tsan();

    unlink(CONFIG_PATH);
    unlink(FLAG_PATH);

    if (g_fail != 0) {
        printf("FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL v0.9.1 IDLE TESTS OK\n");
    return 0;
}
