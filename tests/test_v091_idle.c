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
#define JP_TEST_CUSTOM_NOTIFY_SUSPEND 1
#define JP_TEST_SELF_GUARD_HOOKS 1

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

#include "../src/app/jp_app_log.h"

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
#define TEST_LOG_MAX 256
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
static int g_mock_set_prio_calls = 0;
int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)flags;
    if (command == MEMORYSTATUS_CMD_SET_PRIORITY_PROPERTIES) {
        g_mock_set_prio_calls++;
        return 0;
    }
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
static int g_mock_notify_suspend_cnt = 0;
static int g_mock_notify_resume_cnt = 0;
static int g_mock_notify_last_suspend_tok = -1;
static int g_mock_notify_last_resume_tok = -1;
uint32_t notify_suspend(int token) {
    g_mock_notify_suspend_cnt++;
    g_mock_notify_last_suspend_tok = token;
    return NOTIFY_STATUS_OK;
}
uint32_t notify_resume(int token) {
    g_mock_notify_resume_cnt++;
    g_mock_notify_last_resume_tok = token;
    return NOTIFY_STATUS_OK;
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
            const char *p_self = strstr(m, "self_hourly_check(diag_t, &diag_tm, now_mono_start);");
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
        atomic_fetch_add_explicit(&g_self.n_io_fail, 1, memory_order_relaxed);
        atomic_fetch_add_explicit(&g_self.n_apm_drop, 2, memory_order_relaxed);
        (void)jp_health_allow(JP_HEALTH_IO_FAIL, (time_t)(10000 + i));
        (void)jp_health_allow(JP_HEALTH_APM_DROP, (time_t)(10000 + i));
        int cnt = 0;
        memorystatus_priority_entry_t *lst = get_list(&cnt);
        if (lst) free(lst);
    }
    return NULL;
}

static time_t make_local_wall(int year, int mon, int mday, int hour, int min, int sec) {
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = year - 1900;
    t.tm_mon  = mon - 1;
    t.tm_mday = mday;
    t.tm_hour = hour;
    t.tm_min  = min;
    t.tm_sec  = sec;
    t.tm_isdst = -1;
    return mktime(&t);
}

static uint64_t parse_u64_field(const char *line, const char *key) {
    const char *p = strstr(line, key);
    if (!p) return UINT64_MAX;
    p += strlen(key);
    return strtoull(p, NULL, 10);
}

static uint64_t last_self_locked_min(int expected_hour) {
    char sline[1024] = {0};
    if (!test_logs_find_last("SELF ", sline, sizeof(sline))) return UINT64_MAX;
    char hkey[32];
    snprintf(hkey, sizeof(hkey), "SELF h=%d ", expected_hour);
    if (strstr(sline, hkey) == NULL) return UINT64_MAX;
    return parse_u64_field(sline, "locked_min=");
}

static void test_self_accounting_and_tsan(void) {
    const time_t day0 = make_local_wall(2026, 12, 22, 0, 0, 0);

    /* [4.1] Base regression: 2 locked segments (20m + 17m = 37m), 7 wakeup buckets,
     * DIAG_OFF independent SELF emit, rusage deltas, full counter reset. */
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

    time_t w14 = day0 + 14 * 3600;
    time_t m0 = 1000;
    g_locked = 1;
    self_init(1, m0, w14, NULL);

    /* Accumulate 37 minutes locked across two segments inside h=14: [14:00,14:20) + [14:25,14:42) */
    self_lock_sync(1, m0, w14);
    self_lock_sync(0, m0 + 20 * 60, w14 + 20 * 60);  /* +20m locked */
    self_lock_sync(1, m0 + 25 * 60, w14 + 25 * 60);
    self_lock_sync(0, m0 + 42 * 60, w14 + 42 * 60);  /* +17m locked */
    g_locked = 0;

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
    /* Classify all 6 slow-round reason buckets: sum == 11 == n_slow_round */
    self_classify_slow_reason(1, 1, 1, 1, 1); /* sl_bnd = 1 */
    self_classify_slow_reason(0, 1, 1, 1, 1); /* sl_cfg = 1 */
    self_classify_slow_reason(0, 1, 0, 0, 0); /* sl_cfg = 2 */
    self_classify_slow_reason(0, 0, 1, 1, 1); /* sl_rst = 1 */
    self_classify_slow_reason(0, 0, 1, 0, 0); /* sl_rst = 2 */
    self_classify_slow_reason(0, 0, 0, 1, 1); /* sl_apm = 1 */
    self_classify_slow_reason(0, 0, 0, 1, 0); /* sl_apm = 2 */
    self_classify_slow_reason(0, 0, 0, 0, 1); /* sl_lck = 1 */
    self_classify_slow_reason(0, 0, 0, 0, 0); /* sl_per = 1 */
    self_classify_slow_reason(0, 0, 0, 0, 0); /* sl_per = 2 */
    self_classify_slow_reason(0, 0, 0, 0, 0); /* sl_per = 3 */
    g_self.slow_ms = 789;
    g_self.n_set_fail = 1;
    atomic_fetch_add_explicit(&g_self.n_io_fail, 2, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_self.n_apm_drop, 3, memory_order_relaxed);
    g_self.n_pidp_fail = 4;
    g_self.n_prot_gone = 5;
    g_self.wk_poke = 6;
    g_self.poke_empty = 7;
    g_self.poke_mute = 8;

    /* Advance mock rusage (+42ms cpu, +15 idle_wk, +3 intr_wk, +88 energy, fp=2400KB) */
    g_mock_rusage.ri_user_time = 40000000ULL;
    g_mock_rusage.ri_system_time = 17000000ULL;
    g_mock_rusage.ri_pkg_idle_wkups = 115ULL;
    g_mock_rusage.ri_interrupt_wkups = 23ULL;
    g_mock_rusage.ri_billed_energy = 588ULL;
    g_mock_rusage.ri_phys_footprint = 2400ULL * 1024ULL;

    /* Same hour must NOT emit */
    CHECK(self_hourly_check(w14 + 42 * 60, NULL, m0 + 42 * 60) == 0, "SELF same hour emits nothing");
    CHECK(test_logs_count_substr("SELF ") == 0, "SELF no line on same hour");

    /* Hour changes 14 -> 15 while DIAG_OFF: MUST emit 1 SELF line */
    CHECK(diag_level_now() == DIAG_OFF, "SELF tested under diag_level_now()==DIAG_OFF");
    CHECK(self_hourly_check(w14 + 3600, NULL, m0 + 3600) == 1, "SELF emits on hour rollover under DIAG_OFF");
    char line[1024] = {0};
    CHECK(test_logs_find_last("SELF ", line, sizeof(line)), "SELF line captured");
    printf("  [4.1] SELF sample: %s\n", line);
    CHECK(strstr(line, "SELF h=14 locked_min=37 ") != NULL, "SELF h=14 locked_min=37 matches");
    CHECK(strstr(line, "wk_fast=1 wk_slow=1 wk_g250=1 wk_g5=1 wk_appmon=1 wk_lock=1 wk_cfgmiss=1 ") != NULL,
          "SELF wakeup bucket fields exact");
    CHECK(strstr(line, "get_list=5 pidpath=123 cfg_parse=2 slow=11 fast=22 pulse_ms=456 cpu_ms=42 idle_wk=15 intr_wk=3 energy=88 ") != NULL,
          "SELF cost + rusage delta fields exact");
    CHECK(strstr(line, "fp_kb=2400 sl_per=3 sl_apm=2 sl_lck=1 sl_bnd=1 sl_cfg=2 sl_rst=2 slow_ms=789 set_fail=1 io_fail=2 apm_drop=3 pidp_fail=4 prot_gone=5 wk_poke=6 poke_empty=7 poke_mute=8") != NULL,
          "SELF 16 appended fields (including wk_poke/poke_empty/poke_mute tail) exact");
    {
        uint64_t sl_sum = parse_u64_field(line, "sl_per=") + parse_u64_field(line, "sl_apm=") +
                          parse_u64_field(line, "sl_lck=") + parse_u64_field(line, "sl_bnd=") +
                          parse_u64_field(line, "sl_cfg=") + parse_u64_field(line, "sl_rst=");
        uint64_t sl_tot = parse_u64_field(line, " slow=");
        CHECK(sl_sum == sl_tot, "SELF slow reason buckets sum equals slow");
    }

    /* Counters must be cleared to 0 after hourly emit */
    CHECK(g_self.wk_timeout_fast == 0 && g_self.wk_timeout_slow == 0 &&
          g_self.wk_gate_250 == 0 && g_self.wk_gate_5s == 0 &&
          g_self.wk_appmon == 0 && g_self.wk_lock == 0 && g_self.wk_cfg_missing == 0 &&
          atomic_load(&g_self.n_get_list) == 0 && g_self.n_pidpath == 0 &&
          g_self.n_cfg_parse == 0 && g_self.n_slow_round == 0 && g_self.n_fast_round == 0 &&
          atomic_load(&g_self.pulse_worker_ms) == 0 &&
          g_self.sl_per == 0 && g_self.sl_apm == 0 && g_self.sl_lck == 0 &&
          g_self.sl_bnd == 0 && g_self.sl_cfg == 0 && g_self.sl_rst == 0 &&
          g_self.slow_ms == 0 && g_self.n_set_fail == 0 &&
          atomic_load(&g_self.n_io_fail) == 0 && atomic_load(&g_self.n_apm_drop) == 0 &&
          g_self.n_pidp_fail == 0 && g_self.n_prot_gone == 0 &&
          g_self.wk_poke == 0 && g_self.poke_empty == 0 && g_self.poke_mute == 0,
          "SELF resets all counters including poke extensions after hourly emit");

    /* [4.2] Build 48 real overnight log exact reproduction (2026-12-21/22):
     * 00:00:02 start unlocked, lock at 00:12:02 (12m screen-on), then continuous locked flushes at
     * 01:13:22, 02:27:45, 03:10:33, 04:29:31, 05:00:15, 06:25:09, 07:01:29.
     * Expected: h=0 locked_min=48, h=1..h=6 all locked_min=60, sum=408 (true=408m, err=0<=1). */
    {
        test_logs_reset();
        time_t w_start = day0 + 2;              /* 00:00:02 */
        time_t m_base  = 10000;
        g_locked = 0;
        self_init(0, m_base, w_start, NULL);

        time_t w_lock = day0 + 12 * 60 + 2;     /* 00:12:02 */
        g_locked = 1;
        self_lock_sync(1, m_base + (w_lock - w_start), w_lock);

        const int flush_sec[7] = {
            1 * 3600 + 13 * 60 + 22,  /* 01:13:22 -> emits h=0 */
            2 * 3600 + 27 * 60 + 45,  /* 02:27:45 -> emits h=1 */
            3 * 3600 + 10 * 60 + 33,  /* 03:10:33 -> emits h=2 */
            4 * 3600 + 29 * 60 + 31,  /* 04:29:31 -> emits h=3 */
            5 * 3600 +  0 * 60 + 15,  /* 05:00:15 -> emits h=4 */
            6 * 3600 + 25 * 60 +  9,  /* 06:25:09 -> emits h=5 */
            7 * 3600 +  1 * 60 + 29,  /* 07:01:29 -> emits h=6 */
        };
        const uint64_t expect_min[7] = { 48, 60, 60, 60, 60, 60, 60 };
        uint64_t sum_min = 0;
        for (int k = 0; k < 7; k++) {
            time_t wf = day0 + flush_sec[k];
            time_t mf = m_base + (wf - w_start);
            CHECK(self_hourly_check(wf, NULL, mf) == 1, "B49 overnight flush emits SELF");
            uint64_t got = last_self_locked_min(k);
            CHECK(got == expect_min[k], "B49 overnight locked_min matches exact hour boundary");
            if (got != UINT64_MAX) sum_min += got;
        }
        /* True locked duration in [00:00, 07:00) is 00:12:02..07:00:00 = 407m58s -> 408m */
        uint64_t true_min = 408;
        uint64_t diff = (sum_min >= true_min) ? (sum_min - true_min) : (true_min - sum_min);
        CHECK(sum_min == 408 && diff <= 1, "B49 overnight 7h locked_min sum matches true 408m within 1m");
        printf("  [4.2] overnight B48 repro: h0..h6 sum=%llu (true=%llu, err=%llu)\n",
               (unsigned long long)sum_min, (unsigned long long)true_min, (unsigned long long)diff);
    }

    /* [4.3] Cross-hour mixed screen on/off (unlock after top of hour before slow flush):
     * 09:30 lock -> 10:10 unlock (self_lock_sync(0) before self_hourly_check) -> 10:10 flush ->
     * 10:40 lock -> 11:05 flush -> 11:05..11:25 locked then unlock -> 12:00:10 flush.
     * Expected: h=9=30, h=10=30, h=11=25, sum=85 == true 85m. */
    {
        test_logs_reset();
        time_t w0 = day0 + 9 * 3600;            /* 09:00:00 */
        time_t m_base = 20000;
        g_locked = 0;
        self_init(0, m_base, w0, NULL);

        /* 09:30:00 lock */
        time_t w1 = day0 + 9 * 3600 + 30 * 60;
        g_locked = 1;
        self_lock_sync(1, m_base + (w1 - w0), w1);

        /* 10:10:00 unlock BEFORE hourly check */
        time_t w2 = day0 + 10 * 3600 + 10 * 60;
        g_locked = 0;
        self_lock_sync(0, m_base + (w2 - w0), w2);
        CHECK(self_hourly_check(w2, NULL, m_base + (w2 - w0)) == 1, "B49 mixed h=9 emits at 10:10");
        uint64_t m9 = last_self_locked_min(9);
        CHECK(m9 == 30, "B49 mixed h=9 locked_min=30");

        /* 10:40:00 lock -> 11:05:00 slow flush while still locked */
        time_t w3 = day0 + 10 * 3600 + 40 * 60;
        g_locked = 1;
        self_lock_sync(1, m_base + (w3 - w0), w3);
        time_t w4 = day0 + 11 * 3600 + 5 * 60;
        CHECK(self_hourly_check(w4, NULL, m_base + (w4 - w0)) == 1, "B49 mixed h=10 emits at 11:05");
        uint64_t m10 = last_self_locked_min(10);
        CHECK(m10 == 30, "B49 mixed h=10 locked_min=30 (10m carry + 20m)");

        /* 11:05..11:25 locked, unlock at 11:25, slow flush at 12:00:10 */
        time_t w5 = day0 + 11 * 3600 + 25 * 60;
        g_locked = 0;
        self_lock_sync(0, m_base + (w5 - w0), w5);
        time_t w6 = day0 + 12 * 3600 + 10;
        CHECK(self_hourly_check(w6, NULL, m_base + (w6 - w0)) == 1, "B49 mixed h=11 emits at 12:00:10");
        uint64_t m11 = last_self_locked_min(11);
        CHECK(m11 == 25, "B49 mixed h=11 locked_min=25 (5m carry + 20m)");

        uint64_t sum_min = m9 + m10 + m11;
        uint64_t true_min = 85;
        uint64_t diff = (sum_min >= true_min) ? (sum_min - true_min) : (true_min - sum_min);
        CHECK(sum_min == 85 && diff <= 1, "B49 mixed 3h sum=85 matches true 85m");
        printf("  [4.3] cross-hour mixed: h9=%llu h10=%llu h11=%llu sum=%llu (true=%llu, err=%llu)\n",
               (unsigned long long)m9, (unsigned long long)m10, (unsigned long long)m11,
               (unsigned long long)sum_min, (unsigned long long)true_min, (unsigned long long)diff);
    }

    /* [4.4] Multiple lock/unlock cycles after top of hour before slow flush:
     * 09:59:55->10:00:05 (5s in h=9 + 5s in h=10) & 10:00:10->10:02:10 (120s in h=10),
     * slow flush at 10:03:50: h=9 must NOT swallow h=10's 125s; h=10 carries exact 125s (2m). */
    {
        test_logs_reset();
        time_t w0 = day0 + 9 * 3600;            /* 09:00:00 */
        time_t m_base = 30000;
        g_locked = 0;
        self_init(0, m_base, w0, NULL);

        time_t w_a0 = day0 + 9 * 3600 + 59 * 60 + 55; /* 09:59:55 */
        time_t w_a1 = day0 + 10 * 3600 + 5;           /* 10:00:05 */
        time_t w_b0 = day0 + 10 * 3600 + 10;          /* 10:00:10 */
        time_t w_b1 = day0 + 10 * 3600 + 2 * 60 + 10; /* 10:02:10 */
        time_t w_fl = day0 + 10 * 3600 + 3 * 60 + 50; /* 10:03:50 */
        time_t w_11 = day0 + 11 * 3600 + 5;           /* 11:00:05 */

        g_locked = 1;
        self_lock_sync(1, m_base + (w_a0 - w0), w_a0);
        g_locked = 0;
        self_lock_sync(0, m_base + (w_a1 - w0), w_a1);
        g_locked = 1;
        self_lock_sync(1, m_base + (w_b0 - w0), w_b0);
        g_locked = 0;
        self_lock_sync(0, m_base + (w_b1 - w0), w_b1);

        CHECK(g_self.locked_accum_sec == 5 && g_self.locked_carry_sec == 125,
              "B49 multi-toggle pre-flush splits exact 5s in h=9 and 125s in h=10 carry");
        CHECK(self_hourly_check(w_fl, NULL, m_base + (w_fl - w0)) == 1, "B49 multi-toggle h=9 emits");
        uint64_t m9 = last_self_locked_min(9);
        CHECK(m9 == 0 && g_self.locked_accum_sec == 125,
              "B49 multi-toggle h=9 locked_min=0 and carries 125s to h=10");

        CHECK(self_hourly_check(w_11, NULL, m_base + (w_11 - w0)) == 1, "B49 multi-toggle h=10 emits");
        uint64_t m10 = last_self_locked_min(10);
        CHECK(m10 == 2, "B49 multi-toggle h=10 locked_min=2 (125s)");
        uint64_t sum_min = m9 + m10;
        uint64_t true_min = 2; /* 130s = 2.17m -> 2m */
        uint64_t diff = (sum_min >= true_min) ? (sum_min - true_min) : (true_min - sum_min);
        CHECK(diff <= 1, "B49 multi-toggle 2h sum within 1m of true 130s");
        printf("  [4.4] multi-toggle pre-flush: h9=%llu h10=%llu carry_sec=125 sum=%llu (true=%llu, err=%llu)\n",
               (unsigned long long)m9, (unsigned long long)m10,
               (unsigned long long)sum_min, (unsigned long long)true_min, (unsigned long long)diff);
    }

    /* [4.5] Midnight crossing (23 -> 0) + mid-hour start (14:40 -> 15:10):
     * 23:50 -> 00:15 locked: h=23=10, h=0 carries 15m (900s).
     * 14:40 self_init(1) -> 15:10 flush: h=14=20, h=15 carries 10m (600s). */
    {
        test_logs_reset();
        time_t w_23 = day0 - 3600;              /* 2026-12-21 23:00:00 */
        time_t w_2350 = day0 - 10 * 60;         /* 2026-12-21 23:50:00 */
        time_t w_0015 = day0 + 15 * 60;         /* 2026-12-22 00:15:00 */
        time_t w_0100 = day0 + 3600;            /* 2026-12-22 01:00:00 */
        time_t m_base = 40000;

        g_locked = 0;
        self_init(0, m_base, w_23, NULL);
        g_locked = 1;
        self_lock_sync(1, m_base + (w_2350 - w_23), w_2350);
        g_locked = 0;
        self_lock_sync(0, m_base + (w_0015 - w_23), w_0015);
        CHECK(self_hourly_check(w_0015, NULL, m_base + (w_0015 - w_23)) == 1, "B49 midnight h=23 emits");
        uint64_t m23 = last_self_locked_min(23);
        CHECK(m23 == 10 && g_self.locked_accum_sec == 900,
              "B49 midnight h=23 locked_min=10 and h=0 carries 900s (15m)");
        CHECK(self_hourly_check(w_0100, NULL, m_base + (w_0100 - w_23)) == 1, "B49 midnight h=0 emits");
        uint64_t m0h = last_self_locked_min(0);
        CHECK(m0h == 15 && (m23 + m0h) == 25, "B49 midnight h=0 locked_min=15 and sum=25m");

        /* Mid-hour start 14:40 -> 15:10 */
        test_logs_reset();
        time_t w_1440 = day0 + 14 * 3600 + 40 * 60;
        time_t w_1510 = day0 + 15 * 3600 + 10 * 60;
        time_t w_1600 = day0 + 16 * 3600;
        g_locked = 1;
        self_init(1, 50000, w_1440, NULL);
        g_locked = 0;
        self_lock_sync(0, 50000 + (w_1510 - w_1440), w_1510);
        CHECK(self_hourly_check(w_1510, NULL, 50000 + (w_1510 - w_1440)) == 1, "B49 mid-hour h=14 emits");
        uint64_t m14 = last_self_locked_min(14);
        CHECK(m14 == 20 && g_self.locked_accum_sec == 600,
              "B49 mid-hour h=14 locked_min=20 and h=15 carries 600s (10m)");
        CHECK(self_hourly_check(w_1600, NULL, 50000 + (w_1600 - w_1440)) == 1, "B49 mid-hour h=15 emits");
        uint64_t m15 = last_self_locked_min(15);
        CHECK(m15 == 10 && (m14 + m15) == 30, "B49 mid-hour h=15 locked_min=10 and sum=30m");
        printf("  [4.5] midnight(h23=%llu,h0=%llu,sum=%llu/25) + mid-hour(h14=%llu,h15=%llu,sum=%llu/30)\n",
               (unsigned long long)m23, (unsigned long long)m0h, (unsigned long long)(m23 + m0h),
               (unsigned long long)m14, (unsigned long long)m15, (unsigned long long)(m14 + m15));
    }

    /* [4.6] Multi-hour deep sleep (02:00 -> 05:15) + 25h wraparound (05:00 day1 -> 06:00 day2):
     * 02:00 -> 05:15: h=2=60, h=5 carries only 900s (15m):
     *   - branch A: unlock at 05:15 -> 06:00 reports h=5=15;
     *   - branch B: stay locked at 05:15 -> 06:00 reports h=5=60;
     * 05:00 day1 -> 06:00 day2 (25h exact): h=5=60, h=6 carry=0s. */
    {
        /* Branch A: unlock at 05:15 */
        test_logs_reset();
        time_t w_0200 = day0 + 2 * 3600;
        time_t w_0515 = day0 + 5 * 3600 + 15 * 60;
        time_t w_0600 = day0 + 6 * 3600;
        time_t m_base = 60000;
        g_locked = 1;
        self_init(1, m_base, w_0200, NULL);
        CHECK(self_hourly_check(w_0515, NULL, m_base + (w_0515 - w_0200)) == 1,
              "B49 multi-hour sleep emits h=2");
        uint64_t m2a = last_self_locked_min(2);
        CHECK(m2a == 60 && g_self.locked_accum_sec == 900,
              "B49 multi-hour sleep h=2=60 and h=5 carries exact 900s (15m)");
        g_locked = 0;
        self_lock_sync(0, m_base + (w_0515 - w_0200), w_0515);
        CHECK(self_hourly_check(w_0600, NULL, m_base + (w_0600 - w_0200)) == 1,
              "B49 multi-hour sleep unlock branch emits h=5");
        uint64_t m5_unlock = last_self_locked_min(5);
        CHECK(m5_unlock == 15, "B49 multi-hour sleep unlock at 05:15 -> h=5 locked_min=15");

        /* Branch B: stay locked until 06:00 */
        test_logs_reset();
        g_locked = 1;
        self_init(1, m_base, w_0200, NULL);
        CHECK(self_hourly_check(w_0515, NULL, m_base + (w_0515 - w_0200)) == 1,
              "B49 multi-hour sleep (stay locked) emits h=2");
        CHECK(g_self.locked_accum_sec == 900, "B49 multi-hour sleep (stay locked) carries 900s");
        CHECK(self_hourly_check(w_0600, NULL, m_base + (w_0600 - w_0200)) == 1,
              "B49 multi-hour sleep (stay locked) emits h=5");
        uint64_t m5_locked = last_self_locked_min(5);
        CHECK(m5_locked == 60, "B49 multi-hour sleep stay locked to 06:00 -> h=5 locked_min=60");

        /* 25h wraparound: 05:00 day1 -> 06:00 day2 */
        test_logs_reset();
        time_t w_d1_05 = day0 + 5 * 3600;
        time_t w_d2_06 = w_d1_05 + 25 * 3600;
        g_locked = 1;
        self_init(1, 70000, w_d1_05, NULL);
        CHECK(self_hourly_check(w_d2_06, NULL, 70000 + 25 * 3600) == 1, "B49 25h wrap emits h=5");
        uint64_t m5_25h = last_self_locked_min(5);
        CHECK(m5_25h == 60 && g_self.locked_accum_sec == 0,
              "B49 25h wrap h=5=60 and h=6 carry=0s");
        printf("  [4.6] multi-hour(h2=%llu, h5_unlock=%llu, h5_locked=%llu) + 25h(h5=%llu, carry=%llu)\n",
               (unsigned long long)m2a, (unsigned long long)m5_unlock, (unsigned long long)m5_locked,
               (unsigned long long)m5_25h, (unsigned long long)g_self.locked_accum_sec);
    }

    /* [4.7] Wall clock jumps & abnormal protections:
     * (a) +5h forward wall jump after 20m lock (10:00 -> 15:20): h=10=20, h=15 carry=0
     * (b) -2h backward wall jump after 20m lock (10:00 -> 08:20): h=10=20, h=8 carry=0
     * (c) -10s NTP rollback after 10:00:02 -> 09:59:52: self_hourly_check returns 0
     * (d) monotonic clock backwards (now_mono < locked_since_mono): no underflow, 0s
     * (e) +2s mono-vs-wall skew at 02:59:59 flush: stays inside h=2 (3599s->60m), zero spill to h=3 */
    {
        /* (a) +5h forward jump */
        test_logs_reset();
        time_t w_1000 = day0 + 10 * 3600;
        time_t w_1520 = day0 + 15 * 3600 + 20 * 60;
        g_locked = 1;
        self_init(1, 80000, w_1000, NULL);
        CHECK(self_hourly_check(w_1520, NULL, 80000 + 1200) == 1, "B49 +5h wall jump emits h=10");
        uint64_t m10_fwd = last_self_locked_min(10);
        CHECK(m10_fwd == 20 && g_self.locked_accum_sec == 0,
              "B49 +5h wall jump h=10=20 and h=15 carry=0");

        /* (b) -2h backward jump */
        test_logs_reset();
        time_t w_0820 = day0 + 8 * 3600 + 20 * 60;
        g_locked = 1;
        self_init(1, 82000, w_1000, NULL);
        CHECK(self_hourly_check(w_0820, NULL, 82000 + 1200) == 1, "B49 -2h wall jump emits h=10");
        uint64_t m10_bwd = last_self_locked_min(10);
        CHECK(m10_bwd == 20 && g_self.locked_accum_sec == 0,
              "B49 -2h wall jump h=10=20 and h=8 carry=0");

        /* (c) -10s NTP rollback after 10:00:02 -> 09:59:52 */
        test_logs_reset();
        time_t w_100002 = day0 + 10 * 3600 + 2;
        time_t w_095952 = day0 + 9 * 3600 + 59 * 60 + 52;
        g_locked = 0;
        self_init(0, 84000, w_100002, NULL);
        int ntp_rc = self_hourly_check(w_095952, NULL, 84005);
        CHECK(ntp_rc == 0 && test_logs_count_substr("SELF ") == 0,
              "B49 -10s NTP rollback across hour boundary suppresses false emit");

        /* (d) monotonic clock backwards */
        test_logs_reset();
        g_locked = 1;
        self_init(1, 86000, w_1000, NULL);
        self_lock_sync(0, 85900, w_1000 + 10);
        CHECK(g_self.locked_accum_sec == 0 && g_self.locked_carry_sec == 0,
              "B49 monotonic clock backwards yields 0s with no underflow");

        /* (e) +2s mono skew relative to wall at 02:59:59 */
        test_logs_reset();
        time_t w_0200 = day0 + 2 * 3600;
        time_t w_025959 = day0 + 2 * 3600 + 59 * 60 + 59;
        time_t w_030005 = day0 + 3 * 3600 + 5;
        g_locked = 1;
        self_init(1, 88000, w_0200, NULL);
        /* mono elapsed = 3601s (+2s skew vs 3599s wall); unlock flushes at 02:59:59 */
        g_locked = 0;
        self_lock_sync(0, 88000 + 3601, w_025959);
        CHECK(g_self.locked_accum_sec == 3599 && g_self.carry_hour_inited == 0 &&
              g_self.locked_carry_sec == 0,
              "B49 +2s mono skew at 02:59:59 stays in h=2 (3599s) without spilling into 03:00");
        CHECK(self_hourly_check(w_030005, NULL, 88000 + 3607) == 1,
              "B49 +2s mono skew emits h=2 at 03:00:05");
        uint64_t m2_skew = last_self_locked_min(2);
        CHECK(m2_skew == 60 && g_self.locked_accum_sec == 0,
              "B49 +2s mono skew reports h=2=60 and zero carry into h=3");
        printf("  [4.7] edge guards: +5h(h10=%llu,c=0) -2h(h10=%llu,c=0) ntp_rc=%d mono_bwd=0 skew(h2=%llu,c=0)\n",
               (unsigned long long)m10_fwd, (unsigned long long)m10_bwd, ntp_rc,
               (unsigned long long)m2_skew);
    }

    /* Concurrent worker atomic updates vs main self_hourly_check & jp_health_allow under TSan */
    test_logs_reset();
    jp_health_reset_all();
    g_locked = 0;
    time_t w_tsan = day0;
    self_init(0, 2000, w_tsan, NULL);
    pthread_t th[4];
    tsan_worker_arg_t arg = { .iterations = 5000, .expected_ms_per_iter = 3 };
    for (int i = 0; i < 4; i++) {
        pthread_create(&th[i], NULL, tsan_worker_fn, &arg);
    }
    for (int step = 0; step < 50; step++) {
        self_hourly_check(w_tsan + (time_t)(step + 1) * 3600, NULL, 2000 + step);
        (void)jp_health_allow(JP_HEALTH_IO_FAIL, (time_t)(10000 + step * 4000));
        usleep(100);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
    }

    uint64_t sum_pulse_ms = atomic_exchange_explicit(&g_self.pulse_worker_ms, 0, memory_order_relaxed);
    uint64_t sum_get_list = atomic_exchange_explicit(&g_self.n_get_list, 0, memory_order_relaxed);
    uint64_t sum_io_fail  = atomic_exchange_explicit(&g_self.n_io_fail, 0, memory_order_relaxed);
    uint64_t sum_apm_drop = atomic_exchange_explicit(&g_self.n_apm_drop, 0, memory_order_relaxed);
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (strncmp(g_test_logs[i], "SELF ", 5) == 0) {
            uint64_t pm = parse_u64_field(g_test_logs[i], "pulse_ms=");
            uint64_t gl = parse_u64_field(g_test_logs[i], "get_list=");
            uint64_t io = parse_u64_field(g_test_logs[i], "io_fail=");
            uint64_t ad = parse_u64_field(g_test_logs[i], "apm_drop=");
            if (pm != UINT64_MAX) sum_pulse_ms += pm;
            if (gl != UINT64_MAX) sum_get_list += gl;
            if (io != UINT64_MAX) sum_io_fail  += io;
            if (ad != UINT64_MAX) sum_apm_drop += ad;
        }
    }
    pthread_mutex_unlock(&s_log_mutex);
    CHECK(sum_pulse_ms == 4ULL * 5000ULL * 3ULL, "SELF TSan atomic pulse_worker_ms sum exact");
    CHECK(sum_get_list == 4ULL * 5000ULL, "SELF TSan atomic n_get_list sum exact");
    CHECK(sum_io_fail == 4ULL * 5000ULL, "SELF TSan atomic n_io_fail sum exact");
    CHECK(sum_apm_drop == 4ULL * 5000ULL * 2ULL, "SELF TSan atomic n_apm_drop sum exact");

    printf("[4] SELF hourly accounting + DIAG_OFF + B49 boundary split + TSan concurrency OK\n");
}

/* [5] task-20261224-02 regressions: should_stop_fast, mempressure_round hoisting, MAX_RULES WARN, jp_sanitize_pipe */
static void test_task_20261224_02_regressions(void) {
    /* 5.1 should_stop_fast(): zero fopen(CONFIG_PATH), honors g_config_stop_requested & FLAG_PATH */
    reset_config_test_env();
    write_file_atomic(FLAG_PATH, "run\n");
    write_file_atomic(CONFIG_PATH, "protect bid:com.tencent.xin 90\n");
    int changed = -1;
    CHECK(load_config(&changed) == 0 && changed == 1, "5.1 initial load_config succeeds");
    int fopens_before = g_test_cfg_fopen_count;
    CHECK(should_stop_fast() == 0, "5.1 should_stop_fast returns 0 when running");
    CHECK(g_test_cfg_fopen_count == fopens_before, "5.1 should_stop_fast does zero fopen(CONFIG_PATH)");

    /* Even if config.txt on disk changes to stop, should_stop_fast does NOT stat/fopen CONFIG_PATH */
    write_file_atomic(CONFIG_PATH, "stop\n");
    CHECK(should_stop_fast() == 0, "5.1 should_stop_fast skips disk stat/fopen on CONFIG_PATH");
    CHECK(g_test_cfg_fopen_count == fopens_before, "5.1 should_stop_fast still zero fopen(CONFIG_PATH)");

    /* Once load_config consumes CONFIG_PATH, g_config_stop_requested flips to 1 and should_stop_fast returns 1 */
    CHECK(load_config(&changed) == 0 && changed == 1 && g_config_stop_requested == 1,
          "5.1 load_config updates g_config_stop_requested from disk");
    CHECK(should_stop_fast() == 1, "5.1 should_stop_fast returns 1 when g_config_stop_requested==1");

    g_config_stop_requested = 0;
    CHECK(should_stop_fast() == 0, "5.1 should_stop_fast returns 0 again when flag cleared");
    unlink(FLAG_PATH);
    CHECK(should_stop_fast() == 1, "5.1 should_stop_fast returns 1 when FLAG_PATH deleted");

    /* 5.2 Static source check: mempressure_round has no *_load_config; main() calls all 3 */
    char *jsrc = read_jetpilotd_source();
    CHECK(jsrc != NULL, "5.2 read src/jetpilotd.c");
    if (jsrc) {
        const char *mp_beg = strstr(jsrc, "static void mempressure_round(");
        const char *mp_end = mp_beg ? strstr(mp_beg, "\n}\n") : NULL;
        CHECK(mp_beg != NULL && mp_end != NULL, "5.2 locate mempressure_round body");
        if (mp_beg && mp_end) {
            size_t mlen = (size_t)(mp_end - mp_beg);
            char *mp_body = (char *)malloc(mlen + 1);
            CHECK(mp_body != NULL, "5.2 alloc mp_body");
            if (mp_body) {
                memcpy(mp_body, mp_beg, mlen);
                mp_body[mlen] = '\0';
                CHECK(strstr(mp_body, "restart_load_config(") == NULL,
                      "5.2 mempressure_round no longer calls restart_load_config()");
                CHECK(strstr(mp_body, "pulse_load_config(") == NULL,
                      "5.2 mempressure_round no longer calls pulse_load_config()");
                CHECK(strstr(mp_body, "bgkill_load_config(") == NULL,
                      "5.2 mempressure_round no longer calls bgkill_load_config()");
                free(mp_body);
            }
        }
        const char *m_beg = strstr(jsrc, "int main(");
        CHECK(m_beg != NULL, "5.2 locate main()");
        if (m_beg) {
            CHECK(strstr(m_beg, "while (!should_stop_fast())") != NULL,
                  "5.2 main() loop uses should_stop_fast()");
            CHECK(strstr(m_beg, "restart_load_config();") != NULL &&
                  strstr(m_beg, "pulse_load_config();") != NULL &&
                  strstr(m_beg, "bgkill_load_config();") != NULL,
                  "5.2 main() calls restart_load_config, pulse_load_config, bgkill_load_config");
        }
        free(jsrc);
    }

    /* 5.3 load_config() exceeding MAX_RULES emits JP_WARN for overflow rules */
    reset_config_test_env();
    write_file_atomic(FLAG_PATH, "run\n");
    jp_loglevel_set(JP_LOG_WARN);
    {
        char cfg_buf[8192];
        size_t pos = 0;
        pos += (size_t)snprintf(cfg_buf + pos, sizeof(cfg_buf) - pos, "loglevel warning\n");
        for (int i = 1; i <= MAX_RULES + 2; i++) {
            pos += (size_t)snprintf(cfg_buf + pos, sizeof(cfg_buf) - pos,
                                    "protect bid:com.test.prot%02d 90\n", i);
        }
        for (int i = 1; i <= MAX_RULES + 2; i++) {
            pos += (size_t)snprintf(cfg_buf + pos, sizeof(cfg_buf) - pos,
                                    "demote bid:com.test.demo%02d 20\n", i);
        }
        write_file_atomic(CONFIG_PATH, cfg_buf);
    }
    test_logs_reset();
    changed = -1;
    CHECK(load_config(&changed) == 0 && changed == 1, "5.3 overflow config loads cleanly");
    CHECK(g_nprotect == MAX_RULES && g_ndemote == MAX_RULES,
          "5.3 load_config caps protect and demote at MAX_RULES (32)");
    CHECK(test_logs_count_substr("protect rule ignored") == 2,
          "5.3 load_config logs 2 JP_WARN for overflow protect rules");
    CHECK(test_logs_count_substr("demote rule ignored") == 2,
          "5.3 load_config logs 2 JP_WARN for overflow demote rules");

    /* 5.4 jp_sanitize_pipe(): replaces '|', '\n', '\r', handles NULL and truncation safely */
    {
        char out[64];
        jp_sanitize_pipe(out, sizeof(out), "com.foo|bar\nbaz\rqux");
        CHECK(strcmp(out, "com.foo/bar baz qux") == 0,
              "5.4 jp_sanitize_pipe replaces | with / and CR/LF with space");
        CHECK(strchr(out, '|') == NULL && strchr(out, '\n') == NULL && strchr(out, '\r') == NULL,
              "5.4 sanitized output has no delimiter or newline");

        char line[256];
        snprintf(line, sizeof(line), "%s|%s|%d", out, out, 123);
        int pipes = 0;
        for (const char *p = line; *p; p++) {
            if (*p == '|') pipes++;
        }
        CHECK(pipes == 2, "5.4 sanitized fields preserve exact pipe column count");

        jp_sanitize_pipe(out, sizeof(out), NULL);
        CHECK(out[0] == '\0', "5.4 jp_sanitize_pipe(NULL) writes empty string");

        char tiny[5];
        memset(tiny, 'X', sizeof(tiny));
        jp_sanitize_pipe(tiny, sizeof(tiny), "a|b|c|d");
        CHECK(strcmp(tiny, "a/b/") == 0 && tiny[4] == '\0',
              "5.4 jp_sanitize_pipe truncates safely with NUL terminator");

        /* Zero-size / NULL dst must be safe no-ops */
        jp_sanitize_pipe(NULL, 10, "abc");
        jp_sanitize_pipe(tiny, 0, "abc");
        CHECK(strcmp(tiny, "a/b/") == 0, "5.4 dst_sz==0 leaves buffer untouched");
    }

    printf("[5] task-20261224-02 should_stop_fast / mempressure_round / MAX_RULES / jp_sanitize_pipe OK\n");
}

static char *read_repo_rel_file(const char *rel_path) {
    char alt[512];
    snprintf(alt, sizeof(alt), "../%s", rel_path);
    const char *cands[2] = { rel_path, alt };
    for (int i = 0; i < 2; i++) {
        FILE *f = jp_real_fopen(cands[i], "r");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n <= 0) { fclose(f); continue; }
        char *buf = (char *)malloc((size_t)n + 1);
        if (!buf) { fclose(f); continue; }
        size_t rd = fread(buf, 1, (size_t)n, f);
        fclose(f);
        buf[rd] = '\0';
        return buf;
    }
    return NULL;
}

/* [6] Layer 2: PROT_EXIT + HEALTH (4 categories + 1/h rate limit) + START fingerprint */
static void test_layer2_prot_exit_health_and_start(void) {
    char line[1024] = {0};

    /* 6.1 PROT_EXIT regression */
    test_logs_reset();
    g_loglevel = JP_LOG_INFO;
    g_napplied = 0;
    g_self.n_prot_gone = 0;
    memset(s_self_kills, 0, sizeof(s_self_kills));
    s_self_kill_head = 0;
    atomic_store_explicit(&g_locked, 1, memory_order_relaxed);

    time_t now_m = applied_mono_now();
    /* Entry A: protected main process (should emit PROT_EXIT) */
    applied_set_ex(5001, 90, 30);
    applied_t *a1 = applied_find(5001);
    CHECK(a1 != NULL, "6.1 entry 5001 created");
    if (a1) {
        applied_fill_identity(a1, "/var/containers/Bundle/Application/UUID/WeChat.app/WeChat",
                              "bid:com.tencent.xin", 90, 0, "com.tencent.xin");
        applied_observe_band(a1, 90);
        a1->created_mono = (now_m >= 120) ? (now_m - 120) : 0;
        a1->seen = 0;
    }
    /* Entry B: .appex (should NOT emit PROT_EXIT) */
    applied_set_ex(5002, 90, 30);
    applied_t *a2 = applied_find(5002);
    if (a2) {
        applied_fill_identity(a2, "/var/containers/Bundle/Application/UUID/WeChat.app/PlugIns/Notif.appex/Notif",
                              "bid:com.tencent.xin", 90, 0, "com.tencent.xin");
        a2->seen = 0;
    }
    /* Entry C: demote kind=1 (should NOT emit PROT_EXIT) */
    applied_set_ex(5003, 20, 30);
    applied_t *a3 = applied_find(5003);
    if (a3) {
        applied_fill_identity(a3, "/var/containers/Bundle/Application/UUID/Game.app/Game",
                              "bid:com.game.foo", 20, 1, "com.game.foo");
        a3->seen = 0;
    }
    /* Entry D: applied_remove (rule deletion, should NOT emit PROT_EXIT) */
    applied_set_ex(5004, 90, 30);
    applied_t *a4 = applied_find(5004);
    if (a4) {
        applied_fill_identity(a4, "/var/containers/Bundle/Application/UUID/Removed.app/Removed",
                              "bid:com.removed.app", 90, 0, "com.removed.app");
        a4->seen = 0;
    }
    applied_remove(5004);
    /* Entry E: self-killed within 10s (should NOT emit PROT_EXIT) */
    applied_set_ex(5005, 90, 30);
    applied_t *a5 = applied_find(5005);
    if (a5) {
        applied_fill_identity(a5, "/var/containers/Bundle/Application/UUID/Killed.app/Killed",
                              "bid:com.selfkilled.app", 90, 0, "com.selfkilled.app");
        a5->seen = 0;
    }
    jp_note_self_kill(5005, applied_mono_now());

    applied_prune();
    CHECK(g_napplied == 0, "6.1 applied_prune cleared all unseen entries");
    CHECK(g_self.n_prot_gone == 1, "6.1 n_prot_gone incremented exactly once for protected main");
    CHECK(test_logs_count_substr("PROT_EXIT ") == 1, "6.1 exactly 1 PROT_EXIT emitted");
    CHECK(test_logs_find_last("PROT_EXIT ", line, sizeof(line)), "6.1 PROT_EXIT line captured");
    printf("  [6.1] PROT_EXIT sample: %s\n", line);
    CHECK(strstr(line, "PROT_EXIT bid=com.tencent.xin pid=5001 ") != NULL &&
          strstr(line, "last_band=90 target=90 locked=1") != NULL,
          "6.1 PROT_EXIT format and fields exact");
    CHECK(test_logs_count_substr("pid=5002") == 0 &&
          test_logs_count_substr("pid=5003") == 0 &&
          test_logs_count_substr("pid=5004") == 0 &&
          test_logs_count_substr("pid=5005") == 0,
          "6.1 appex, demote, applied_remove, and recent self-kill suppressed");

    /* Entry E2: same PID 5005 after >10s (simulated PID reuse) triggers PROT_EXIT */
    memset(s_self_kills, 0, sizeof(s_self_kills));
    jp_note_self_kill(5005, applied_mono_now() - 11);
    applied_set_ex(5005, 90, 30);
    a5 = applied_find(5005);
    if (a5) {
        applied_fill_identity(a5, "/var/containers/Bundle/Application/UUID/Reused.app/Reused",
                              "bid:com.reused.app", 90, 0, "com.reused.app");
        a5->seen = 0;
    }
    applied_prune();
    CHECK(g_self.n_prot_gone == 2 && test_logs_count_substr("PROT_EXIT bid=com.reused.app pid=5005 ") == 1,
          "6.1 same PID triggers PROT_EXIT again after >10s self-kill exemption expires");

    /* 6.2 HEALTH 4 categories + 1/h rate limit */
    test_logs_reset();
    jp_health_reset_all();
    atomic_store_explicit(&g_self.n_apm_drop, 0, memory_order_relaxed);
    atomic_store_explicit(&g_apm_drop_unreported, 0, memory_order_relaxed);
    atomic_store_explicit(&g_self.n_io_fail, 0, memory_order_relaxed);

    /* (a) apm_drop: fill 64 slots + push 3 overflow -> 0 logs in enqueue, 1 HEALTH line on drain */
    pthread_mutex_lock(&s_appmon_mutex);
    s_appmon_head = 0;
    s_appmon_count = 0;
    s_appmon_pipe_pending = 1; /* skip pipe write in unit test */
    pthread_mutex_unlock(&s_appmon_mutex);
    g_appmon_active = 1;
    for (int i = 0; i < APPMON_RING_CAP + 3; i++) {
        char bid[64];
        snprintf(bid, sizeof(bid), "com.ring.app%d", i);
        appmon_enqueue_event(bid, 6000 + i, JP_BKS_STATE_BG_RUNNING, 1000 + i);
    }
    CHECK(test_logs_count_substr("HEALTH ") == 0,
          "6.2a apm_drop emits zero logs inside enqueue callback");
    CHECK(atomic_load(&g_self.n_apm_drop) == 3, "6.2a g_self.n_apm_drop == 3");
    (void)appmon_drain_events_ex(NULL, NULL);
    CHECK(test_logs_count_substr("HEALTH cat=apm_drop drops=3 cap=64") == 1,
          "6.2a appmon_drain_events_ex emits exact HEALTH cat=apm_drop drops=3 cap=64");
    CHECK(test_logs_find_last("HEALTH cat=apm_drop", line, sizeof(line)), "6.2a capture apm_drop");
    printf("  [6.2a] HEALTH apm_drop: %s\n", line);
    g_appmon_active = 0;

    /* (b) io_fail: inject rename failure via nonexistent target dir */
    mkdir(CONFIG_DIR, 0755);
    char io_tmp[512];
    snprintf(io_tmp, sizeof(io_tmp), "%s/io_fail_test.tmp", CONFIG_DIR);
    FILE *iof = jp_real_fopen(io_tmp, "w");
    CHECK(iof != NULL, "6.2b open tmp file for jp_atomic_commit failure test");
    if (iof) {
        fputs("test\n", iof);
        int crc = jp_atomic_commit(iof, io_tmp, "/tmp/jp_nonexistent_dir_20261224/state.txt");
        CHECK(crc == -1, "6.2b jp_atomic_commit returns -1 on rename failure");
    }
    CHECK(atomic_load(&g_self.n_io_fail) == 1, "6.2b g_self.n_io_fail == 1");
    CHECK(test_logs_count_substr("HEALTH cat=io_fail step=rename file=state.txt errno=") == 1,
          "6.2b HEALTH cat=io_fail step=rename emitted");
    CHECK(test_logs_find_last("HEALTH cat=io_fail", line, sizeof(line)), "6.2b capture io_fail");
    printf("  [6.2b] HEALTH io_fail:  %s\n", line);

    /* (c) e4_down */
    jp_health_note_e4_down(FAST_MODE_PID1, FAST_MODE_LISTSCAN, "pid1_fail");
    CHECK(test_logs_count_substr("HEALTH cat=e4_down from=pid1 to=listscan reason=pid1_fail") == 1,
          "6.2c HEALTH cat=e4_down emitted");
    CHECK(test_logs_find_last("HEALTH cat=e4_down", line, sizeof(line)), "6.2c capture e4_down");
    printf("  [6.2c] HEALTH e4_down:  %s\n", line);

    /* (d) clk_jump + 1/h rate limiting */
    time_t w_base = make_local_wall(2026, 12, 24, 10, 0, 0);
    self_init(0, 10000, w_base, NULL);
    /* +50s jump must NOT trigger */
    self_check_clock_jump(10010, w_base + 60);
    CHECK(test_logs_count_substr("HEALTH cat=clk_jump") == 0,
          "6.2d +50s clock drift does not trigger clk_jump");
    /* +120s jump MUST trigger */
    self_check_clock_jump(10020, w_base + 190);
    CHECK(test_logs_count_substr("HEALTH cat=clk_jump delta_s=120") == 1,
          "6.2d +120s clock jump triggers HEALTH cat=clk_jump delta_s=120");
    CHECK(test_logs_find_last("HEALTH cat=clk_jump", line, sizeof(line)), "6.2d capture clk_jump");
    printf("  [6.2d] HEALTH clk_jump: %s\n", line);

    /* Second clk_jump within <3600s MUST be rate-limited */
    self_check_clock_jump(10020 + 1800, w_base + 190 + 1800 + 180);
    CHECK(test_logs_count_substr("HEALTH cat=clk_jump") == 1,
          "6.2d second clk_jump within <3600s suppressed by 1/h rate limiter");
    /* Third clk_jump after >=3600s MUST be allowed */
    self_check_clock_jump(10020 + 3600, w_base + 190 + 1800 + 180 + 1800 + 240);
    CHECK(test_logs_count_substr("HEALTH cat=clk_jump") == 2,
          "6.2d clk_jump after +3600s allowed again (count==2)");
    CHECK(test_logs_find_last("HEALTH cat=clk_jump", line, sizeof(line)), "6.2d capture 2nd clk_jump");
    printf("  [6.2e] HEALTH clk_jump (+3600s): %s\n", line);

    /* 6.3 START fingerprint */
    test_logs_reset();
    g_fast_mode = FAST_MODE_PID1;
    g_nprotect = 2;
    g_ndemote = 1;
    g_nrestart_rules = 1;
    g_pulse_cfg_file_absent = 0;
    g_npulse_rules = 3;
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[1].enabled = 0;
    g_pulse_rules[2].enabled = 1;
    g_bgkill_cfg_file_absent = 0;
    g_bgkill_master = 1;
    g_nbgkill_rules = 2;
    g_bgkill_rules[0].enabled = 1;
    g_bgkill_rules[1].enabled = 0;
    g_nold_targets = 3;
    g_appmon_active = 1;
    atomic_store_explicit(&g_locked, 0, memory_order_relaxed);
    jp_log_start_fingerprint();
    CHECK(test_logs_find_last("START ", line, sizeof(line)), "6.3 START fingerprint captured");
    printf("  [6.3] START sample: %s\n", line);
    CHECK(strstr(line, "fast_mode=pid1 rules=P2/D1/R1/U2/B1") != NULL,
          "6.3 START includes fast_mode and P/D/R/U/B rule counts");
    g_appmon_active = 0;

    printf("[6] Layer 2 PROT_EXIT + HEALTH (4 cats + 1/h) + START fingerprint OK\n");
}

/* [7] Layer 3: app.log 32 KB real rotation + symlink guard + App source static anchors */
static void test_layer3_applog_rotation_and_app_anchors(void) {
    char tmp_dir[256];
    char log_path[320];
    char old_path[320];
    char target_path[320];
    snprintf(tmp_dir, sizeof(tmp_dir), "/tmp/jp_applog_t_%d", (int)getpid());
    snprintf(log_path, sizeof(log_path), "%s/app.log", tmp_dir);
    snprintf(old_path, sizeof(old_path), "%s/app.log.1", tmp_dir);
    snprintf(target_path, sizeof(target_path), "%s/sentinel.txt", tmp_dir);

    mkdir(tmp_dir, 0755);
    unlink(log_path);
    unlink(old_path);
    unlink(target_path);

    /* 7.1 Normal append + CR/LF sanitization + timestamp format */
    CHECK(jp_app_log_append_line(log_path, old_path, JP_APP_LOG_MAX_BYTES,
                                 "APP_START ver=0.9.7\r\ninjected=1") == 0,
          "7.1 normal append succeeds");
    {
        FILE *f = jp_real_fopen(log_path, "r");
        CHECK(f != NULL, "7.1 open app.log for format verify");
        char buf[600] = {0};
        if (f) {
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            buf[n] = '\0';
            fclose(f);
        }
        int nl_cnt = 0;
        for (const char *p = buf; *p; p++) {
            if (*p == '\n') nl_cnt++;
        }
        CHECK(nl_cnt == 1 && buf[4] == '-' && buf[7] == '-' && buf[10] == ' ' &&
              buf[13] == ':' && buf[16] == ':' && buf[19] == ' ',
              "7.1 timestamp YYYY-MM-DD HH:MM:SS and single line");
        CHECK(strstr(buf, "APP_START ver=0.9.7  injected=1\n") != NULL,
              "7.1 CR/LF sanitized to spaces");
        printf("  [7.1] app.log line: %s", buf);
    }

    /* 7.2 First rotation past 32 KB */
    char payload[220];
    memset(payload, 'A', 180);
    payload[180] = '\0';
    for (int i = 0; i < 200; i++) {
        char msg[256];
        snprintf(msg, sizeof(msg), "ROT1 seq=%03d %s", i, payload);
        CHECK(jp_app_log_append_line(log_path, old_path, JP_APP_LOG_MAX_BYTES, msg) == 0,
              "7.2 append during 1st rotation");
    }
    struct stat st_cur, st_old;
    CHECK(stat(old_path, &st_old) == 0 && stat(log_path, &st_cur) == 0,
          "7.2 app.log.1 and new app.log both exist after >32KB");
    CHECK(st_old.st_size >= (off_t)JP_APP_LOG_MAX_BYTES &&
          st_old.st_size < (off_t)(JP_APP_LOG_MAX_BYTES + 512),
          "7.2 app.log.1 size bounded near 32 KB");
    CHECK(st_cur.st_size > 0 && st_cur.st_size < (off_t)JP_APP_LOG_MAX_BYTES,
          "7.2 new app.log restarted under 32 KB");
    printf("  [7.2] 1st rotation: app.log=%lld bytes, app.log.1=%lld bytes\n",
           (long long)st_cur.st_size, (long long)st_old.st_size);

    /* 7.3 Second rotation smoothly overwrites app.log.1 */
    for (int i = 0; i < 220; i++) {
        char msg[256];
        snprintf(msg, sizeof(msg), "ROT2 seq=%03d %s", i, payload);
        CHECK(jp_app_log_append_line(log_path, old_path, JP_APP_LOG_MAX_BYTES, msg) == 0,
              "7.3 append during 2nd rotation");
    }
    struct stat st_cur2, st_old2;
    CHECK(stat(old_path, &st_old2) == 0 && stat(log_path, &st_cur2) == 0,
          "7.3 app.log.1 and app.log exist after 2nd rotation");
    CHECK(st_old2.st_size >= (off_t)JP_APP_LOG_MAX_BYTES &&
          st_old2.st_size < (off_t)(JP_APP_LOG_MAX_BYTES + 512) &&
          st_cur2.st_size > 0 && st_cur2.st_size < (off_t)JP_APP_LOG_MAX_BYTES,
          "7.3 2nd rotation keeps both files bounded within 32 KB window");
    {
        FILE *of = jp_real_fopen(old_path, "r");
        char head[256] = {0};
        if (of) {
            size_t rd = fread(head, 1, sizeof(head) - 1, of);
            head[rd] = '\0';
            fclose(of);
        }
        CHECK(strstr(head, "ROT1 seq=000") == NULL,
              "7.3 2nd rotation overwrote old app.log.1");
    }
    printf("  [7.3] 2nd rotation: app.log=%lld bytes, app.log.1=%lld bytes (total=%lld bytes)\n",
           (long long)st_cur2.st_size, (long long)st_old2.st_size,
           (long long)(st_cur2.st_size + st_old2.st_size));

    /* 7.4 Symlink rejection */
    unlink(log_path);
    unlink(old_path);
    {
        FILE *sf = jp_real_fopen(target_path, "w");
        if (sf) { fputs("UNTOUCHED\n", sf); fclose(sf); }
        CHECK(symlink(target_path, log_path) == 0, "7.4 create symlink at app.log");
        int s_rc = jp_app_log_append_line(log_path, old_path, JP_APP_LOG_MAX_BYTES, "ATTACK");
        CHECK(s_rc == -1, "7.4 symlink app.log rejected with -1");
        FILE *chk = jp_real_fopen(target_path, "r");
        char sbuf[64] = {0};
        if (chk) {
            size_t rd = fread(sbuf, 1, sizeof(sbuf) - 1, chk);
            sbuf[rd] = '\0';
            fclose(chk);
        }
        CHECK(strcmp(sbuf, "UNTOUCHED\n") == 0, "7.4 symlink target untouched");
        printf("  [7.4] symlink guard: rc=%d sentinel=%s", s_rc, sbuf);
    }

    unlink(log_path);
    unlink(old_path);
    unlink(target_path);
    rmdir(tmp_dir);

    /* 7.5 App source static anchors */
    char *sv = read_repo_rel_file("src/app/JPSharedViews.m");
    char *mm = read_repo_rel_file("src/app/JPModels.m");
    char *mn = read_repo_rel_file("src/app/main.m");
    char *dm = read_repo_rel_file("src/app/JPDaemonManager.m");
    CHECK(sv && mm && mn && dm, "7.5 read App source files");
    if (sv && mm && mn && dm) {
        const char *af = strstr(sv, "attachFiles = @[");
        CHECK(af != NULL && strstr(af, "kAppLogFile") != NULL &&
              strstr(af, "@\"app.log\"") != NULL &&
              strstr(af, "kAppLogOldFile") != NULL &&
              strstr(af, "@\"app.log.1\"") != NULL,
              "7.5 JPSharedViews.m attachFiles includes kAppLogFile/app.log & kAppLogOldFile/app.log.1");
        CHECK(strstr(mn, "APP_START ver=") != NULL &&
              strstr(mn, "DAEMON_OP op=probe_pid") != NULL,
              "7.5 main.m logs APP_START and DAEMON_OP op=probe_pid");
        CHECK(strstr(mm, "BANDS ok ") != NULL &&
              strstr(mm, "BANDS timeout ") != NULL &&
              strstr(mm, "CFG_SAVE fail ") != NULL,
              "7.5 JPModels.m logs BANDS ok/timeout and CFG_SAVE fail");
        CHECK(strstr(dm, "DAEMON_OP op=start") != NULL &&
              strstr(dm, "DAEMON_OP op=stop") != NULL &&
              strstr(dm, "SPAWN_ERR rc=") != NULL &&
              strstr(dm, "SPAWN_PROBE persona_rc=") != NULL,
              "7.5 JPDaemonManager.m logs DAEMON_OP start/stop and SPAWN_ERR/SPAWN_PROBE");
    }
    free(sv); free(mm); free(mn); free(dm);

    printf("[7] Layer 3 app.log 32 KB rotation + symlink guard + App source anchors OK\n");
}

static int count_substr_exact(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    int n = 0;
    size_t nlen = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        n++;
        p += nlen;
    }
    return n;
}

static int count_bare_write_kconfig(const char *src) {
    if (!src) return 0;
    const char *needle = "writeToFile:kConfig";
    size_t nlen = strlen(needle);
    int n = 0;
    const char *p = src;
    while ((p = strstr(p, needle)) != NULL) {
        char next = p[nlen];
        int is_ident = ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') ||
                        (next >= '0' && next <= '9') || next == '_');
        if (!is_ident) {
            n++;
        }
        p += nlen;
    }
    return n;
}

/* [8] Poke channel bounded drain, empty-poke circuit breaker & auto-resume,
 *     2-stage sleep eligibility, 3 loader change flags, and main() static anchors */
static void test_task_20261225_poke_and_loaders(void) {
    /* 8.1 Bounded drain on real non-blocking pipe: 100 tokens -> 32 per call, empty -> 0 */
    int pfd[2] = { -1, -1 };
    CHECK(pipe(pfd) == 0, "8.1 create test pipe");
    if (pfd[0] >= 0) {
        int fl = fcntl(pfd[0], F_GETFL, 0);
        CHECK(fl >= 0 && fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK) == 0, "8.1 set O_NONBLOCK on read end");
        for (int i = 0; i < 100; i++) {
            int tok = i + 1;
            ssize_t w = write(pfd[1], &tok, sizeof(tok));
            CHECK(w == (ssize_t)sizeof(tok), "8.1 write token into pipe");
        }
        int d1 = jp_poke_drain_fd(pfd[0]);
        CHECK(d1 == JP_POKE_DRAIN_MAX_TOKENS && d1 == 32,
              "8.1 single jp_poke_drain_fd drains exactly 32 tokens from 100");
        int d2 = jp_poke_drain_fd(pfd[0]);
        int d3 = jp_poke_drain_fd(pfd[0]);
        int d4 = jp_poke_drain_fd(pfd[0]);
        int d5 = jp_poke_drain_fd(pfd[0]);
        CHECK(d2 == 32 && d3 == 32 && d4 == 4 && d5 == 0,
              "8.1 remaining drains yield 32, 32, 4, then 0 on empty non-blocking pipe");
        printf("  [8.1] bounded drain (100 tokens): calls=%d,%d,%d,%d empty=%d\n", d1, d2, d3, d4, d5);

        /* 8.2 & 8.3 Circuit breaker + notify_suspend/notify_resume + stale token drain on +60s resume */
        test_logs_reset();
        g_loglevel = JP_LOG_INFO;
        jp_poke_cb_reset();
        g_self.poke_empty = 0;
        g_self.poke_mute = 0;
        g_mock_notify_suspend_cnt = 0;
        g_mock_notify_resume_cnt = 0;
        g_mock_notify_last_suspend_tok = -1;
        g_mock_notify_last_resume_tok = -1;
        g_poke_fd = pfd[0];
        g_poke_token = 42;

        for (int i = 0; i < 5; i++) {
            int tripped = jp_poke_cb_record_empty(1000 + i);
            CHECK(tripped == 0, "8.2 first 5 empty pokes in 10s do not trip CB");
        }
        CHECK(g_poke_muted == 0 && g_self.poke_empty == 5 && g_self.poke_mute == 0 &&
              g_mock_notify_suspend_cnt == 0,
              "8.2 after 5 empty pokes: muted=0 poke_empty=5 poke_mute=0 suspend=0");

        /* Put 2 residual tokens before 6th empty poke to verify trip drains them */
        for (int i = 0; i < 2; i++) {
            int tok = 700 + i;
            CHECK(write(pfd[1], &tok, sizeof(tok)) == (ssize_t)sizeof(tok), "8.2 residual token write");
        }
        int tripped6 = jp_poke_cb_record_empty(1010);
        CHECK(tripped6 == 1 && g_poke_muted == 1 && g_self.poke_empty == 6 && g_self.poke_mute == 1 &&
              g_mock_notify_suspend_cnt == 1 && g_mock_notify_last_suspend_tok == 42,
              "8.2 6th empty poke within 10s trips CB and calls notify_suspend(42)");
        CHECK(test_logs_count_substr("POKE   muted") == 1,
              "8.2 CB trip emits POKE   muted warning");
        CHECK(jp_poke_drain_fd(pfd[0]) == 0,
              "8.2 residual tokens drained on CB trip");
        char pline[1024] = {0};
        if (test_logs_find_last("POKE   muted", pline, sizeof(pline))) {
            printf("  [8.2] CB trip: %s (suspend_cnt=%d tok=%d)\n",
                   pline, g_mock_notify_suspend_cnt, g_mock_notify_last_suspend_tok);
        }

        /* Write stale tokens during mute period; +59s stays muted, +60s resumes and drains */
        for (int i = 0; i < 5; i++) {
            int tok = 800 + i;
            ssize_t w = write(pfd[1], &tok, sizeof(tok));
            CHECK(w == (ssize_t)sizeof(tok), "8.3 write stale token during mute");
        }
        CHECK(jp_poke_cb_maybe_resume(1010 + 59) == 0 && g_poke_muted == 1 &&
              g_mock_notify_resume_cnt == 0,
              "8.3 at +59s CB remains muted and notify_resume not called");
        int res60 = jp_poke_cb_maybe_resume(1010 + 60);
        int leftover = jp_poke_drain_fd(pfd[0]);
        CHECK(res60 == 1 && g_poke_muted == 0 && g_mock_notify_resume_cnt == 1 &&
              g_mock_notify_last_resume_tok == 42 && leftover == 0,
              "8.3 at +60s CB resumes via notify_resume(42) and drains stale tokens");
        printf("  [8.3] CB resume @+60s: resumed=%d muted=%d resume_cnt=%d tok=%d leftover=%d\n",
               res60, g_poke_muted, g_mock_notify_resume_cnt, g_mock_notify_last_resume_tok, leftover);

        /* 8.4 Cross-10s window does not falsely trip CB */
        jp_poke_cb_reset();
        for (int i = 0; i < 5; i++) {
            CHECK(jp_poke_cb_record_empty(2000 + i) == 0, "8.4 5 empty pokes at t=2000..2004");
        }
        CHECK(jp_poke_cb_record_empty(2011) == 0 && g_poke_muted == 0,
              "8.4 6th empty poke after 10s window (2011-2000=11 > 10) does not trip CB");

        jp_poke_cb_reset();
        g_poke_fd = -1;
        g_poke_token = -1;
        close(pfd[0]);
        close(pfd[1]);
    }

    /* 8.5 jp_poke_is_empty() & jp_poke_empty_sleep_eligible() boundary matrix */
    CHECK(jp_poke_is_empty(1, 0, 0, 0, 0, 0, 0, 0) == 1, "8.5 pure empty poke returns 1");
    CHECK(jp_poke_is_empty(0, 0, 0, 0, 0, 0, 0, 0) == 0, "8.5 non-poke returns 0");
    CHECK(jp_poke_is_empty(1, 1, 0, 0, 0, 0, 0, 0) == 0, "8.5 lock_woke returns 0");
    CHECK(jp_poke_is_empty(1, 0, 1, 0, 0, 0, 0, 0) == 0, "8.5 appmon_woke returns 0");
    CHECK(jp_poke_is_empty(1, 0, 0, 1, 0, 0, 0, 0) == 0, "8.5 slow_round_now returns 0");
    CHECK(jp_poke_is_empty(1, 0, 0, 0, 1, 0, 0, 0) == 0, "8.5 any_cfg_changed returns 0");
    CHECK(jp_poke_is_empty(1, 0, 0, 0, 0, 1, 0, 0) == 0, "8.5 diag_changed returns 0");
    CHECK(jp_poke_is_empty(1, 0, 0, 0, 0, 0, 1, 0) == 0, "8.5 handle_bands_req returns 0");
    CHECK(jp_poke_is_empty(1, 0, 0, 0, 0, 0, 0, 1) == 0, "8.5 appmon_has_action returns 0");

    CHECK(jp_poke_empty_sleep_eligible(1, 20000, 10000) == 1, "8.5 pure empty poke with rem>0 eligible");
    CHECK(jp_poke_empty_sleep_eligible(0, 20000, 10000) == 0, "8.5 poke_empty=0 ineligible");
    CHECK(jp_poke_empty_sleep_eligible(1, 0, 10000) == 0, "8.5 next_timer_due_ms=0 ineligible");
    CHECK(jp_poke_empty_sleep_eligible(1, 20000, 20000) == 0, "8.5 now==due ineligible");
    CHECK(jp_poke_empty_sleep_eligible(1, 20000, 25000) == 0, "8.5 now>due ineligible");

    /* 8.6 Three loaders s_*_last_changed exact semantics */
    mkdir(CONFIG_DIR, 0755);
    unlink(RESTART_CONFIG_PATH);
    unlink(PULSE_CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    memset(&s_restart_cfg_stamp, 0, sizeof(s_restart_cfg_stamp));
    memset(&s_pulse_cfg_stamp, 0, sizeof(s_pulse_cfg_stamp));
    memset(&s_bgkill_cfg_stamp, 0, sizeof(s_bgkill_cfg_stamp));
    g_restart_cfg_first_load = 1;
    g_pulse_cfg_first_load = 1;

    write_file_atomic(RESTART_CONFIG_PATH, "bid:com.example.rst1 thr=500 bg=120 max=3 relaunch=0\n");
    write_file_atomic(PULSE_CONFIG_PATH, "bid:com.example.pls1 on target=200 n=30 daymax=6 delay_s=10\n");
    write_file_atomic(BGKILL_CONFIG_PATH, "global on\nkill_frozen=0\nbid:com.example.bgk1 on min=60 max=5\n");

    (void)restart_load_config();
    (void)pulse_load_config();
    (void)bgkill_load_config();
    CHECK(s_restart_last_changed == 1 && s_pulse_last_changed == 1 && s_bgkill_last_changed == 1,
          "8.6 first load sets all three s_*_last_changed == 1");

    (void)restart_load_config();
    (void)pulse_load_config();
    (void)bgkill_load_config();
    CHECK(s_restart_last_changed == 0 && s_pulse_last_changed == 0 && s_bgkill_last_changed == 0,
          "8.6 unchanged reload clears all three s_*_last_changed == 0");

    write_file_atomic(RESTART_CONFIG_PATH, "bid:com.example.rst1 thr=600 bg=120 max=3 relaunch=0\n");
    write_file_atomic(PULSE_CONFIG_PATH, "bid:com.example.pls1 on target=250 n=30 daymax=6 delay_s=10\n");
    write_file_atomic(BGKILL_CONFIG_PATH, "global off\nkill_frozen=0\nbid:com.example.bgk1 on min=60 max=5\n");
    (void)restart_load_config();
    (void)pulse_load_config();
    (void)bgkill_load_config();
    CHECK(s_restart_last_changed == 1 && s_pulse_last_changed == 1 && s_bgkill_last_changed == 1,
          "8.6 content/global-off change sets all three s_*_last_changed == 1");

    write_file_atomic(BGKILL_CONFIG_PATH, "global off\nkill_frozen=1\nbid:com.example.bgk1 on min=60 max=5\n");
    (void)bgkill_load_config();
    CHECK(s_bgkill_last_changed == 1, "8.6 bgkill.txt kill_frozen=1 only change sets s_bgkill_last_changed == 1");

    unlink(RESTART_CONFIG_PATH);
    unlink(PULSE_CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    (void)restart_load_config();
    (void)pulse_load_config();
    (void)bgkill_load_config();
    CHECK(s_restart_last_changed == 1 && s_pulse_last_changed == 1 && s_bgkill_last_changed == 1,
          "8.6 file deletion sets all three s_*_last_changed == 1 (incl. bgkill early return)");

    (void)restart_load_config();
    (void)pulse_load_config();
    (void)bgkill_load_config();
    CHECK(s_restart_last_changed == 0 && s_pulse_last_changed == 0 && s_bgkill_last_changed == 0,
          "8.6 steady absent reload clears all three s_*_last_changed == 0");

    /* 8.7 Static anchors in main() */
    char *jsrc = read_jetpilotd_source();
    CHECK(jsrc != NULL, "8.7 read src/jetpilotd.c");
    if (jsrc) {
        const char *m_beg = strstr(jsrc, "int main(");
        CHECK(m_beg != NULL, "8.7 locate main()");
        if (m_beg) {
            CHECK(strstr(m_beg, "pokemon_init()") != NULL, "8.7 main() calls pokemon_init()");
            CHECK(strstr(m_beg, "jp_poke_cb_maybe_resume(") != NULL, "8.7 main() calls jp_poke_cb_maybe_resume()");
            CHECK(strstr(m_beg, "wait_events_ms_ex(") != NULL, "8.7 main() calls wait_events_ms_ex()");
            CHECK(strstr(m_beg, "jp_poke_empty_sleep_eligible(") != NULL, "8.7 main() calls jp_poke_empty_sleep_eligible()");
            CHECK(strstr(m_beg, "s_restart_last_changed") != NULL &&
                  strstr(m_beg, "s_pulse_last_changed") != NULL &&
                  strstr(m_beg, "s_bgkill_last_changed") != NULL,
                  "8.7 main() wires all 3 loader s_*_last_changed flags");
        }
        free(jsrc);
    }

    printf("[8] Poke bounded drain + CB mute/resume + 2-stage sleep + 3 loader flags OK\n");
}

/* [9] Item 2 regression: DIAG_OFF ctrl_slots_avail gate leak & cooldown/cap false PULSE_LATE */
static void test_task_20261225_pulse_gate_and_late(void) {
    char today[16] = {0};
    {
        time_t now_w = time(NULL);
        struct tm lt;
        localtime_r(&now_w, &lt);
        strftime(today, sizeof(today), "%Y-%m-%d", &lt);
    }

    /* Setup single enabled pulse rule & in-bg app state within 25s deadline but in 3-min cooldown */
    pthread_rwlock_wrlock(&s_rule_lock);
    g_npulse_rules = 1;
    memset(&g_pulse_rules[0], 0, sizeof(g_pulse_rules[0]));
    snprintf(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.example.coolapp");
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 150;
    g_pulse_rules[0].n_min = 3;
    g_pulse_rules[0].daymax = 6;
    g_pulse_rules[0].delay_s = 10;
    g_nrestart_rules = 0;
    g_pulse_cfg_file_absent = 0;
    pthread_rwlock_unlock(&s_rule_lock);

    pthread_mutex_lock(&s_pulse_mutex);
    g_npulse_app_states = 1;
    memset(&g_pulse_app_states[0], 0, sizeof(g_pulse_app_states[0]));
    snprintf(g_pulse_app_states[0].bid, sizeof(g_pulse_app_states[0].bid), "com.example.coolapp");
    g_pulse_app_states[0].tracked_pid = 8101;
    g_pulse_app_states[0].in_bg = 1;
    g_pulse_app_states[0].bg_start_mono = 5000;
    g_pulse_app_states[0].last_pulse_mono = 4990; /* deadline=5025 -> 5025-4990=35 < 180s cooldown */
    g_pulse_app_states[0].day_count = 1;
    g_pulse_app_states[0].ctrl_day_count = 0;
    snprintf(g_pulse_app_states[0].day_date, sizeof(g_pulse_app_states[0].day_date), "%s", today);
    snprintf(g_pulse_global_today_date, sizeof(g_pulse_global_today_date), "%s", today);
    g_pulse_global_today_count = 1;
    g_pulse_ctrl_global_today_count = 0;
    pthread_mutex_unlock(&s_pulse_mutex);

    /* 9.1 DIAG_OFF + cooldown / daymax (with unused ctrl quota): MUST NOT open 5s gate */
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    int open_off = -1, reason_off = -1;
    int w_off = pulse_next_wait_ms(5010, 60, &open_off, &reason_off);
    CHECK(w_off == 60000 && open_off == 0 && reason_off == JP_WAIT_REASON_NORMAL,
          "9.1 DIAG_OFF in cooldown returns 60000, open=0, reason=NORMAL (no 5s gate)");

    pthread_mutex_lock(&s_pulse_mutex);
    g_pulse_app_states[0].last_pulse_mono = 4000; /* cooldown expired */
    g_pulse_app_states[0].day_count = 6;          /* == daymax */
    pthread_mutex_unlock(&s_pulse_mutex);
    int open_dm_off = -1, reason_dm_off = -1;
    int w_dm_off = pulse_next_wait_ms(5010, 60, &open_dm_off, &reason_dm_off);
    CHECK(w_dm_off == 60000 && open_dm_off == 0 && reason_dm_off == JP_WAIT_REASON_NORMAL,
          "9.1 DIAG_OFF at daymax returns 60000, open=0, reason=NORMAL (no 5s gate)");

    /* Restore cooldown fixture for 9.2 DIAG_BASIC control */
    pthread_mutex_lock(&s_pulse_mutex);
    g_pulse_app_states[0].last_pulse_mono = 4990;
    g_pulse_app_states[0].day_count = 1;
    pthread_mutex_unlock(&s_pulse_mutex);

    /* 9.2 DIAG_BASIC + same cooldown scenario with ctrl quota: opens gate */
    atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
    int open_bas = -1, reason_bas = -1;
    int w_bas = pulse_next_wait_ms(5010, 60, &open_bas, &reason_bas);
    CHECK(open_bas == 1 && w_bas < 60000,
          "9.2 DIAG_BASIC in cooldown with ctrl quota keeps gate open");
    printf("  [9.1-9.2] pulse_next_wait_ms: DIAG_OFF_cd(w=%d open=%d r=%d) DIAG_OFF_daymax(w=%d open=%d r=%d) vs DIAG_BASIC_cd(w=%d open=%d r=%d)\n",
           w_off, open_off, reason_off, w_dm_off, open_dm_off, reason_dm_off,
           w_bas, open_bas, reason_bas);

    /* 9.3-9.6 pulse_check_candidate() at elapsed>=25s: cooldown / daymax / global_cap vs true late */
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    g_loglevel = JP_LOG_INFO;
    memset(&g_mock_rusage, 0, sizeof(g_mock_rusage));
    g_mock_rusage_rc = 0;
    g_mock_rusage.ri_phys_footprint = 300ULL * 1024ULL * 1024ULL; /* 300 MB > 150 MB target */
    const char *app_path = "/var/containers/Bundle/Application/UUID/CoolApp.app/CoolApp";
    uint64_t fp_out = 0;
    int skip_ctrl = 0;

    /* 9.3 Whole 25s window inside cooldown -> returns 0 and 0 PULSE_LATE */
    test_logs_reset();
    pulse_app_state_t st;
    memset(&st, 0, sizeof(st));
    snprintf(st.bid, sizeof(st.bid), "com.example.coolapp");
    st.tracked_pid = 8101;
    st.in_bg = 1;
    st.bg_start_mono = 5000;
    st.last_pulse_mono = 4990; /* 5025 - 4990 = 35 < 180 */
    st.day_count = 1;
    g_pulse_global_today_count = 1;
    int rc_cd = pulse_check_candidate(&g_pulse_rules[0], &st, 8101, 30, app_path, 5030, &fp_out, &skip_ctrl);
    CHECK(rc_cd == 0 && test_logs_count_substr("PULSE_LATE") == 0 && st.pulse_late_this_bg == 1,
          "9.3 elapsed>=25s wholly in cooldown suppresses PULSE_LATE and latches pulse_late_this_bg");

    /* 9.4 Already at daymax -> returns 0 and 0 PULSE_LATE */
    test_logs_reset();
    memset(&st, 0, sizeof(st));
    snprintf(st.bid, sizeof(st.bid), "com.example.coolapp");
    st.tracked_pid = 8102;
    st.in_bg = 1;
    st.bg_start_mono = 5000;
    st.last_pulse_mono = 4000; /* cooldown expired */
    st.day_count = 6;          /* == daymax */
    g_pulse_global_today_count = 6;
    int rc_dm = pulse_check_candidate(&g_pulse_rules[0], &st, 8102, 30, app_path, 5030, &fp_out, &skip_ctrl);
    CHECK(rc_dm == 0 && test_logs_count_substr("PULSE_LATE") == 0 && st.pulse_late_this_bg == 1,
          "9.4 elapsed>=25s at daymax suppresses PULSE_LATE");

    /* 9.5 Already at PULSE_GLOBAL_DAYMAX -> returns 0 and 0 PULSE_LATE */
    test_logs_reset();
    memset(&st, 0, sizeof(st));
    snprintf(st.bid, sizeof(st.bid), "com.example.coolapp");
    st.tracked_pid = 8103;
    st.in_bg = 1;
    st.bg_start_mono = 5000;
    st.last_pulse_mono = 4000;
    st.day_count = 1;
    g_pulse_global_today_count = PULSE_GLOBAL_DAYMAX;
    int rc_gl = pulse_check_candidate(&g_pulse_rules[0], &st, 8103, 30, app_path, 5030, &fp_out, &skip_ctrl);
    CHECK(rc_gl == 0 && test_logs_count_substr("PULSE_LATE") == 0 && st.pulse_late_this_bg == 1,
          "9.5 elapsed>=25s at PULSE_GLOBAL_DAYMAX suppresses PULSE_LATE");

    /* 9.6 Negative control (true late): cooldown expired mid-window (deadline 5025 - 4845 = 180 >= 180) */
    test_logs_reset();
    memset(&st, 0, sizeof(st));
    snprintf(st.bid, sizeof(st.bid), "com.example.coolapp");
    st.tracked_pid = 8104;
    st.in_bg = 1;
    st.bg_start_mono = 5000;
    st.last_pulse_mono = 4845; /* 5025 - 4845 == 180 == n_min*60 */
    st.day_count = 1;
    g_pulse_global_today_count = 1;
    int rc_late = pulse_check_candidate(&g_pulse_rules[0], &st, 8104, 30, app_path, 5030, &fp_out, &skip_ctrl);
    int late_cnt = test_logs_count_substr("PULSE_LATE");
    CHECK(rc_late == 0 && late_cnt == 1,
          "9.6 true late (cooldown expired within 25s window, elapsed=30s) emits exactly 1 PULSE_LATE");
    printf("  [9.3-9.6] PULSE_LATE suppression: cd_rc=%d dm_rc=%d gl_rc=%d true_late_logs=%d\n",
           rc_cd, rc_dm, rc_gl, late_cnt);

    /* Cleanup shared state */
    pthread_mutex_lock(&s_pulse_mutex);
    g_npulse_app_states = 0;
    g_pulse_global_today_count = 0;
    pthread_mutex_unlock(&s_pulse_mutex);
    pthread_rwlock_wrlock(&s_rule_lock);
    g_npulse_rules = 0;
    pthread_rwlock_unlock(&s_rule_lock);

    printf("[9] Item 2 DIAG_OFF ctrl gate & cooldown/cap false PULSE_LATE regression OK\n");
}

/* [10] App-side 8 write-entry groups, BANDS stale guard, and 3-state PID check static assertions */
static void test_task_20261225_app_static_anchors(void) {
    char *mh = read_repo_rel_file("src/app/JPModels.h");
    char *mm = read_repo_rel_file("src/app/JPModels.m");
    char *dm = read_repo_rel_file("src/app/JPDaemonManager.m");
    char *mt = read_repo_rel_file("src/app/JPMainTabVC.m");
    char *sv = read_repo_rel_file("src/app/JPSharedViews.m");
    char *bk = read_repo_rel_file("src/app/JPBgKillTabVC.m");
    char *rp = read_repo_rel_file("src/app/JPRestartPulseTabVC.m");
    char *mn = read_repo_rel_file("src/app/main.m");
    char *sl = read_repo_rel_file("src/app/JPSLCManager.m");

    CHECK(mh && mm && dm && mt && sv && bk && rp && mn && sl,
          "10.0 read all src/app source files");
    if (mh && mm && dm && mt && sv && bk && rp && mn && sl) {
        /* 10.1 JPModels.h declarations */
        CHECK(strstr(mh, "extern void JPPokeDaemon(void);") != NULL &&
              strstr(mh, "extern BOOL JPWriteConfigAndPoke(") != NULL &&
              strstr(mh, "JPPidCheckResult") != NULL &&
              strstr(mh, "JPPidCheckUnknown") != NULL &&
              strstr(mh, "JPCheckPidJetpilotd") != NULL,
              "10.1 JPModels.h declares JPPokeDaemon, JPWriteConfigAndPoke, JPPidCheckResult, JPCheckPidJetpilotd");

        /* 10.2 JPDaemonManager.m: notify_post, JPWriteConfigAndPoke, stopDaemon poke, A1 daemonState */
        CHECK(strstr(dm, "#include <notify.h>") != NULL &&
              strstr(dm, "notify_post(\"com.lili.jetpilot.wake\")") != NULL &&
              strstr(dm, "BOOL JPWriteConfigAndPoke(") != NULL,
              "10.2 JPDaemonManager.m implements JPPokeDaemon via notify_post and JPWriteConfigAndPoke");
        const char *stop_fn = strstr(dm, "+ (void)stopDaemon");
        const char *stop_end = stop_fn ? strstr(stop_fn, "\n}\n") : NULL;
        const char *stop_rm = stop_fn ? strstr(stop_fn, "removeItemAtPath:kFlag") : NULL;
        const char *stop_poke = stop_rm ? strstr(stop_rm, "JPPokeDaemon();") : NULL;
        CHECK(stop_fn && stop_end && stop_rm && stop_poke && stop_poke < stop_end,
              "10.2 JPDaemonManager.m stopDaemon calls JPPokeDaemon() after removing kFlag");
        const char *ds_fn = strstr(dm, "daemonStateWithLastSpawnTime:");
        const char *ds_end = ds_fn ? strstr(ds_fn, "\n}\n") : NULL;
        const char *ds_chk = ds_fn ? strstr(ds_fn, "JPCheckPidJetpilotd(") : NULL;
        CHECK(ds_fn && ds_end && ds_chk && ds_chk < ds_end,
              "10.2 JPDaemonManager.m daemonStateWithLastSpawnTime uses JPCheckPidJetpilotd");

        /* 10.3 All 8 write entry groups & 0 bare writeToFile:kConfig outside JPWriteConfigAndPoke */
        int mt_cfg_calls = count_substr_exact(mt, "JPWriteConfigAndPoke(");
        int sv_cfg_calls = count_substr_exact(sv, "JPWriteConfigAndPoke(");
        int mm_pokes     = count_substr_exact(mm, "JPPokeDaemon();");
        CHECK(mt_cfg_calls == 5, "10.3 JPMainTabVC.m has exactly 5 JPWriteConfigAndPoke calls");
        CHECK(sv_cfg_calls == 1, "10.3 JPSharedViews.m has exactly 1 JPWriteConfigAndPoke call");
        CHECK(mm_pokes == 4, "10.3 JPModels.m has 4 JPPokeDaemon() calls (bands.req, pulse, bgkill, restart)");

        const char *diag_fn = strstr(rp, "- (void)selectDiagLevel:");
        const char *diag_end = diag_fn ? strstr(diag_fn, "\n}\n") : NULL;
        const char *diag_poke = diag_fn ? strstr(diag_fn, "JPPokeDaemon();") : NULL;
        CHECK(diag_fn && diag_end && diag_poke && diag_poke < diag_end,
              "10.3 JPRestartPulseTabVC.m selectDiagLevel calls JPPokeDaemon() on ok");

        int bare_dm = count_bare_write_kconfig(dm);
        int bare_other = count_bare_write_kconfig(mm) + count_bare_write_kconfig(mt) +
                         count_bare_write_kconfig(sv) + count_bare_write_kconfig(bk) +
                         count_bare_write_kconfig(rp) + count_bare_write_kconfig(mn) +
                         count_bare_write_kconfig(sl);
        CHECK(bare_dm == 1 && bare_other == 0,
              "10.3 zero bare writeToFile:kConfig outside JPWriteConfigAndPoke definition");

        /* 10.4 JPModels.m BANDS stale guard & usleep */
        CHECK(strstr(mm, "#include <unistd.h>") != NULL &&
              strstr(mm, "JP_BANDS_MAX_STALE_SEC") != NULL &&
              strstr(mm, "stale=") != NULL &&
              strstr(mm, "usleep(") != NULL &&
              strstr(mm, "BANDS ok ") != NULL &&
              strstr(mm, "BANDS timeout ") != NULL,
              "10.4 JPModels.m has unistd.h, JP_BANDS_MAX_STALE_SEC, stale=, usleep(, BANDS ok/timeout");

        /* 10.5 3-state PID check in JPMainTabVC.m, JPBgKillTabVC.m, JPRestartPulseTabVC.m */
        const char *tab_srcs[3] = { mt, bk, rp };
        const char *tab_names[3] = { "JPMainTabVC.m", "JPBgKillTabVC.m", "JPRestartPulseTabVC.m" };
        for (int i = 0; i < 3; i++) {
            const char *chk = strstr(tab_srcs[i], "JPPidCheckResult pidChk");
            const char *unk = chk ? strstr(chk, "pidChk == JPPidCheckUnknown") : NULL;
            const char *els = unk ? strstr(unk, "} else {") : NULL;
            const char *rm  = unk ? strstr(unk, "removeItemAtPath:kPidFile") : NULL;
            CHECK(chk && unk && els && rm && unk < els && els < rm,
                  tab_names[i]);
        }
        const char *wex = strstr(mt, "BOOL JPWaitForDaemonExit(");
        const char *wex_end = wex ? strstr(wex, "\n}\n") : NULL;
        const char *wex_chk = wex ? strstr(wex, "JPCheckPidJetpilotd(pid, NULL, NULL) == JPPidCheckNoMatch") : NULL;
        CHECK(wex && wex_end && wex_chk && wex_chk < wex_end,
              "10.5 JPWaitForDaemonExit only treats JPPidCheckNoMatch as exited");

        printf("  [10] static anchors: mt_cfg=%d sv_cfg=%d mm_pokes=%d bare_dm=%d bare_other=%d\n",
               mt_cfg_calls, sv_cfg_calls, mm_pokes, bare_dm, bare_other);
    }
    free(mh); free(mm); free(dm); free(mt); free(sv); free(bk); free(rp); free(mn); free(sl);

    printf("[10] App 8 write-entry groups + BANDS stale guard + 3-state PID anchors OK\n");
}

/* [11] task-20261229-01 stability pack: P1 proc_label + non-main throttle, P2 slow_ms + interruptible RST wait, P3 pulse_write_status filter */
static void test_task_20261229_stability_pack(void) {
    char lbl[64];

    /* 11.1 P1 proc_label() full path matrix + PROT_EXIT isolation */
    proc_label("/var/containers/Bundle/Application/U1/Hatch.app/Hatch", lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "main") == 0, "11.1 Hatch main binary labeled main");

    proc_label("/private/var/containers/Bundle/Application/U1/WeChat.app/WeChat", lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "main") == 0, "11.1 WeChat /private main binary labeled main");

    proc_label("/var/containers/Bundle/Application/U1/Hatch.app/PlugIns/HatchNotificationServiceExtension.appex/HatchNotificationServiceExtension",
               lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "HatchNotificationServiceExtension") == 0,
          "11.1 .appex extension labeled by bundle stem");

    proc_label("/var/containers/Bundle/Application/U1/Hatch.app/XPCServices/com.facebook.hatch.worker.xpc/com.facebook.hatch.worker",
               lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "com.facebook.hatch.worker") == 0 && strcmp(lbl, "main") != 0,
          "11.1 .xpc service labeled by xpc stem, never main");

    proc_label("/var/containers/Bundle/Application/U1/Hatch.app/Frameworks/Core.framework/HatchHelper",
               lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "HatchHelper") == 0 && strcmp(lbl, "main") != 0,
          "11.1 non-appex/xpc helper binary labeled by basename, never main");

    proc_label("/var/containers/Bundle/Application/U1/Hatch.app/Sub/main", lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "helper:main") == 0 && strcmp(lbl, "main") != 0,
          "11.1 adversarial Sub/main labeled helper:main");

    proc_label("/var/containers/Bundle/Application/U1/Hatch.app/XPCServices/main.xpc/main", lbl, sizeof(lbl));
    CHECK(strcmp(lbl, "helper:main") == 0 && strcmp(lbl, "main") != 0,
          "11.1 adversarial main.xpc/main labeled helper:main");

    /* PROT_EXIT isolation via applied_prune() */
    test_logs_reset();
    g_loglevel = JP_LOG_INFO;
    g_napplied = 0;
    g_self.n_prot_gone = 0;
    memset(s_self_kills, 0, sizeof(s_self_kills));
    s_self_kill_head = 0;
    atomic_store_explicit(&g_locked, 0, memory_order_relaxed);

    applied_set_ex(9101, 34, 0);
    applied_t *px = applied_find(9101);
    CHECK(px != NULL, "11.1 xpc applied slot created");
    if (px) {
        applied_fill_identity(px,
            "/var/containers/Bundle/Application/U1/Hatch.app/XPCServices/com.facebook.hatch.worker.xpc/com.facebook.hatch.worker",
            "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
        px->seen = 0;
    }
    applied_set_ex(9102, 34, 0);
    applied_t *ph = applied_find(9102);
    CHECK(ph != NULL, "11.1 helper applied slot created");
    if (ph) {
        applied_fill_identity(ph,
            "/var/containers/Bundle/Application/U1/Hatch.app/Frameworks/Core.framework/HatchHelper",
            "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
        ph->seen = 0;
    }
    applied_set_ex(9103, 34, 0);
    applied_t *pm = applied_find(9103);
    CHECK(pm != NULL, "11.1 main applied slot created");
    if (pm) {
        applied_fill_identity(pm,
            "/var/containers/Bundle/Application/U1/Hatch.app/Hatch",
            "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
        pm->seen = 0;
    }
    applied_prune();
    CHECK(g_napplied == 0, "11.1 applied_prune cleared all 3 unseen entries");
    CHECK(g_self.n_prot_gone == 1, "11.1 n_prot_gone incremented only for main process");
    CHECK(test_logs_count_substr("PROT_EXIT ") == 1 &&
          test_logs_count_substr("pid=9103") == 1 &&
          test_logs_count_substr("pid=9101") == 0 &&
          test_logs_count_substr("pid=9102") == 0,
          "11.1 PROT_EXIT emitted for main only, suppressed for .xpc and helper");
    printf("  [11.1] proc_label matrix + PROT_EXIT isolation OK (prot_gone=%u)\n",
           (unsigned)g_self.n_prot_gone);

    /* 11.2 P1 non-main <=10 thrash throttle + main exemption + slow round + PID reuse */
    g_napplied = 0;
    g_mock_set_prio_calls = 0;
    test_logs_reset();

    /* Main process negative control: 5x cur=0 reasserts -> always returns 1, never throttled */
    applied_set_ex(9201, 34, 0);
    applied_t *am = applied_find(9201);
    CHECK(am != NULL, "11.2 main entry created");
    if (am) {
        applied_fill_identity(am,
            "/var/containers/Bundle/Application/U1/Hatch.app/Hatch",
            "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
        for (int i = 0; i < 5; i++) {
            CHECK(fast_reassert_one(am, 0, 0) == 1, "11.2 main process fast_reassert_one always returns 1");
        }
        CHECK(g_mock_set_prio_calls == 5, "11.2 main process invoked set_priority 5 times");
        CHECK(jp_nonmain_is_throttled(am, mono_now()) == 0, "11.2 main process never throttled");
        CHECK(test_logs_count_substr("THROTTLE ") == 0, "11.2 main process emits zero THROTTLE logs");
    }

    /* Non-main .xpc process: hits 1 & 2 return 1; hit 3 enters throttle & returns 0; hit 4 skips set_priority */
    g_mock_set_prio_calls = 0;
    test_logs_reset();
    applied_set_ex(9202, 34, 0);
    applied_t *ax = applied_find(9202);
    CHECK(ax != NULL, "11.2 xpc entry created");
    if (ax) {
        applied_fill_identity(ax,
            "/var/containers/Bundle/Application/U1/Hatch.app/XPCServices/com.facebook.hatch.worker.xpc/com.facebook.hatch.worker",
            "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
        int r1 = fast_reassert_one(ax, 0, 0);
        CHECK(r1 == 1 && ax->thrash_low_hits == 1 && jp_nonmain_is_throttled(ax, mono_now()) == 0,
              "11.2 xpc hit 1 returns 1, hits=1, not throttled");
        int r2 = fast_reassert_one(ax, 10, 0);
        CHECK(r2 == 1 && ax->thrash_low_hits == 2 && jp_nonmain_is_throttled(ax, mono_now()) == 0,
              "11.2 xpc hit 2 (cur=10) returns 1, hits=2, not throttled");
        int r3 = fast_reassert_one(ax, 0, 0);
        CHECK(r3 == 0 && g_mock_set_prio_calls == 3 &&
              jp_nonmain_is_throttled(ax, mono_now()) == 1 &&
              test_logs_count_substr("THROTTLE ") == 1,
              "11.2 xpc hit 3 calls set_priority, returns 0, enters throttle, logs 1 THROTTLE");
        int r4 = fast_reassert_one(ax, 0, 0);
        CHECK(r4 == 0 && g_mock_set_prio_calls == 3 &&
              ax->has_last_seen_band == 1 && ax->last_seen_band == 0,
              "11.2 xpc hit 4 skips set_priority, returns 0, records last_seen_band==0");

        /* Slow round fallback: still raises throttled non-main, but slow_actions stays 0; main increments slow_actions */
        g_nprotect = 1;
        g_ndemote = 0;
        g_has_bid_rules = 1;
        memset(&g_protect[0], 0, sizeof(g_protect[0]));
        snprintf(g_protect[0].frag, sizeof(g_protect[0].frag), "bid:com.facebook.hatch");
        g_protect[0].target = 34;
        g_protect[0].is_bid = 1;
        g_protect[0].main_only = 0;

        const char *xpc_path_c =
            "/var/containers/Bundle/Application/U1/Hatch.app/XPCServices/com.facebook.hatch.worker.xpc/com.facebook.hatch.worker";
        const char *main_path_c =
            "/var/containers/Bundle/Application/U1/Hatch.app/Hatch";
        protected_entry_t plist[8], dlist[8];
        int nplist = 0, ndlist = 0, prot_now = 0, slow_actions_x = 0, skip_rnd = 0;
        int32_t cur_x = 0;
        const char *bid_x = "com.facebook.hatch";
        int prio_before = g_mock_set_prio_calls;
        jp_slow_apply_cfg_rules(1, 9202, &cur_x, 0, xpc_path_c, &bid_x, ax,
                                &prot_now, plist, &nplist, dlist, &ndlist,
                                &slow_actions_x, &skip_rnd);
        CHECK(g_mock_set_prio_calls == prio_before + 1 && cur_x == 34 && slow_actions_x == 0,
              "11.2 slow round raises throttled non-main without incrementing slow_actions");

        int slow_actions_m = 0;
        int32_t cur_m = 0;
        const char *bid_m = "com.facebook.hatch";
        prio_before = g_mock_set_prio_calls;
        jp_slow_apply_cfg_rules(1, 9201, &cur_m, 0, main_path_c, &bid_m, am,
                                &prot_now, plist, &nplist, dlist, &ndlist,
                                &slow_actions_m, &skip_rnd);
        CHECK(g_mock_set_prio_calls == prio_before + 1 && cur_m == 34 && slow_actions_m == 1,
              "11.2 slow round raises main and increments slow_actions to 1");

        /* Non-main normal drop (cur=20 > 10) never triggers throttle */
        applied_set_ex(9203, 34, 20);
        applied_t *an = applied_find(9203);
        CHECK(an != NULL, "11.2 helper entry 9203 created");
        if (an) {
            applied_fill_identity(an,
                "/var/containers/Bundle/Application/U1/Hatch.app/Frameworks/Core.framework/HatchHelper",
                "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
            for (int i = 0; i < 5; i++) {
                CHECK(fast_reassert_one(an, 20, 0) == 1, "11.2 non-main cur=20 always returns 1");
            }
            CHECK(jp_nonmain_is_throttled(an, mono_now()) == 0 && an->thrash_low_hits == 0,
                  "11.2 non-main cur=20 never triggers throttle");
        }

        /* Expiry self-heal + PID reuse reset */
        time_t t_exp = mono_now();
        if (t_exp < 2) t_exp = 2;
        ax->thrash_slow_until = t_exp - 1;
        CHECK(jp_nonmain_is_throttled(ax, t_exp) == 0 &&
              ax->thrash_slow_until == 0 && ax->thrash_logged == 0,
              "11.2 expired throttle self-heals and clears thrash_logged");

        /* Re-enter throttle, then simulate PID reuse with different path */
        CHECK(fast_reassert_one(ax, 0, 0) == 1, "11.2 re-throttle hit 1");
        CHECK(fast_reassert_one(ax, 0, 0) == 1, "11.2 re-throttle hit 2");
        CHECK(fast_reassert_one(ax, 0, 0) == 0 && jp_nonmain_is_throttled(ax, mono_now()) == 1,
              "11.2 re-throttle hit 3 active");
        applied_fill_identity(ax,
            "/var/containers/Bundle/Application/U1/Other.app/XPCServices/com.other.svc.xpc/com.other.svc",
            "bid:com.other", 34, 0, "com.other");
        CHECK(ax->thrash_slow_until == 0 && ax->thrash_low_hits == 0 &&
              ax->thrash_win_mono == 0 && ax->thrash_logged == 0 &&
              jp_nonmain_is_throttled(ax, mono_now()) == 0,
              "11.2 PID reuse via applied_fill_identity resets all thrash fields");

        /* r1-1: applied_prune() real slot reuse regression (dirty slot cleared by applied_set_ex) */
        g_napplied = 0;
        applied_set_ex(9202, 34, 0);
        applied_t *a_dirty = applied_find(9202);
        CHECK(a_dirty == &g_applied[0], "11.2 r1 slot-0 allocated for dirty-slot test");
        if (a_dirty) {
            applied_fill_identity(a_dirty, xpc_path_c, "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
            CHECK(fast_reassert_one(a_dirty, 0, 0) == 1, "11.2 r1 dirty slot hit 1");
            CHECK(fast_reassert_one(a_dirty, 0, 0) == 1, "11.2 r1 dirty slot hit 2");
            CHECK(fast_reassert_one(a_dirty, 0, 0) == 0 &&
                  a_dirty->thrash_slow_until > mono_now() && a_dirty->thrash_logged == 1,
                  "11.2 r1 dirty slot entered throttled state");
            a_dirty->seen = 0;
            applied_prune();
            CHECK(g_napplied == 0 && g_applied[0].thrash_slow_until > 0 && g_applied[0].thrash_logged == 1,
                  "11.2 r1 applied_prune frees slot-0 leaving stale thrash bytes in array");

            applied_set_ex(9204, 34, 0);
            applied_t *a_reused = applied_find(9204);
            CHECK(a_reused == &g_applied[0] &&
                  a_reused->thrash_win_mono == 0 && a_reused->thrash_low_hits == 0 &&
                  a_reused->thrash_slow_until == 0 && a_reused->thrash_logged == 0,
                  "11.2 r1 applied_set_ex clears all 4 thrash_* fields on reused slot");
            if (a_reused) {
                applied_fill_identity(a_reused, xpc_path_c, "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
                CHECK(a_reused->thrash_slow_until == 0 && a_reused->thrash_low_hits == 0 &&
                      a_reused->thrash_win_mono == 0 && a_reused->thrash_logged == 0 &&
                      jp_nonmain_is_throttled(a_reused, mono_now()) == 0,
                      "11.2 r1 reused slot with same non-main path starts clean and unthrottled");

                /* r1-2: applied_set() dirty slot init regression */
                int next_idx = g_napplied;
                g_applied[next_idx].thrash_win_mono = mono_now();
                g_applied[next_idx].thrash_slow_until = mono_now() + 1800;
                g_applied[next_idx].thrash_logged = 1;
                g_applied[next_idx].thrash_low_hits = 2;
                applied_set(9205, 34);
                applied_t *a_set = applied_find(9205);
                CHECK(a_set == &g_applied[next_idx] &&
                      a_set->thrash_win_mono == 0 && a_set->thrash_low_hits == 0 &&
                      a_set->thrash_slow_until == 0 && a_set->thrash_logged == 0,
                      "11.2 r1 applied_set clears all 4 thrash_* fields on dirty new slot");

                /* r1-3: applied_fill_identity() !has_identity independent defense-in-depth */
                a_reused->has_identity = 0;
                a_reused->thrash_win_mono = mono_now();
                a_reused->thrash_low_hits = 2;
                a_reused->thrash_slow_until = mono_now() + 1800;
                a_reused->thrash_logged = 1;
                applied_fill_identity(a_reused, xpc_path_c, "bid:com.facebook.hatch", 34, 0, "com.facebook.hatch");
                CHECK(a_reused->thrash_win_mono == 0 && a_reused->thrash_low_hits == 0 &&
                      a_reused->thrash_slow_until == 0 && a_reused->thrash_logged == 0 &&
                      jp_nonmain_is_throttled(a_reused, mono_now()) == 0,
                      "11.2 r1 applied_fill_identity clears thrash_* when !has_identity even with same path/kind");
            }
        }
    }
    g_nprotect = 0;
    g_has_bid_rules = 0;
    g_napplied = 0;
    printf("  [11.2] non-main throttle + main exemption + slow_actions + PID/slot reuse OK\n");

    /* 11.3 P2 uptime_ms_now / jp_slow_ms_elapsed / jp_rst_wait_before_relaunch + static assertions */
    CHECK(jp_slow_ms_elapsed(1000, 1025, 0) == 25, "11.3 elapsed(1000,1025,0)==25");
    CHECK(jp_slow_ms_elapsed(1000, 4012, 3000) == 12, "11.3 elapsed(1000,4012,3000)==12");
    CHECK(jp_slow_ms_elapsed(1000, 1050, 3000) == 0, "11.3 elapsed underflow clamped to 0");
    CHECK(jp_slow_ms_elapsed(2000, 1000, 0) == 0, "11.3 elapsed backward clock clamped to 0");

    int64_t ut1 = uptime_ms_now();
    int64_t ut2 = uptime_ms_now();
    CHECK(ut2 >= ut1, "11.3 uptime_ms_now is monotonic non-decreasing");

    reset_config_test_env();
    write_file_atomic(FLAG_PATH, "run\n");
    write_file_atomic(CONFIG_PATH, "protect bid:com.tencent.xin 90\n");
    int chg = -1;
    CHECK(load_config(&chg) == 0, "11.3 setup config for interruptible wait");

    /* Interrupted wait via g_got_sigterm=1 must abort in <200ms */
    g_got_sigterm = 1;
    g_slow_exclude_ms = 0;
    int64_t t_stop0 = uptime_ms_now();
    int rc_stop = jp_rst_wait_before_relaunch(3000);
    int64_t dt_stop = uptime_ms_now() - t_stop0;
    g_got_sigterm = 0;
    CHECK(rc_stop == 1 && dt_stop < 200, "11.3 jp_rst_wait_before_relaunch aborts <200ms on SIGTERM");

    /* Full 200ms wait returns 0 and accumulates g_slow_exclude_ms >= 150 */
    g_got_sigterm = 0;
    g_config_stop_requested = 0;
    g_slow_exclude_ms = 0;
    int rc_full = jp_rst_wait_before_relaunch(200);
    int64_t excl_recorded = g_slow_exclude_ms;
    g_slow_exclude_ms = 0;
    CHECK(rc_full == 0 && excl_recorded >= 150,
          "11.3 jp_rst_wait_before_relaunch(200) waits fully and records g_slow_exclude_ms >= 150");
    printf("  [11.3] P2 elapsed + wait_before_relaunch OK (sigterm_dt=%lldms full_excl=%lldms)\n",
           (long long)dt_stop, (long long)excl_recorded);

    /* 11.4 P3 pulse_write_status() filter matrix + lock-order static assertion */
    time_t now_w = time(NULL);
    time_t now_m = mono_now();

    pthread_rwlock_wrlock(&s_rule_lock);
    g_pulse_cfg_file_absent = 0;
    g_npulse_rules = 2;
    memset(g_pulse_rules, 0, sizeof(g_pulse_rules));
    snprintf(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.active.on");
    g_pulse_rules[0].enabled = 1;
    snprintf(g_pulse_rules[1].bid, sizeof(g_pulse_rules[1].bid), "com.active.off");
    g_pulse_rules[1].enabled = 0;
    pthread_rwlock_unlock(&s_rule_lock);

    pthread_mutex_lock(&s_pulse_mutex);
    g_npulse_app_states = 5;
    memset(g_pulse_app_states, 0, sizeof(g_pulse_app_states));
    snprintf(g_pulse_app_states[0].bid, sizeof(g_pulse_app_states[0].bid), "com.active.on");
    g_pulse_app_states[0].day_count = 4;
    g_pulse_app_states[0].circuit_level = CIRCUIT_NONE;

    snprintf(g_pulse_app_states[1].bid, sizeof(g_pulse_app_states[1].bid), "com.active.off");
    g_pulse_app_states[1].day_count = 1;
    g_pulse_app_states[1].circuit_level = CIRCUIT_NONE;

    snprintf(g_pulse_app_states[2].bid, sizeof(g_pulse_app_states[2].bid), "com.deleted.clean");
    g_pulse_app_states[2].day_count = 2;
    g_pulse_app_states[2].circuit_level = CIRCUIT_NONE;

    snprintf(g_pulse_app_states[3].bid, sizeof(g_pulse_app_states[3].bid), "com.deleted.tripped");
    g_pulse_app_states[3].day_count = 3;
    g_pulse_app_states[3].circuit_level = CIRCUIT_COOLDOWN;
    g_pulse_app_states[3].tripped_until = now_w + 3600;
    g_pulse_app_states[3].tripped_until_mono = now_m + 3600;

    snprintf(g_pulse_app_states[4].bid, sizeof(g_pulse_app_states[4].bid), "com.deleted.expired");
    g_pulse_app_states[4].day_count = 5;
    g_pulse_app_states[4].circuit_level = CIRCUIT_COOLDOWN;
    g_pulse_app_states[4].tripped_until = now_w - 60;
    g_pulse_app_states[4].tripped_until_mono = (now_m > 60) ? (now_m - 60) : ((now_m > 1) ? (now_m - 1) : 1);
    pthread_mutex_unlock(&s_pulse_mutex);

    FILE *tf1 = tmpfile();
    CHECK(tf1 != NULL, "11.4 tmpfile 1 created");
    if (tf1) {
        pulse_write_status(tf1);
        fflush(tf1);
        rewind(tf1);
        char buf1[4096];
        size_t n1 = fread(buf1, 1, sizeof(buf1) - 1, tf1);
        buf1[n1] = '\0';
        fclose(tf1);
        CHECK(strstr(buf1, "pulse_app=com.active.on|4|0|") != NULL,
              "11.4 active enabled rule appears in status");
        CHECK(strstr(buf1, "pulse_app=com.active.off|1|0|") != NULL,
              "11.4 active disabled rule appears in status");
        CHECK(strstr(buf1, "com.deleted.clean") == NULL,
              "11.4 deleted clean rule filtered out");
        CHECK(strstr(buf1, "pulse_app=com.deleted.tripped|3|1|") != NULL,
              "11.4 deleted active-tripped rule preserved with |1|");
        CHECK(strstr(buf1, "com.deleted.expired") == NULL,
              "11.4 deleted expired-tripped rule filtered out");
    }

    /* Absent pulse.txt: active rules filtered out, active circuit_tripped still preserved */
    pthread_rwlock_wrlock(&s_rule_lock);
    g_pulse_cfg_file_absent = 1;
    pthread_rwlock_unlock(&s_rule_lock);

    FILE *tf2 = tmpfile();
    CHECK(tf2 != NULL, "11.4 tmpfile 2 created");
    if (tf2) {
        pulse_write_status(tf2);
        fflush(tf2);
        rewind(tf2);
        char buf2[4096];
        size_t n2 = fread(buf2, 1, sizeof(buf2) - 1, tf2);
        buf2[n2] = '\0';
        fclose(tf2);
        CHECK(strstr(buf2, "com.active.on") == NULL && strstr(buf2, "com.active.off") == NULL,
              "11.4 file_absent=1 filters out non-tripped rules");
        CHECK(strstr(buf2, "com.deleted.clean") == NULL && strstr(buf2, "com.deleted.expired") == NULL,
              "11.4 file_absent=1 filters out deleted clean and expired");
        CHECK(strstr(buf2, "pulse_app=com.deleted.tripped|3|1|") != NULL,
              "11.4 file_absent=1 preserves active tripped rule");
    }

    /* Cleanup shared pulse state */
    pthread_mutex_lock(&s_pulse_mutex);
    g_npulse_app_states = 0;
    pthread_mutex_unlock(&s_pulse_mutex);
    pthread_rwlock_wrlock(&s_rule_lock);
    g_npulse_rules = 0;
    g_pulse_cfg_file_absent = 1;
    pthread_rwlock_unlock(&s_rule_lock);

    /* Static source assertions for P2 & P3 */
    char *jsrc = read_jetpilotd_source();
    CHECK(jsrc != NULL, "11.3/11.4 read src/jetpilotd.c");
    if (jsrc) {
        const char *up_beg = strstr(jsrc, "static int64_t uptime_ms_now(void)");
        const char *up_end = up_beg ? strstr(up_beg, "\n}\n") : NULL;
        const char *up_raw = up_beg ? strstr(up_beg, "#ifdef CLOCK_UPTIME_RAW") : NULL;
        CHECK(up_beg && up_end && up_raw && up_raw < up_end,
              "11.3 static: uptime_ms_now contains #ifdef CLOCK_UPTIME_RAW");

        const char *rst_beg = strstr(jsrc, "static void restart_round(");
        const char *rst_end = rst_beg ? strstr(rst_beg, "\n}\n") : NULL;
        CHECK(rst_beg && rst_end, "11.3 static: locate restart_round body");
        if (rst_beg && rst_end) {
            size_t rlen = (size_t)(rst_end - rst_beg);
            char *rst_body = (char *)malloc(rlen + 1);
            if (rst_body) {
                memcpy(rst_body, rst_beg, rlen);
                rst_body[rlen] = '\0';
                CHECK(strstr(rst_body, "sleep(3);") == NULL,
                      "11.3 static: restart_round no longer calls sleep(3)");
                CHECK(strstr(rst_body, "jp_rst_wait_before_relaunch(3000)") != NULL,
                      "11.3 static: restart_round calls jp_rst_wait_before_relaunch(3000)");
                free(rst_body);
            }
        }

        const char *m_beg = strstr(jsrc, "int main(");
        CHECK(m_beg != NULL &&
              strstr(m_beg, "int64_t slow_t0_ms = uptime_ms_now();") != NULL &&
              strstr(m_beg, "jp_slow_ms_elapsed(") != NULL &&
              strstr(m_beg, "mono_ms_now()") != NULL,
              "11.3 static: main() times slow scan with uptime_ms_now/jp_slow_ms_elapsed and retains mono_ms_now()");

        const char *pws_beg = strstr(jsrc, "static void pulse_write_status(FILE *m) {");
        const char *pws_end = pws_beg ? strstr(pws_beg, "\n}\n") : NULL;
        CHECK(pws_beg && pws_end, "11.4 static: locate pulse_write_status body");
        if (pws_beg && pws_end) {
            size_t plen = (size_t)(pws_end - pws_beg);
            char *pws_body = (char *)malloc(plen + 1);
            if (pws_body) {
                memcpy(pws_body, pws_beg, plen);
                pws_body[plen] = '\0';
                const char *p_rdl = strstr(pws_body, "pthread_rwlock_rdlock(&s_rule_lock)");
                const char *p_rdu = strstr(pws_body, "pthread_rwlock_unlock(&s_rule_lock)");
                const char *p_ml  = strstr(pws_body, "pthread_mutex_lock(&s_pulse_mutex)");
                const char *p_mu  = strstr(pws_body, "pthread_mutex_unlock(&s_pulse_mutex)");
                CHECK(p_rdl && p_rdu && p_ml && p_mu &&
                      p_rdl < p_rdu && p_rdu < p_ml && p_ml < p_mu &&
                      strstr(p_ml, "s_rule_lock") == NULL,
                      "11.4 static: pulse_write_status unlocks s_rule_lock strictly before locking s_pulse_mutex (zero nesting)");
                free(pws_body);
            }
        }
        free(jsrc);
    }
    printf("  [11.4] pulse_write_status filter matrix + lock-order static assertion OK\n");
    printf("[11] task-20261229-01 P1+P2+P3 stability pack OK\n");
}

static void jb_test_mkdir_p(const char *path) {
    char tmp[1024];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return;
    memcpy(tmp, path, len + 1);
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            (void)mkdir(tmp, 0755);
            tmp[i] = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

static void jb_test_write_file(const char *path, const char *content, mode_t mode) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) return;
    size_t len = content ? strlen(content) : 0;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, content + off, len - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    (void)fchmod(fd, mode);
    close(fd);
}

static void jb_test_rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            char child[1024];
            if (jp_jb_join2(child, sizeof(child), path, ent->d_name) == 0) {
                jb_test_rm_rf(child);
            }
        }
        closedir(d);
    }
    rmdir(path);
}

/* [12] task-20270101-01: Jailbreak LaunchDaemon companion (Phase 1) + SLC skip logs */
static void test_task_20270101_jb_launchd_and_slc(void) {
    char base[256];
    snprintf(base, sizeof(base), "/tmp/jp_jb_test_%d", (int)getpid());
    jb_test_rm_rf(base);
    jb_test_mkdir_p(base);

    /* 12.1 jp_jb_discover_layout_ex() discovery & deterministic scoring matrix */
    {
        char apps_empty[512];
        jp_jb_join2(apps_empty, sizeof(apps_empty), base, "apps_empty");
        jb_test_mkdir_p(apps_empty);

        jp_jb_layout_t lay;
        CHECK(jp_jb_discover_layout_ex(apps_empty, NULL, &lay) == -1 && lay.found == 0,
              "12.1 empty apps_root with no legacy returns found==0");

        /* Invalid basenames and symlinked .jbroot-SYMLINK must be ignored */
        CHECK(jp_jb_valid_jbroot_basename(".jbroot-") == 0, "12.1 empty suffix rejected");
        CHECK(jp_jb_valid_jbroot_basename(".jbroot-a/b") == 0, "12.1 slash in basename rejected");
        CHECK(jp_jb_valid_jbroot_basename(".jbroot-bad!char") == 0, "12.1 bang char rejected");
        CHECK(jp_jb_valid_jbroot_basename(".jbroot-1A2B_3c-4") == 1, "12.1 valid basename accepted");

        char p_tmp[768];
        jp_jb_join2(p_tmp, sizeof(p_tmp), apps_empty, ".jbroot-");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), apps_empty, ".jbroot-bad!char");
        jb_test_mkdir_p(p_tmp);

        char sym_target[768], sym_link[768], sym_ld[896], sym_lctl[896];
        jp_jb_join2(sym_target, sizeof(sym_target), base, "real_target");
        jp_jb_join2(sym_ld, sizeof(sym_ld), sym_target, "Library/LaunchDaemons");
        jb_test_mkdir_p(sym_ld);
        jp_jb_join2(p_tmp, sizeof(p_tmp), sym_target, "usr/bin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(sym_lctl, sizeof(sym_lctl), sym_target, "usr/bin/launchctl");
        jb_test_write_file(sym_lctl, "#!/bin/sh\n", 0755);
        jp_jb_join2(sym_link, sizeof(sym_link), apps_empty, ".jbroot-SYMLINK");
        CHECK(symlink(sym_target, sym_link) == 0, "12.1 create .jbroot-SYMLINK");
        CHECK(jp_jb_discover_layout_ex(apps_empty, NULL, &lay) == -1 && lay.found == 0,
              "12.1 invalid names and symlink .jbroot-SYMLINK ignored");

        /* Missing Library/LaunchDaemons or missing executable launchctl ignored */
        char broken1[768], broken2[768];
        jp_jb_join2(broken1, sizeof(broken1), apps_empty, ".jbroot-BROKEN");
        jp_jb_join2(p_tmp, sizeof(p_tmp), broken1, "usr/bin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), broken1, "usr/bin/launchctl");
        jb_test_write_file(p_tmp, "#!/bin/sh\n", 0755);

        jp_jb_join2(broken2, sizeof(broken2), apps_empty, ".jbroot-NOEXEC");
        jp_jb_join2(p_tmp, sizeof(p_tmp), broken2, "Library/LaunchDaemons");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), broken2, "usr/bin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), broken2, "usr/bin/launchctl");
        jb_test_write_file(p_tmp, "notexec", 0644);
        CHECK(jp_jb_discover_layout_ex(apps_empty, NULL, &lay) == -1 && lay.found == 0,
              "12.1 .jbroot-BROKEN (no LaunchDaemons) and .jbroot-NOEXEC ignored");

        /* Single valid .jbroot-1A2B3C4D */
        char jb1[768];
        jp_jb_join2(jb1, sizeof(jb1), apps_empty, ".jbroot-1A2B3C4D");
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb1, "Library/LaunchDaemons");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb1, "usr/bin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb1, "usr/bin/launchctl");
        jb_test_write_file(p_tmp, "#!/bin/sh\n", 0755);

        CHECK(jp_jb_discover_layout_ex(apps_empty, NULL, &lay) == 0 &&
              lay.found == 1 && lay.is_roothide == 1 &&
              strcmp(lay.jbroot, jb1) == 0 &&
              strcmp(lay.launchctl_rel, "usr/bin/launchctl") == 0,
              "12.1 single valid .jbroot-1A2B3C4D discovered with usr/bin/launchctl");

        /* Multi-.jbroot-* deterministic scoring: .jbroot-NEW222 beats .jbroot-OLD111 */
        char apps_multi[512], jb_old[768], jb_new[768];
        jp_jb_join2(apps_multi, sizeof(apps_multi), base, "apps_multi");
        jp_jb_join2(jb_old, sizeof(jb_old), apps_multi, ".jbroot-OLD111");
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_old, "Library/LaunchDaemons");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_old, "usr/bin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_old, "usr/bin/launchctl");
        jb_test_write_file(p_tmp, "#!/bin/sh\n", 0755);

        jp_jb_join2(jb_new, sizeof(jb_new), apps_multi, ".jbroot-NEW222");
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_new, "Library/LaunchDaemons");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_new, "bin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_new, "bin/launchctl");
        jb_test_write_file(p_tmp, "#!/bin/sh\n", 0755);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_new, ".installed_dopamine");
        jb_test_write_file(p_tmp, "1\n", 0644);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_new, "basebin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), jb_new, "basebin/jailbreakd");
        jb_test_write_file(p_tmp, "bin", 0755);

        CHECK(jp_jb_discover_layout_ex(apps_multi, NULL, &lay) == 0 &&
              lay.found == 1 && lay.is_roothide == 1 &&
              strcmp(lay.jbroot, jb_new) == 0 &&
              strcmp(lay.launchctl_rel, "bin/launchctl") == 0,
              "12.1 deterministic scoring selects .jbroot-NEW222 over .jbroot-OLD111");

        /* Fallback to legacy_rootless when apps_root has no .jbroot-* */
        char apps_none[512], legacy_dir[512];
        jp_jb_join2(apps_none, sizeof(apps_none), base, "apps_none");
        jb_test_mkdir_p(apps_none);
        jp_jb_join2(legacy_dir, sizeof(legacy_dir), base, "legacy_jb");
        jp_jb_join2(p_tmp, sizeof(p_tmp), legacy_dir, "Library/LaunchDaemons");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), legacy_dir, "basebin");
        jb_test_mkdir_p(p_tmp);
        jp_jb_join2(p_tmp, sizeof(p_tmp), legacy_dir, "basebin/launchctl");
        jb_test_write_file(p_tmp, "#!/bin/sh\n", 0755);

        CHECK(jp_jb_discover_layout_ex(apps_none, legacy_dir, &lay) == 0 &&
              lay.found == 1 && lay.is_roothide == 0 &&
              strcmp(lay.launchctl_rel, "basebin/launchctl") == 0,
              "12.1 fallback to legacy_rootless discovers basebin/launchctl with is_roothide==0");
        printf("  [12.1] discover layout & scoring matrix OK\n");
    }

    /* 12.2 jp_jb_build_plist_xml() / jp_jb_validate_plist_xml() / path safety boundaries */
    {
        const char *good_bin = "/var/containers/Bundle/Application/UUID-1/JetPilot.app/jetpilotd";
        char xml[JP_JB_PLIST_MAX_BYTES];
        CHECK(jp_jb_build_plist_xml(good_bin, xml, sizeof(xml), NULL) == 0,
              "12.2 build valid plist XML");
        char prog0[1024] = {0};
        CHECK(jp_jb_validate_plist_xml(xml, strlen(xml), prog0, sizeof(prog0)) == 0 &&
              strcmp(prog0, good_bin) == 0,
              "12.2 validate generated XML and extract prog0");
        CHECK(strstr(xml, "<string>com.lili.jetpilotd</string>") != NULL &&
              strstr(xml, "<string>--launchd</string>") != NULL &&
              strstr(xml, "<key>RunAtLoad</key>") != NULL &&
              strstr(xml, "<true/>") != NULL &&
              strstr(xml, "<key>KeepAlive</key>") != NULL &&
              strstr(xml, "<key>SuccessfulExit</key>") != NULL &&
              strstr(xml, "<false/>") != NULL &&
              strstr(xml, "<integer>5</integer>") != NULL &&
              strstr(xml, "<integer>10</integer>") != NULL &&
              strstr(xml, "<key>ProcessType</key>") != NULL &&
              strstr(xml, "<string>Standard</string>") != NULL &&
              strstr(xml, "<key>EnablePressuredExit</key>") != NULL &&
              strstr(xml, "<key>EnableTransactions</key>") != NULL &&
              strstr(xml, "PathState") == NULL,
              "12.2 generated XML contains all required keys + v2 guard keys and zero PathState");
        CHECK(jp_jb_plist_has_v2_guard_keys(xml, strlen(xml)) == 1,
              "12.2 generated XML passes jp_jb_plist_has_v2_guard_keys");

        const char *xml_legacy_v0100 =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>Label</key><string>com.lili.jetpilotd</string>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "<string>--launchd</string></array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer></dict></plist>";
        const char *xml_bad_epe =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>Label</key><string>com.lili.jetpilotd</string>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "<string>--launchd</string></array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer>"
            "<key>ProcessType</key><string>Standard</string>"
            "<key>EnablePressuredExit</key><true/>"
            "<key>EnableTransactions</key><false/></dict></plist>";
        const char *xml_bad_pt =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>Label</key><string>com.lili.jetpilotd</string>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "<string>--launchd</string></array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer>"
            "<key>ProcessType</key><string>Background</string>"
            "<key>EnablePressuredExit</key><false/>"
            "<key>EnableTransactions</key><false/></dict></plist>";
        CHECK(jp_jb_validate_plist_xml(xml_legacy_v0100, strlen(xml_legacy_v0100), NULL, 0) == 0 &&
              jp_jb_plist_has_v2_guard_keys(xml_legacy_v0100, strlen(xml_legacy_v0100)) == 0,
              "12.2 legacy v0.10.0 XML validates structurally but lacks v2 guard keys");
        CHECK(jp_jb_plist_has_v2_guard_keys(xml_bad_epe, strlen(xml_bad_epe)) == 0 &&
              jp_jb_plist_has_v2_guard_keys(xml_bad_pt, strlen(xml_bad_pt)) == 0,
              "12.2 wrong v2 guard key values rejected by jp_jb_plist_has_v2_guard_keys");

        /* Dirty / injection daemon paths rejected */
        const char *bad_paths[] = {
            "/var/containers/Bundle/Application/../evil/JetPilot.app/jetpilotd",
            "/var/containers/Bundle/Application/<script>/JetPilot.app/jetpilotd",
            "/var/containers/Bundle/Application/A&B/JetPilot.app/jetpilotd",
            "/var/containers/Bundle/Application/U1\n/JetPilot.app/jetpilotd",
            "/var/containers/Bundle/Application/U1/Other.app/other",
            "/usr/bin/jetpilotd",
            "",
            "relative/JetPilot.app/jetpilotd",
        };
        for (size_t i = 0; i < sizeof(bad_paths) / sizeof(bad_paths[0]); i++) {
            CHECK(jp_jb_build_plist_xml(bad_paths[i], xml, sizeof(xml), NULL) == -1,
                  "12.2 reject dirty/injection daemon path");
        }

        /* Tampered XML rejected */
        const char *xml_no_label =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "<string>--launchd</string></array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer></dict></plist>";
        const char *xml_no_arg =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>Label</key><string>com.lili.jetpilotd</string>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "</array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer></dict></plist>";
        const char *xml_bad_exit =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>Label</key><string>com.lili.jetpilotd</string>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "<string>--launchd</string></array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><true/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer></dict></plist>";
        const char *xml_pathstate =
            "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
            "<key>Label</key><string>com.lili.jetpilotd</string>"
            "<key>ProgramArguments</key><array><string>/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd</string>"
            "<string>--launchd</string></array><key>RunAtLoad</key><true/>"
            "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/><key>PathState</key><dict/></dict>"
            "<key>ThrottleInterval</key><integer>5</integer></dict></plist>";
        CHECK(jp_jb_validate_plist_xml(xml_no_label, strlen(xml_no_label), NULL, 0) == -1,
              "12.2 tampered XML missing Label rejected");
        CHECK(jp_jb_validate_plist_xml(xml_no_arg, strlen(xml_no_arg), NULL, 0) == -1,
              "12.2 tampered XML missing --launchd rejected");
        CHECK(jp_jb_validate_plist_xml(xml_bad_exit, strlen(xml_bad_exit), NULL, 0) == -1,
              "12.2 tampered XML SuccessfulExit=true rejected");
        CHECK(jp_jb_validate_plist_xml(xml_pathstate, strlen(xml_pathstate), NULL, 0) == -1,
              "12.2 tampered XML with PathState rejected");
        printf("  [12.2] plist XML build/validate & injection defense OK\n");
    }

    /* 12.3 Atomic write, /private/var normalization, stale/corrupt detection & safe removal */
    {
        char apps_rw[512], jb_rw[640], ld_rw[768], pl_rw[896];
        char bin_dir1[640], bin1[768], bin_dir2[640], bin2[768];
        jp_jb_join2(apps_rw, sizeof(apps_rw), base, "apps_rw");
        jp_jb_join2(jb_rw, sizeof(jb_rw), apps_rw, ".jbroot-TEST01");
        jp_jb_join2(ld_rw, sizeof(ld_rw), jb_rw, "Library/LaunchDaemons");
        jb_test_mkdir_p(ld_rw);
        jp_jb_join2(pl_rw, sizeof(pl_rw), ld_rw, JP_JB_PLIST_FILENAME);

        jp_jb_join2(bin_dir1, sizeof(bin_dir1), apps_rw, "UUID-OLD/JetPilot.app");
        jb_test_mkdir_p(bin_dir1);
        jp_jb_join2(bin1, sizeof(bin1), bin_dir1, "jetpilotd");
        jb_test_write_file(bin1, "#!/bin/sh\n", 0755);

        jp_jb_join2(bin_dir2, sizeof(bin_dir2), apps_rw, "UUID-NEW/JetPilot.app");
        jb_test_mkdir_p(bin_dir2);
        jp_jb_join2(bin2, sizeof(bin2), bin_dir2, "jetpilotd");
        jb_test_write_file(bin2, "#!/bin/sh\n", 0755);

        CHECK(jp_jb_write_plist_atomic_ex(pl_rw, bin1, 0, apps_rw, apps_rw) == 0,
              "12.3 atomic write plist succeeds");

        /* No leftover .com.lili.jetpilotd.plist.tmp.* */
        int leftover_tmp = 0;
        DIR *ldd = opendir(ld_rw);
        if (ldd) {
            struct dirent *e;
            while ((e = readdir(ldd)) != NULL) {
                if (strstr(e->d_name, ".tmp.") != NULL) leftover_tmp++;
            }
            closedir(ldd);
        }
        CHECK(leftover_tmp == 0, "12.3 zero leftover .tmp files in LaunchDaemons");

        /* Synced check */
        char actual[1024] = {0};
        CHECK(jp_jb_inspect_plist(pl_rw, bin1, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED &&
              strcmp(actual, bin1) == 0,
              "12.3 inspect same path returns JP_JB_PLIST_SYNCED");

        /* /private/var normalization equivalence */
        const char *pv1 = "/private/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
        const char *pv2 = "/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
        CHECK(strcmp(jp_jb_strip_private_var(pv1), jp_jb_strip_private_var(pv2)) == 0,
              "12.3 jp_jb_strip_private_var normalizes /private/var == /var");
        {
            char pl_pv[896], xml_pv[JP_JB_PLIST_MAX_BYTES];
            jp_jb_join2(pl_pv, sizeof(pl_pv), base, "norm_test.plist");
            CHECK(jp_jb_build_plist_xml(pv1, xml_pv, sizeof(xml_pv), NULL) == 0,
                  "12.3 build plist with /private/var path");
            jb_test_write_file(pl_pv, xml_pv, 0644);
            CHECK(jp_jb_inspect_plist(pl_pv, pv2, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3 inspect treats /private/var plist as SYNCED with /var expected path");
        }

        /* Stale path detection after simulated .tipa UUID change */
        actual[0] = '\0';
        CHECK(jp_jb_inspect_plist(pl_rw, bin2, actual, sizeof(actual)) == JP_JB_PLIST_STALE_PATH &&
              strcmp(actual, bin1) == 0,
              "12.3 inspect detects JP_JB_PLIST_STALE_PATH and returns old path");

        /* Overwrite restores SYNCED */
        CHECK(jp_jb_write_plist_atomic_ex(pl_rw, bin2, 0, apps_rw, apps_rw) == 0 &&
              jp_jb_inspect_plist(pl_rw, bin2, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED &&
              strcmp(actual, bin2) == 0,
              "12.3 overwrite with new path restores JP_JB_PLIST_SYNCED");

        /* Corrupt plist detection */
        jb_test_write_file(pl_rw, "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>Label</key>", 0644);
        CHECK(jp_jb_inspect_plist(pl_rw, bin2, actual, sizeof(actual)) == JP_JB_PLIST_CORRUPT,
              "12.3 truncated XML detected as JP_JB_PLIST_CORRUPT");
        /* Restore valid plist */
        CHECK(jp_jb_write_plist_atomic_ex(pl_rw, bin2, 0, apps_rw, apps_rw) == 0,
              "12.3 restore valid plist after corrupt test");

        /* Out-of-bounds target & symlink attacks rejected + diagnostic step codes (10..19) */
        int dstep_w = -1, dstep_r = -1;
        CHECK(jp_jb_write_plist_atomic_diag("/System/Library/LaunchDaemons/com.lili.jetpilotd.plist",
                                            bin2, 0, NULL, apps_rw, &dstep_w) == -1 &&
              dstep_w == JP_JB_STEP_BAD_TARGET &&
              jp_jb_remove_plist_diag("/System/Library/LaunchDaemons/com.lili.jetpilotd.plist",
                                      0, NULL, &dstep_r) == -1 &&
              dstep_r == JP_JB_STEP_BAD_TARGET,
              "12.3 /System/Library/LaunchDaemons rejected with JP_JB_STEP_BAD_TARGET (10)");

        int dstep_daemon = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_rw, "/usr/bin/jetpilotd", 0, apps_rw, apps_rw, &dstep_daemon) == -1 &&
              dstep_daemon == JP_JB_STEP_BAD_DAEMON,
              "12.3 invalid daemon path /usr/bin/jetpilotd rejected with JP_JB_STEP_BAD_DAEMON (13)");

        char wrong_name[896];
        jp_jb_join2(wrong_name, sizeof(wrong_name), ld_rw, "com.evil.other.plist");
        CHECK(jp_jb_write_plist_atomic_ex(wrong_name, bin2, 0, apps_rw, apps_rw) == -1 &&
              jp_jb_remove_plist_ex(wrong_name, 0, apps_rw) == -1,
              "12.3 non-com.lili.jetpilotd.plist filename rejected for write & remove");

        /* Symlinked Library/LaunchDaemons dir rejected */
        char jb_symdir[640], lib_sym[768], ld_sym[896], real_out[768], pl_symdir[1024];
        jp_jb_join2(jb_symdir, sizeof(jb_symdir), apps_rw, ".jbroot-SYMDIR");
        jp_jb_join2(lib_sym, sizeof(lib_sym), jb_symdir, "Library");
        jb_test_mkdir_p(lib_sym);
        jp_jb_join2(real_out, sizeof(real_out), base, "outside_dir");
        jb_test_mkdir_p(real_out);
        jp_jb_join2(ld_sym, sizeof(ld_sym), lib_sym, "LaunchDaemons");
        CHECK(symlink(real_out, ld_sym) == 0, "12.3 create symlink LaunchDaemons");
        jp_jb_join2(pl_symdir, sizeof(pl_symdir), ld_sym, JP_JB_PLIST_FILENAME);
        int dstep_ld_w = -1, dstep_ld_r = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_symdir, bin2, 0, apps_rw, apps_rw, &dstep_ld_w) == -1 &&
              dstep_ld_w == JP_JB_STEP_BAD_LD_DIR &&
              jp_jb_remove_plist_diag(pl_symdir, 0, apps_rw, &dstep_ld_r) == -1 &&
              dstep_ld_r == JP_JB_STEP_BAD_LD_DIR,
              "12.3 symlinked LaunchDaemons dir rejected with JP_JB_STEP_BAD_LD_DIR (12)");

        /* Symlinked target plist rejected and sentinel file untouched */
        char jb_sympl[640], ld_sympl[768], pl_sympl[896], sentinel[640];
        jp_jb_join2(jb_sympl, sizeof(jb_sympl), apps_rw, ".jbroot-SYMPL");
        jp_jb_join2(ld_sympl, sizeof(ld_sympl), jb_sympl, "Library/LaunchDaemons");
        jb_test_mkdir_p(ld_sympl);
        jp_jb_join2(sentinel, sizeof(sentinel), base, "sentinel_keep.txt");
        jb_test_write_file(sentinel, "KEEP_SAFE\n", 0644);
        jp_jb_join2(pl_sympl, sizeof(pl_sympl), ld_sympl, JP_JB_PLIST_FILENAME);
        CHECK(symlink(sentinel, pl_sympl) == 0, "12.3 create symlink plist");
        int dstep_ex_w = -1, dstep_ex_r = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_sympl, bin2, 0, apps_rw, apps_rw, &dstep_ex_w) == -1 &&
              dstep_ex_w == JP_JB_STEP_BAD_EXISTING &&
              jp_jb_remove_plist_diag(pl_sympl, 0, apps_rw, &dstep_ex_r) == -1 &&
              dstep_ex_r == JP_JB_STEP_BAD_EXISTING,
              "12.3 symlinked target plist rejected with JP_JB_STEP_BAD_EXISTING (16)");
        {
            FILE *sf = jp_real_fopen(sentinel, "r");
            char sbuf[64] = {0};
            if (sf) {
                size_t rd = fread(sbuf, 1, sizeof(sbuf) - 1, sf);
                sbuf[rd] = '\0';
                fclose(sf);
            }
            CHECK(strcmp(sbuf, "KEEP_SAFE\n") == 0,
                  "12.3 symlink target sentinel remains completely untouched");
        }

        /* Safe valid write & removal + idempotence with JP_JB_STEP_OK (0) */
        int dstep_ok_w = -1, dstep_ok_r1 = -1, dstep_ok_r2 = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_rw, bin2, 0, apps_rw, apps_rw, &dstep_ok_w) == 0 &&
              dstep_ok_w == JP_JB_STEP_OK,
              "12.3 valid write returns 0 with JP_JB_STEP_OK (0)");

        /* task-20270101-02: jp_jb_dir_stat_allowed() pure metadata permission matrix */
        /* Library rules (require_root_owner=1, allow_root_group_write=1) */
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0755, 0, 0, 1, 1) == 0,
              "12.3 matrix Library (0755 root:wheel) allowed");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0775, 0, 0, 1, 1) == 0,
              "12.3 matrix Library (0775 root:wheel) allowed");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0777, 0, 0, 1, 1) == -1,
              "12.3 matrix Library (0777 root:wheel) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0775, 0, 501, 1, 1) == -1,
              "12.3 matrix Library (0775 root:non-wheel) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0755, 501, 501, 1, 1) == -1,
              "12.3 matrix Library (0755 non-root) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0775, 501, 0, 1, 1) == -1,
              "12.3 matrix Library (0775 non-root even gid=0) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFLNK | 0755, 0, 0, 1, 1) == -1,
              "12.3 matrix Library (symlink) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFREG | 0755, 0, 0, 1, 1) == -1,
              "12.3 matrix Library (regular file) rejected");
        /* jbroot & LaunchDaemons strict rules (require_root_owner=1, allow_root_group_write=0) */
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0755, 0, 0, 1, 0) == 0,
              "12.3 matrix strict (0755 root:wheel) allowed");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0775, 0, 0, 1, 0) == -1,
              "12.3 matrix strict (0775 root:wheel) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0777, 0, 0, 1, 0) == -1,
              "12.3 matrix strict (0777 root:wheel) rejected");
        CHECK(jp_jb_dir_stat_allowed(S_IFDIR | 0755, 501, 0, 1, 0) == -1,
              "12.3 matrix strict (0755 non-root) rejected");
        printf("  [12.3a] jp_jb_dir_stat_allowed() 12-case permission matrix OK (Library 0775 wheel=allow, strict 0775=deny)\n");

        /* task-20270101-02: real temp directory tree layered mode & symlink checks */
        char lib_rw[768];
        jp_jb_join2(lib_rw, sizeof(lib_rw), jb_rw, "Library");
        CHECK(chmod(jb_rw, 0755) == 0 && chmod(lib_rw, 0775) == 0 && chmod(ld_rw, 0755) == 0,
              "12.3 chmod Library=0775 while jbroot/LaunchDaemons=0755");
        int dstep_lib775 = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_rw, bin2, 0, apps_rw, apps_rw, &dstep_lib775) == 0 &&
              dstep_lib775 == JP_JB_STEP_OK,
              "12.3 Library 0775 write succeeds with JP_JB_STEP_OK (0)");

        CHECK(chmod(lib_rw, 0777) == 0, "12.3 chmod Library=0777");
        int dstep_lib777 = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_rw, bin2, 0, apps_rw, apps_rw, &dstep_lib777) == -1 &&
              dstep_lib777 == JP_JB_STEP_BAD_LD_DIR,
              "12.3 Library 0777 rejected with JP_JB_STEP_BAD_LD_DIR (12)");
        CHECK(chmod(lib_rw, 0755) == 0, "12.3 restore Library=0755");

        CHECK(chmod(ld_rw, 0775) == 0, "12.3 chmod LaunchDaemons=0775");
        int dstep_ld775 = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_rw, bin2, 0, apps_rw, apps_rw, &dstep_ld775) == -1 &&
              dstep_ld775 == JP_JB_STEP_BAD_LD_DIR,
              "12.3 LaunchDaemons 0775 still rejected with JP_JB_STEP_BAD_LD_DIR (12)");
        CHECK(chmod(ld_rw, 0755) == 0, "12.3 restore LaunchDaemons=0755");

        CHECK(chmod(jb_rw, 0775) == 0, "12.3 chmod jbroot=0775");
        int dstep_jb775 = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_rw, bin2, 0, apps_rw, apps_rw, &dstep_jb775) == -1 &&
              dstep_jb775 == JP_JB_STEP_BAD_JBROOT,
              "12.3 jbroot 0775 still rejected with JP_JB_STEP_BAD_JBROOT (11)");
        CHECK(chmod(jb_rw, 0755) == 0, "12.3 restore jbroot=0755");

        int nonroot_lstat_checked = 0;
        if (geteuid() != 0) {
            CHECK(jp_jb_check_dir_node_ex(lib_rw, 1, 1) == -1,
                  "12.3 real lstat rejects non-root owner even with allow_root_group_write=1");
            nonroot_lstat_checked = 1;
        }

        /* Symlinked <jbroot>/Library pointing to external dir rejected for write & remove */
        char jb_symlib[640], ext_lib[768], ext_lib_ld[896], symlib_link[768], pl_symlib[1024];
        jp_jb_join2(jb_symlib, sizeof(jb_symlib), apps_rw, ".jbroot-SYMLIB");
        jb_test_mkdir_p(jb_symlib);
        jp_jb_join2(ext_lib, sizeof(ext_lib), base, "outside_lib_dir");
        jp_jb_join2(ext_lib_ld, sizeof(ext_lib_ld), ext_lib, "LaunchDaemons");
        jb_test_mkdir_p(ext_lib_ld);
        jp_jb_join2(symlib_link, sizeof(symlib_link), jb_symlib, "Library");
        CHECK(symlink(ext_lib, symlib_link) == 0, "12.3 create symlink <jbroot>/Library");
        jp_jb_join2(pl_symlib, sizeof(pl_symlib), symlib_link, "LaunchDaemons/" JP_JB_PLIST_FILENAME);
        int dstep_symlib_w = -1, dstep_symlib_r = -1;
        CHECK(jp_jb_write_plist_atomic_diag(pl_symlib, bin2, 0, apps_rw, apps_rw, &dstep_symlib_w) == -1 &&
              dstep_symlib_w == JP_JB_STEP_BAD_LD_DIR &&
              jp_jb_remove_plist_diag(pl_symlib, 0, apps_rw, &dstep_symlib_r) == -1 &&
              dstep_symlib_r == JP_JB_STEP_BAD_LD_DIR,
              "12.3 symlinked <jbroot>/Library rejected with JP_JB_STEP_BAD_LD_DIR (12)");
        printf("  [12.3b] real temp dir mode/owner/symlink checks OK (lib775=%d lib777=%d ld775=%d jb775=%d nonroot=%d symlib=%d/%d)\n",
               dstep_lib775, dstep_lib777, dstep_ld775, dstep_jb775, nonroot_lstat_checked,
               dstep_symlib_w, dstep_symlib_r);

        /* [12.3c] task-20270101-03: bidirectional /private/var norm, RootHide plistpatch.m rewrite, realpath mirror & stale controls */
        {
            static const char kPatchedPlistFmt[] =
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                "<plist version=\"1.0\">\n"
                "<dict>\n"
                "\t<key>EnablePressuredExit</key>\n"
                "\t<false/>\n"
                "\t<key>EnableTransactions</key>\n"
                "\t<false/>\n"
                "\t<key>ExitTimeOut</key>\n"
                "\t<integer>10</integer>\n"
                "\t<key>GroupName</key>\n"
                "\t<string>wheel</string>\n"
                "\t<key>KeepAlive</key>\n"
                "\t<dict>\n"
                "\t\t<key>SuccessfulExit</key>\n"
                "\t\t<false/>\n"
                "\t</dict>\n"
                "\t<key>Label</key>\n"
                "\t<string>com.lili.jetpilotd</string>\n"
                "\t<key>ProcessType</key>\n"
                "\t<string>Standard</string>\n"
                "\t<key>ProgramArguments</key>\n"
                "\t<array>\n"
                "\t\t<string>%s</string>\n"
                "\t\t<string>--launchd</string>\n"
                "\t</array>\n"
                "\t<key>RunAtLoad</key>\n"
                "\t<true/>\n"
                "\t<key>ThrottleInterval</key>\n"
                "\t<integer>5</integer>\n"
                "\t<key>UserName</key>\n"
                "\t<string>root</string>\n"
                "\t<key>__Patched</key>\n"
                "\t<true/>\n"
                "</dict>\n"
                "</plist>\n";
            char xml_patched[JP_JB_PLIST_MAX_BYTES];
            char prog_case[1024];
            char jb_ext[1024];
            const char *u1_var  = "/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
            const char *u1_priv = "/private/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
            const char *u2_var  = "/var/containers/Bundle/Application/U2/JetPilot.app/jetpilotd";
            const char *other_var = "/var/containers/Bundle/Application/U1/Other.app/jetpilotd";

            /* 1) Bidirectional /private/var <-> /var normalization */
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, u1_priv);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3c /private/var plist vs /var expect -> SYNCED");

            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, u1_var);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_priv, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3c /var plist vs /private/var expect -> SYNCED");

            /* 2) RootHide plistpatch.m rewritten plist (with __Patched + alphabetical keys) */
            CHECK(jp_jb_extract_jbroot_from_plist(pl_rw, jb_ext, sizeof(jb_ext)) == 0 &&
                  strcmp(jb_ext, jb_rw) == 0,
                  "12.3c extract active jbroot from real pl_rw");

            snprintf(prog_case, sizeof(prog_case), "%s%s", jb_rw, u1_var);
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, prog_case);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED &&
                  strcmp(actual, prog_case) == 0,
                  "12.3c <active_jbroot>/var/... patched plist vs /var expect -> SYNCED");
            CHECK(jp_jb_inspect_plist(pl_rw, u1_priv, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3c <active_jbroot>/var/... patched plist vs /private/var expect -> SYNCED");

            snprintf(prog_case, sizeof(prog_case), "%s%s", jb_rw, u1_priv);
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, prog_case);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3c <active_jbroot>/private/var/... patched plist vs /var expect -> SYNCED");
            CHECK(jp_jb_inspect_plist(pl_rw, u1_priv, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3c <active_jbroot>/private/var/... patched plist vs /private/var expect -> SYNCED");

            snprintf(prog_case, sizeof(prog_case), "%s/rootfs%s", jb_rw, u1_var);
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, prog_case);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED,
                  "12.3c <active_jbroot>/rootfs/var/... patched plist vs /var expect -> SYNCED");

            /* Cross-prefix combination: plist_path with /private/var/ vs prog0 with /var/ (and vice versa) */
            const char *vpl_priv = "/private/var/containers/Bundle/Application/.jbroot-NEW111/Library/LaunchDaemons/com.lili.jetpilotd.plist";
            const char *vpl_var  = "/var/containers/Bundle/Application/.jbroot-NEW111/Library/LaunchDaemons/com.lili.jetpilotd.plist";
            const char *vprog_var_var   = "/var/containers/Bundle/Application/.jbroot-NEW111/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
            const char *vprog_priv_var  = "/private/var/containers/Bundle/Application/.jbroot-NEW111/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
            const char *vprog_var_priv  = "/var/containers/Bundle/Application/.jbroot-NEW111/private/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
            const char *vprog_var_rfs   = "/var/containers/Bundle/Application/.jbroot-NEW111/rootfs/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd";
            CHECK(jp_jb_program_matches_expected(vpl_priv, vprog_var_var, u1_var) == 1 &&
                  jp_jb_program_matches_expected(vpl_priv, vprog_var_var, u1_priv) == 1 &&
                  jp_jb_program_matches_expected(vpl_priv, vprog_var_priv, u1_var) == 1 &&
                  jp_jb_program_matches_expected(vpl_priv, vprog_var_rfs, u1_var) == 1 &&
                  jp_jb_program_matches_expected(vpl_var, vprog_priv_var, u1_var) == 1 &&
                  jp_jb_program_matches_expected(vpl_var, vprog_priv_var, u1_priv) == 1,
                  "12.3c cross /private/var plist_path and /var prog0 prefixes -> SYNCED");

            /* 3) Real filesystem symlink mirror realpath() check (<jb_rw>/mirror_apps -> <apps_rw>) */
            char mirror_link[768], mirror_bin_new[896], mirror_bin_old[896];
            jp_jb_join2(mirror_link, sizeof(mirror_link), jb_rw, "mirror_apps");
            CHECK(symlink(apps_rw, mirror_link) == 0,
                  "12.3c create realpath mirror symlink <jb_rw>/mirror_apps -> <apps_rw>");
            jp_jb_join2(mirror_bin_new, sizeof(mirror_bin_new), mirror_link, "UUID-NEW/JetPilot.app/jetpilotd");
            jp_jb_join2(mirror_bin_old, sizeof(mirror_bin_old), mirror_link, "UUID-OLD/JetPilot.app/jetpilotd");

            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, mirror_bin_new);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, bin2, actual, sizeof(actual)) == JP_JB_PLIST_SYNCED &&
                  strcmp(actual, mirror_bin_new) == 0,
                  "12.3c realpath mirror UUID-NEW vs bin2 -> SYNCED");

            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, mirror_bin_old);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, bin2, actual, sizeof(actual)) == JP_JB_PLIST_STALE_PATH &&
                  strcmp(actual, mirror_bin_old) == 0,
                  "12.3c realpath mirror UUID-OLD vs bin2 -> STALE_PATH");
            (void)unlink(mirror_link);

            /* 4) Real upgrade & mismatch negative controls (MUST be STALE_PATH) */
            snprintf(prog_case, sizeof(prog_case), "%s%s", jb_rw, u1_var);
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, prog_case);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u2_var, actual, sizeof(actual)) == JP_JB_PLIST_STALE_PATH,
                  "12.3c <active_jbroot>/.../U1/... vs .../U2/... -> STALE_PATH");

            /* Mismatched stale .jbroot-OLD999 inside plist under .jbroot-NEW111 */
            char jb_new111[640], ld_new111[768], pl_new111[896], prog_old999[1024];
            jp_jb_join2(jb_new111, sizeof(jb_new111), apps_rw, ".jbroot-NEW111");
            jp_jb_join2(ld_new111, sizeof(ld_new111), jb_new111, "Library/LaunchDaemons");
            jb_test_mkdir_p(ld_new111);
            jp_jb_join2(pl_new111, sizeof(pl_new111), ld_new111, JP_JB_PLIST_FILENAME);
            snprintf(prog_old999, sizeof(prog_old999), "%s/.jbroot-OLD999%s", apps_rw, u1_var);
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, prog_old999);
            jb_test_write_file(pl_new111, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_new111, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_STALE_PATH &&
                  jp_jb_program_matches_expected(
                      vpl_var,
                      "/var/containers/Bundle/Application/.jbroot-OLD999/var/containers/Bundle/Application/U1/JetPilot.app/jetpilotd",
                      u1_var) == 0,
                  "12.3c mismatched .jbroot-OLD999 under .jbroot-NEW111 -> STALE_PATH");

            /* Same UUID but different app name Other.app vs JetPilot.app */
            snprintf(prog_case, sizeof(prog_case), "%s%s", jb_rw, other_var);
            snprintf(xml_patched, sizeof(xml_patched), kPatchedPlistFmt, prog_case);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_STALE_PATH &&
                  jp_jb_program_matches_expected(vpl_var, other_var, u1_var) == 0,
                  "12.3c same UUID different app Other.app vs JetPilot.app -> STALE_PATH");

            /* 5) Legacy v0.10.0 plist (missing v2 guard keys) triggers STALE_PATH for smooth upgrade (NOT SYNCED, NOT CORRUPT) */
            static const char kLegacyV0100PlistFmt[] =
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                "<plist version=\"1.0\">\n"
                "<dict>\n"
                "\t<key>ExitTimeOut</key>\n"
                "\t<integer>10</integer>\n"
                "\t<key>GroupName</key>\n"
                "\t<string>wheel</string>\n"
                "\t<key>KeepAlive</key>\n"
                "\t<dict>\n"
                "\t\t<key>SuccessfulExit</key>\n"
                "\t\t<false/>\n"
                "\t</dict>\n"
                "\t<key>Label</key>\n"
                "\t<string>com.lili.jetpilotd</string>\n"
                "\t<key>ProgramArguments</key>\n"
                "\t<array>\n"
                "\t\t<string>%s</string>\n"
                "\t\t<string>--launchd</string>\n"
                "\t</array>\n"
                "\t<key>RunAtLoad</key>\n"
                "\t<true/>\n"
                "\t<key>ThrottleInterval</key>\n"
                "\t<integer>5</integer>\n"
                "\t<key>UserName</key>\n"
                "\t<string>root</string>\n"
                "</dict>\n"
                "</plist>\n";
            snprintf(xml_patched, sizeof(xml_patched), kLegacyV0100PlistFmt, u1_var);
            jb_test_write_file(pl_rw, xml_patched, 0644);
            CHECK(jp_jb_inspect_plist(pl_rw, u1_var, actual, sizeof(actual)) == JP_JB_PLIST_STALE_PATH &&
                  strcmp(actual, u1_var) == 0,
                  "12.3c legacy v0.10.0 plist without v2 guard keys -> STALE_PATH (smooth upgrade, not CORRUPT)");

            /* Restore pl_rw to clean bin2 before subsequent remove checks */
            CHECK(jp_jb_write_plist_atomic_ex(pl_rw, bin2, 0, apps_rw, apps_rw) == 0,
                  "12.3c restore pl_rw to bin2");
            printf("  [12.3c] /private/var bi-norm, RootHide plistpatch rewrite, realpath mirror & stale controls OK\n");
        }

        CHECK(jp_jb_remove_plist_diag(pl_rw, 0, apps_rw, &dstep_ok_r1) == 0 &&
              dstep_ok_r1 == JP_JB_STEP_OK,
              "12.3 remove valid plist returns 0 with JP_JB_STEP_OK (0)");
        CHECK(jp_jb_remove_plist_diag(pl_rw, 0, apps_rw, &dstep_ok_r2) == 0 &&
              dstep_ok_r2 == JP_JB_STEP_OK,
              "12.3 second remove is idempotent and returns 0 with JP_JB_STEP_OK (0)");
        CHECK(jp_jb_inspect_plist(pl_rw, bin2, actual, sizeof(actual)) == JP_JB_PLIST_NOT_INSTALLED,
              "12.3 inspect after remove returns JP_JB_PLIST_NOT_INSTALLED");
        printf("  [12.3] atomic write, /private/var norm, stale/corrupt, symlink guard, removal & diag steps OK (target=%d ld=%d daemon=%d existing=%d ok=%d/%d)\n",
               dstep_w, dstep_ld_w, dstep_daemon, dstep_ex_w, dstep_ok_w, dstep_ok_r1);
    }

    jb_test_rm_rf(base);

    /* 12.4 jp_launchd_exit_code() full 16-row truth table + START fingerprint compatibility */
    {
        int ones = 0;
        for (int lm = 0; lm <= 1; lm++) {
            for (int sig = 0; sig <= 1; sig++) {
                for (int flg = 0; flg <= 1; flg++) {
                    for (int cst = 0; cst <= 1; cst++) {
                        int expect = (lm == 1 && sig == 1 && flg == 1 && cst == 0) ? 1 : 0;
                        int got = jp_launchd_exit_code(lm, sig, flg, cst);
                        CHECK(got == expect, "12.4 jp_launchd_exit_code 16-combo truth table");
                        if (got == 1) ones++;
                    }
                }
            }
        }
        CHECK(ones == 1, "12.4 exactly 1 of 16 combinations returns exit_code==1");
        CHECK(strcmp(jp_stop_reason_str(1, 0, 0), "flag_removed") == 0 &&
              strcmp(jp_stop_reason_str(0, 1, 1), "config_stop") == 0 &&
              strcmp(jp_stop_reason_str(1, 1, 0), "sigterm") == 0 &&
              strcmp(jp_stop_reason_str(0, 1, 0), "other") == 0,
              "12.4 jp_stop_reason_str covers all 4 stop reasons");

        test_logs_reset();
        g_launchd_mode = 1;
        g_fast_mode = FAST_MODE_PID1;
        g_nprotect = 2;
        g_ndemote = 1;
        g_nrestart_rules = 1;
        g_pulse_cfg_file_absent = 0;
        g_npulse_rules = 1;
        g_pulse_rules[0].enabled = 1;
        g_bgkill_cfg_file_absent = 0;
        g_bgkill_master = 1;
        g_nbgkill_rules = 1;
        g_bgkill_rules[0].enabled = 1;
        jp_log_start_fingerprint();
        g_launchd_mode = 0;
        char start_line[1024] = {0};
        CHECK(test_logs_find_last("START ", start_line, sizeof(start_line)),
              "12.4 START line captured with g_launchd_mode=1");
        CHECK(strstr(start_line, "fast_mode=") != NULL &&
              strstr(start_line, "rules=") != NULL &&
              strstr(start_line, "launchd=1") != NULL,
              "12.4 START line preserves fast_mode/rules and appends launchd=1");
        printf("  [12.4] 16-row exit_code truth table + START launchd=1 OK (%s)\n", start_line);
    }

    /* 12.5 Source-level static anchors across all controlled files */
    {
        char *jsrc = read_jetpilotd_source();
        char *jbh  = read_repo_rel_file("src/app/jp_jb_launchd.h");
        char *jbm  = read_repo_rel_file("src/app/JPLaunchDaemonManager.m");
        char *dm   = read_repo_rel_file("src/app/JPDaemonManager.m");
        char *slc  = read_repo_rel_file("src/app/JPSLCManager.m");
        char *mt   = read_repo_rel_file("src/app/JPMainTabVC.m");
        char *wf   = read_repo_rel_file(".github/workflows/build-jetpilot.yml");

        CHECK(jsrc && jbh && jbm && dm && slc && mt && wf,
              "12.5 read all controlled source files");
        if (jsrc && jbh && jbm && dm && slc && mt && wf) {
            /* jetpilotd.c main() */
            const char *m_beg = strstr(jsrc, "int main(");
            CHECK(m_beg != NULL &&
                  strstr(m_beg, "--launchd") != NULL &&
                  strstr(m_beg, "--jb-write-plist") != NULL &&
                  strstr(m_beg, "--jb-remove-plist") != NULL &&
                  strstr(m_beg, "jp_jb_write_plist_atomic_diag(") != NULL &&
                  strstr(m_beg, "jp_jb_remove_plist_diag(") != NULL &&
                  strstr(m_beg, "flag_absent") != NULL &&
                  strstr(m_beg, "jp_launchd_exit_code(") != NULL &&
                  strstr(m_beg, "jp_launchd_self_guard_init()") != NULL &&
                  strstr(m_beg, "jp_launchd_self_guard_on_drift(") != NULL,
                  "12.5 jetpilotd.c main() has --launchd, --jb-write-plist, --jb-remove-plist, diag calls, flag_absent, jp_launchd_exit_code(, self_guard hooks");
            CHECK(strstr(jsrc, "RTLD_DEFAULT") == NULL,
                  "12.5 src/jetpilotd.c forbids RTLD_DEFAULT (POSIX dlopen libSystem.B.dylib only)");

            /* jp_jb_launchd.h */
            CHECK(strstr(jbh, "fopen(") == NULL &&
                  strstr(jbh, "system(") == NULL &&
                  strstr(jbh, "popen(") == NULL &&
                  strstr(jbh, "EnablePressuredExit") != NULL &&
                  strstr(jbh, "EnableTransactions") != NULL &&
                  strstr(jbh, "ProcessType") != NULL &&
                  strstr(jbh, "jp_jb_plist_has_v2_guard_keys(") != NULL,
                  "12.5 jp_jb_launchd.h has zero fopen/system/popen and includes v2 guard keys + helper");
            const char *bp_beg = strstr(jbh, "jp_jb_build_plist_xml(");
            const char *bp_end = bp_beg ? strstr(bp_beg, "\n}\n") : NULL;
            CHECK(bp_beg && bp_end, "12.5 locate jp_jb_build_plist_xml body");
            if (bp_beg && bp_end) {
                const char *ps = strstr(bp_beg, "PathState");
                CHECK(ps == NULL || ps > bp_end,
                      "12.5 jp_jb_build_plist_xml body contains zero PathState");
            }
            const char *vt_beg = strstr(jbh, "jp_jb_validate_plist_target_diag(");
            const char *vt_end = vt_beg ? strstr(vt_beg, "\n}\n") : NULL;
            CHECK(vt_beg && vt_end, "12.5 locate jp_jb_validate_plist_target_diag body");
            if (vt_beg && vt_end) {
                const char *c_jb  = strstr(vt_beg, "jp_jb_check_dir_node_ex(jbroot, require_root_owner, 0)");
                const char *c_lib = strstr(vt_beg, "jp_jb_check_dir_node_ex(lib_dir, require_root_owner, 1)");
                const char *c_ld  = strstr(vt_beg, "jp_jb_check_dir_node_ex(ld_dir, require_root_owner, 0)");
                CHECK(c_jb != NULL && c_jb < vt_end &&
                      c_lib != NULL && c_lib < vt_end &&
                      c_ld != NULL && c_ld < vt_end,
                      "12.5 jp_jb_validate_plist_target_diag relaxes only lib_dir (1) and keeps jbroot/ld_dir strict (0)");
            }
            const char *ip_beg = strstr(jbh, "jp_jb_inspect_plist(");
            const char *ip_end = ip_beg ? strstr(ip_beg, "\n}\n") : NULL;
            CHECK(ip_beg && ip_end, "12.5 locate jp_jb_inspect_plist body");
            if (ip_beg && ip_end) {
                const char *c_match = strstr(ip_beg, "jp_jb_program_matches_expected(");
                CHECK(c_match != NULL && c_match < ip_end,
                      "12.5 jp_jb_inspect_plist calls jp_jb_program_matches_expected(");
            }
            const char *pm_beg = strstr(jbh, "jp_jb_program_matches_expected(");
            const char *pm_end = pm_beg ? strstr(pm_beg, "\n}\n") : NULL;
            CHECK(pm_beg && pm_end, "12.5 locate jp_jb_program_matches_expected body");
            if (pm_beg && pm_end) {
                const char *c_rp = strstr(pm_beg, "realpath(");
                const char *c_np = strstr(pm_beg, "jp_jb_normalize_program_path(");
                CHECK(c_rp != NULL && c_rp < pm_end &&
                      c_np != NULL && c_np < pm_end,
                      "12.5 jp_jb_program_matches_expected contains realpath( and jp_jb_normalize_program_path(");
            }

            /* JPLaunchDaemonManager.m */
            CHECK(strstr(jbm, "system(") == NULL &&
                  strstr(jbm, "popen(") == NULL &&
                  strstr(jbm, "/bin/sh") == NULL &&
                  strstr(jbm, "launchctl disable") == NULL &&
                  strstr(jbm, "disabled.plist") == NULL,
                  "12.5 JPLaunchDaemonManager.m forbids system/popen/sh/launchctl disable/disabled.plist");
            CHECK(strstr(jbm, "com.lili.jetpilot.jb.launchd") != NULL &&
                  strstr(jbm, "bootout") != NULL &&
                  strstr(jbm, "bootstrap") != NULL &&
                  strstr(jbm, "--jb-write-plist") != NULL &&
                  strstr(jbm, "--jb-remove-plist") != NULL &&
                  strstr(jbm, "JB_LAUNCHD_OP") != NULL &&
                  strstr(jbm, "JB_LAUNCHD_ENV") != NULL &&
                  strstr(jbm, "JB_LAUNCHD_PLIST state=") != NULL,
                  "12.5 JPLaunchDaemonManager.m includes serial queue, bootout/bootstrap, plist CLI & logs (incl. JB_LAUNCHD_PLIST state=)");

            /* r1 ordering & kickstart-not-fake-ok assertions in JPLaunchDaemonManager.m */
            const char *ins_beg = strstr(jbm, "- (void)installOrSyncAndStart:");
            const char *ins_end = ins_beg ? strstr(ins_beg, "\n}\n") : NULL;
            const char *ins_wr  = ins_beg ? strstr(ins_beg, "--jb-write-plist") : NULL;
            const char *ins_wt  = ins_beg ? strstr(ins_beg, "JPWaitForDaemonExit(") : NULL;
            CHECK(ins_beg && ins_end && ins_wr && ins_wt &&
                  ins_wr < ins_end && ins_wt < ins_end && ins_wr < ins_wt,
                  "12.5 r1 installOrSyncAndStart writes plist strictly before stopping old daemon (JPWaitForDaemonExit)");

            const char *bs_beg = strstr(jbm, "static int JPBootstrapWithRetry(");
            const char *bs_end = bs_beg ? strstr(bs_beg, "\n}\n") : NULL;
            const char *bs_ks  = bs_beg ? strstr(bs_beg, "\"kickstart\"") : NULL;
            const char *bs_kf  = bs_beg ? strstr(bs_beg, "\"-k\"") : NULL;
            const char *bs_fak = bs_beg ? strstr(bs_beg, "ex = 0;") : NULL;
            CHECK(bs_beg && bs_end && bs_ks && bs_kf &&
                  bs_ks < bs_end && bs_kf < bs_end &&
                  (bs_fak == NULL || bs_fak > bs_end),
                  "12.5 r1 JPBootstrapWithRetry uses kickstart -k instead of faking ex = 0");

            const char *sm_beg = strstr(jbm, "- (int)startManagedDaemonWithBinaryPath:");
            const char *sm_end = sm_beg ? strstr(sm_beg, "\n}\n") : NULL;
            const char *sm_jl  = sm_beg ? strstr(sm_beg, "else if (finalSnap.jobLoaded)") : NULL;
            CHECK(sm_beg && sm_end && (sm_jl == NULL || sm_jl > sm_end),
                  "12.5 r1 startManagedDaemonWithBinaryPath removes else if (finalSnap.jobLoaded) fake-success branch");

            /* JPDaemonManager.m */
            const char *st_beg = strstr(dm, "+ (int)startDaemonWithLastSpawnTime:");
            const char *st_end = st_beg ? strstr(st_beg, "\n}\n") : NULL;
            const char *sp_beg = strstr(dm, "+ (void)stopDaemon");
            const char *sp_end = sp_beg ? strstr(sp_beg, "\n}\n") : NULL;
            CHECK(st_beg && st_end &&
                  strstr(st_beg, "JPLaunchDaemonManager") != NULL &&
                  strstr(st_beg, "JPLaunchDaemonManager") < st_end &&
                  strstr(st_beg, "posix_spawn(") != NULL &&
                  strstr(st_beg, "posix_spawn(") < st_end,
                  "12.5 JPDaemonManager startDaemon wires JPLaunchDaemonManager and preserves TrollStore posix_spawn");
            CHECK(sp_beg && sp_end &&
                  strstr(sp_beg, "bootoutIfActiveAsync") != NULL &&
                  strstr(sp_beg, "bootoutIfActiveAsync") < sp_end,
                  "12.5 JPDaemonManager stopDaemon calls bootoutIfActiveAsync");

            /* JPSLCManager.m */
            const char *bg_beg = strstr(slc, "- (BOOL)handleBackgroundLocationLaunch");
            const char *bg_end = bg_beg ? strstr(bg_beg, "\n}\n") : NULL;
            const char *en_beg = strstr(slc, "- (BOOL)ensureDaemonAliveIfDeadWithReason:");
            const char *en_end = en_beg ? strstr(en_beg, "\n}\n") : NULL;
            CHECK(bg_beg && bg_end &&
                  strstr(bg_beg, "SLC_SKIP") != NULL &&
                  strstr(bg_beg, "SLC_SKIP") < bg_end,
                  "12.5 JPSLCManager handleBackgroundLocationLaunch logs SLC_SKIP");
            CHECK(en_beg && en_end &&
                  strstr(en_beg, "SLC_SKIP") != NULL &&
                  strstr(en_beg, "SLC_SKIP") < en_end &&
                  strstr(en_beg, "SLC_RELAUNCH") != NULL &&
                  strstr(en_beg, "SLC_RELAUNCH") < en_end,
                  "12.5 JPSLCManager ensureDaemonAliveIfDeadWithReason logs SLC_SKIP and SLC_RELAUNCH");

            /* JPMainTabVC.m */
            const char *rs_beg = strstr(mt, "- (void)refreshStatus {");
            const char *rs_end = rs_beg ? strstr(rs_beg, "\n}\n") : NULL;
            CHECK(rs_beg && rs_end, "12.5 locate JPMainTabVC refreshStatus");
            if (rs_beg && rs_end) {
                const char *call_card = strstr(rs_beg, "refreshJBLaunchdCard");
                const char *call_async = strstr(rs_beg, "refreshStatusAsyncWithCompletion:");
                CHECK(call_card != NULL && call_card < rs_end &&
                      (call_async == NULL || call_async > rs_end),
                      "12.5 JPMainTabVC refreshStatus calls refreshJBLaunchdCard and NEVER refreshStatusAsyncWithCompletion:");
            }
            const char *jb_card_beg = strstr(mt, "- (UIView *)createJBLaunchdCard {");
            const char *jb_card_end = jb_card_beg ? strstr(jb_card_beg, "\n}\n") : NULL;
            CHECK(jb_card_beg && jb_card_end &&
                  strstr(jb_card_beg, "self.jbLaunchdSyncButton = [JPExpandHitButton systemButton44];") != NULL &&
                  strstr(jb_card_beg, "self.jbLaunchdSyncButton = [JPExpandHitButton systemButton44];") < jb_card_end &&
                  strstr(jb_card_beg, "[self.jbLaunchdSyncButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
                  strstr(jb_card_beg, "[self.jbLaunchdSyncButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") < jb_card_end &&
                  (strstr(jb_card_beg, "alpha = 0.5") == NULL || strstr(jb_card_beg, "alpha = 0.5") > jb_card_end),
                  "12.5 JPMainTabVC jbLaunchdSyncButton uses systemButton44 >=44pt with zero 0.5 flicker");

            /* workflow */
            CHECK(strstr(wf, "app/JPLaunchDaemonManager.m") != NULL,
                  "12.5 workflow build-jetpilot.yml compiles app/JPLaunchDaemonManager.m");
        }
        free(jsrc); free(jbh); free(jbm); free(dm); free(slc); free(mt); free(wf);
        printf("  [12.5] source static anchors across all controlled files OK (r1 write-before-stop + kickstart -k + diag CLI)\n");
    }

    printf("[12] task-20270101-01 JB LaunchDaemon companion + SLC skip logs OK\n");
}

/* ---- 12.6 jp_launchd_self_guard white-box behavior mocks & tests ---- */
static int g_sg_dirty_calls = 0;
static int g_sg_dirty_before = -1;
static int g_sg_dirty_after = -1;
static int g_sg_dirty_rc = 0;

static int32_t g_sg_band = 10;
static int g_sg_read_band_rc = 0;
static int g_sg_set_prio_calls = 0;
static int g_sg_set_prio_rc = 0;
static int32_t g_sg_last_set_band = -1;

static memorystatus_memlimit_properties_t g_sg_ml;
static int g_sg_get_ml_rc = 0;
static int g_sg_set_ml_calls = 0;
static int g_sg_set_ml_rc = 0;
static memorystatus_memlimit_properties_t g_sg_last_set_ml;

static void sg_mock_reset(void) {
    g_sg_dirty_calls = 0;
    g_sg_dirty_before = -1;
    g_sg_dirty_after = -1;
    g_sg_dirty_rc = 0;
    g_sg_band = 10;
    g_sg_read_band_rc = 0;
    g_sg_set_prio_calls = 0;
    g_sg_set_prio_rc = 0;
    g_sg_last_set_band = -1;
    memset(&g_sg_ml, 0, sizeof(g_sg_ml));
    g_sg_get_ml_rc = 0;
    g_sg_set_ml_calls = 0;
    g_sg_set_ml_rc = 0;
    memset(&g_sg_last_set_ml, 0, sizeof(g_sg_last_set_ml));
}

static int sg_mock_dirty_apply(int *dirty_before_out, int *dirty_after_out) {
    g_sg_dirty_calls++;
    if (dirty_before_out) *dirty_before_out = g_sg_dirty_before;
    if (dirty_after_out) *dirty_after_out = g_sg_dirty_after;
    return g_sg_dirty_rc;
}

static int sg_mock_read_band(int32_t *band_out) {
    if (g_sg_read_band_rc != 0) return g_sg_read_band_rc;
    if (band_out) *band_out = g_sg_band;
    return 0;
}

static int sg_mock_set_priority(int32_t band) {
    g_sg_set_prio_calls++;
    g_sg_last_set_band = band;
    if (g_sg_set_prio_rc != 0) return g_sg_set_prio_rc;
    g_sg_band = band;
    return 0;
}

static int sg_mock_get_memlimit(memorystatus_memlimit_properties_t *out) {
    if (g_sg_get_ml_rc != 0) return g_sg_get_ml_rc;
    if (out) *out = g_sg_ml;
    return 0;
}

static int sg_mock_set_memlimit(const memorystatus_memlimit_properties_t *in) {
    g_sg_set_ml_calls++;
    if (in) g_sg_last_set_ml = *in;
    if (g_sg_set_ml_rc != 0) return g_sg_set_ml_rc;
    if (in) g_sg_ml = *in;
    return 0;
}

static void test_task_20270102_02_launchd_self_guard(void) {
    printf("[12.6] Testing launchd=1 self-guard (dirty + prio + memlimit + drift throttle)...\n");

    jp_test_hook_self_dirty_apply  = sg_mock_dirty_apply;
    jp_test_hook_self_read_band    = sg_mock_read_band;
    jp_test_hook_self_set_priority = sg_mock_set_priority;
    jp_test_hook_self_get_memlimit = sg_mock_get_memlimit;
    jp_test_hook_self_set_memlimit = sg_mock_set_memlimit;
    unsetenv("JP_SELF_GUARD");

    /* (a) launchd=0: zero action, zero logs, g_set_fail_total untouched */
    {
        sg_mock_reset();
        test_logs_reset();
        g_set_fail_total = 0;
        g_launchd_mode = 0;
        g_sg_band = 10;
        g_sg_ml.memlimit_active = 6;
        g_sg_ml.memlimit_active_attr = 0x1;
        g_sg_ml.memlimit_inactive = 6;
        g_sg_ml.memlimit_inactive_attr = 0x1;

        jp_launchd_self_guard_init();
        CHECK(g_sg_dirty_calls == 0 && g_sg_set_prio_calls == 0 && g_sg_set_ml_calls == 0 &&
              test_logs_count_substr("SELF_JETSAM") == 0 && g_set_fail_total == 0,
              "12.6(a) launchd=0 performs zero writes, zero SELF_JETSAM logs, zero fail counters");
    }

    /* (b) launchd=1: normal raise to 90 + dirty + memlimit floor 32MB preserving attrs */
    {
        sg_mock_reset();
        test_logs_reset();
        g_launchd_mode = 1;
        g_sg_band = 10;
        g_sg_dirty_before = 0x3;
        g_sg_dirty_after = 0x5;
        g_sg_dirty_rc = 0;
        g_sg_ml.memlimit_active = 6;
        g_sg_ml.memlimit_active_attr = 0x1;
        g_sg_ml.memlimit_inactive = 6;
        g_sg_ml.memlimit_inactive_attr = 0x1;

        jp_launchd_self_guard_init();
        char log_line[1024] = {0};
        CHECK(g_sg_dirty_calls == 1 && g_sg_set_prio_calls == 1 && g_sg_last_set_band == 90 &&
              g_sg_set_ml_calls == 1 &&
              g_sg_last_set_ml.memlimit_active == 32 && g_sg_last_set_ml.memlimit_active_attr == 0x1 &&
              g_sg_last_set_ml.memlimit_inactive == 32 && g_sg_last_set_ml.memlimit_inactive_attr == 0x1,
              "12.6(b) launchd=1 raises prio->90, sets dirty, floors active/inactive->32 preserving attr 0x1");
        CHECK(test_logs_find_last("SELF_JETSAM launchd=1 prio=10->90 dirty=0x3->0x5 active=6/0x1->32/0x1 inactive=6/0x1->32/0x1 rc=0/0/0",
                                  log_line, sizeof(log_line)),
              "12.6(b) SELF_JETSAM log line matches exact expected fields");
    }

    /* (c) never lower band (>=90) & never lower existing large/unlimited memlimit */
    {
        sg_mock_reset();
        test_logs_reset();
        g_launchd_mode = 1;
        g_sg_band = 180;
        g_sg_dirty_before = -1;
        g_sg_dirty_after = -1;
        g_sg_dirty_rc = EINVAL;
        g_sg_ml.memlimit_active = -1;
        g_sg_ml.memlimit_active_attr = 0x0;
        g_sg_ml.memlimit_inactive = 64;
        g_sg_ml.memlimit_inactive_attr = 0x1;

        jp_launchd_self_guard_init();
        char log_line[1024] = {0};
        CHECK(g_sg_set_prio_calls == 0 && g_sg_set_ml_calls == 0 &&
              test_logs_find_last("prio=180->180", log_line, sizeof(log_line)),
              "12.6(c) prio=180, active=-1, inactive=64 -> zero SET_PRIORITY & zero SET_MEMLIMIT");
    }

    /* (d) only one side < 32 raises only the low side */
    {
        sg_mock_reset();
        test_logs_reset();
        g_launchd_mode = 1;
        g_sg_band = 0;
        g_sg_ml.memlimit_active = 64;
        g_sg_ml.memlimit_active_attr = 0x1;
        g_sg_ml.memlimit_inactive = 8;
        g_sg_ml.memlimit_inactive_attr = 0x0;

        jp_launchd_self_guard_init();
        CHECK(g_sg_set_prio_calls == 1 && g_sg_last_set_band == 90 &&
              g_sg_set_ml_calls == 1 &&
              g_sg_last_set_ml.memlimit_active == 64 && g_sg_last_set_ml.memlimit_active_attr == 0x1 &&
              g_sg_last_set_ml.memlimit_inactive == 32 && g_sg_last_set_ml.memlimit_inactive_attr == 0x0,
              "12.6(d) prio=0, active=64/0x1, inactive=8/0x0 -> raises only inactive to 32/0x0");
    }

    /* (e) JP_SELF_GUARD=0 escape hatch */
    {
        sg_mock_reset();
        test_logs_reset();
        g_launchd_mode = 1;
        g_sg_band = 10;
        g_sg_ml.memlimit_active = 6;
        g_sg_ml.memlimit_inactive = 6;
        setenv("JP_SELF_GUARD", "0", 1);

        jp_launchd_self_guard_init();
        char log_line[1024] = {0};
        CHECK(g_sg_dirty_calls == 0 && g_sg_set_prio_calls == 0 && g_sg_set_ml_calls == 0 &&
              test_logs_find_last("SELF_JETSAM launchd=1 disabled=env", log_line, sizeof(log_line)),
              "12.6(e) JP_SELF_GUARD=0 skips all writes and logs disabled=env");
        unsetenv("JP_SELF_GUARD");
    }

    /* (f) failure isolation + slow-scan drift reassert throttle + clock rollback + 3-fail latch */
    {
        sg_mock_reset();
        test_logs_reset();
        g_set_fail_total = 0;
        g_launchd_mode = 1;
        g_sg_band = 10;
        g_sg_set_prio_rc = EPERM;
        g_sg_ml.memlimit_active = 64;
        g_sg_ml.memlimit_inactive = 64;

        jp_launchd_self_guard_init();
        CHECK(g_sg_set_prio_calls == 1 && g_set_fail_total == 0,
              "12.6(f) EPERM on self SET_PRIORITY does not pollute g_set_fail_total");

        /* Drift throttle + clock rollback on success */
        g_sg_set_prio_calls = 0;
        g_sg_set_prio_rc = 0;
        CHECK(jp_launchd_self_guard_on_drift(10, 1000) == 1 && s_self_guard_reassert_cnt == 1,
              "12.6(f) drift cur=10 @ t=1000 triggers reassert #1");
        CHECK(jp_launchd_self_guard_on_drift(10, 1030) == 0 && s_self_guard_reassert_cnt == 1 && g_sg_set_prio_calls == 1,
              "12.6(f) drift cur=10 @ t=1030 throttled within 60s cooldown");
        CHECK(jp_launchd_self_guard_on_drift(10, 1060) == 1 && s_self_guard_reassert_cnt == 2 && g_sg_set_prio_calls == 2,
              "12.6(f) drift cur=10 @ t=1060 triggers reassert #2 after 60s");
        CHECK(jp_launchd_self_guard_on_drift(10, 1050) == 1 && s_self_guard_reassert_cnt == 3 && g_sg_set_prio_calls == 3,
              "12.6(f) drift cur=10 @ t=1050 (<1060 clock rollback) still triggers without deadlock");

        /* 3 consecutive EPERM failures -> latch on 3rd, 4th skips kernel call */
        test_logs_reset();
        g_sg_set_prio_calls = 0;
        g_sg_set_prio_rc = EPERM;
        CHECK(jp_launchd_self_guard_on_drift(10, 2000) == -1 && s_self_guard_drift_latched == 0,
              "12.6(f) drift fail #1 returns -1, not yet latched");
        CHECK(jp_launchd_self_guard_on_drift(10, 2060) == -1 && s_self_guard_drift_latched == 0,
              "12.6(f) drift fail #2 returns -1, not yet latched");
        CHECK(jp_launchd_self_guard_on_drift(10, 2120) == -1 && s_self_guard_drift_latched == 1,
              "12.6(f) drift fail #3 returns -1 and sets latched=1");
        char fail_line[1024] = {0};
        CHECK(test_logs_find_last("SELF_JETSAM reassert_fail", fail_line, sizeof(fail_line)) &&
              strstr(fail_line, "latched=1") != NULL,
              "12.6(f) drift fail #3 logs SELF_JETSAM reassert_fail ... latched=1");
        CHECK(jp_launchd_self_guard_on_drift(10, 2200) == 0 && g_sg_set_prio_calls == 3 && g_set_fail_total == 0,
              "12.6(f) drift attempt #4 after latch returns 0 with zero extra kernel calls");
    }

    /* Cleanup hooks & state */
    jp_test_hook_self_dirty_apply  = NULL;
    jp_test_hook_self_read_band    = NULL;
    jp_test_hook_self_set_priority = NULL;
    jp_test_hook_self_get_memlimit = NULL;
    jp_test_hook_self_set_memlimit = NULL;
    g_launchd_mode = 0;
    unsetenv("JP_SELF_GUARD");
    printf("  [12.6] launchd=1 self-guard white-box behavior tests (a)-(f) OK\n");
}

int main(void) {
    test_f1_config_stat_gate();
    test_f2_missing_config_preserve_and_logs();
    test_f3_locked_backoff();
    test_self_accounting_and_tsan();
    test_task_20261224_02_regressions();
    test_layer2_prot_exit_health_and_start();
    test_layer3_applog_rotation_and_app_anchors();
    test_task_20261225_poke_and_loaders();
    test_task_20261225_pulse_gate_and_late();
    test_task_20261225_app_static_anchors();
    test_task_20261229_stability_pack();
    test_task_20270101_jb_launchd_and_slc();
    test_task_20270102_02_launchd_self_guard();

    unlink(CONFIG_PATH);
    unlink(FLAG_PATH);

    if (g_fail != 0) {
        printf("FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL v0.9.1 IDLE TESTS OK\n");
    return 0;
}
