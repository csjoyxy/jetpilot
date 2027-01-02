/* test_v094_build43.c — v0.9.4 / Build 43 regression & power-optimization suite.
 *
 * Covers:
 *   [1] P2: jp_slow_apply_cfg_rules() syncs plist[i].cur immediately on RAISE / LOWER success
 *       and preserves old cur when set_priority fails.
 *   [2] P1: CLOCK_MONOTONIC 60s/10s worker cutoffs (jp_timespec_diff_ms, pulse_elapsed_sec_from_ms,
 *       pulse_sample_slot_match) + source-slice anchors on pulse_worker_thread & pulse_ctrl_worker_thread.
 *   [3] APPMON 3-tier routing & lightweight wake resume: 8->4 (Tier 2), tracked protect 4->2 / 2->4
 *       (Tier 1 need_fast=1, need_bg=0), untracked protect 4->2 (Tier 2), slow_bgkill_only / FG / TERM
 *       (Tier 0), jp_appmon_lightweight_eligible() & jp_calc_resume_wait_ms(), plus TSan drain check.
 *   [4] below_target_this_bg: fp <= target closes 5s fast gate in pulse_next_wait_ms() without
 *       blocking slow-round pulse_check_candidate() re-evaluation, and resets on FOREGROUND.
 *   [5] pulse_fast_gate_try_direct() O(1) single-PID probe (0 get_list calls, 1 proc_pidpath per pid),
 *       fail-closed -1 fallbacks (ESRCH, pidpath fail, bid mismatch, pending unknown pid, mode/appmon off),
 *       and rst_ensure_app_procs() g_self.n_pidpath accounting.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define JP_TEST_LOG_SINK 1

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define main jp_daemon_main
#include "jetpilotd.c"
#undef main
#pragma GCC diagnostic pop

/* ---- Captured test log sink ---- */
#define TEST_LOG_MAX 128
static char g_test_logs[TEST_LOG_MAX][1024];
static int  g_test_log_count = 0;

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

/* ---- Controllable multi-PID Darwin/libproc mocks ---- */
#define MOCK_PROC_CAP 8
typedef struct {
    pid_t       pid;
    int32_t     priority;
    uint32_t    state;
    const char *path;
    uint64_t    fp_bytes;
    int         entry_errno;
    int         pidpath_ok;
} mock_proc_t;

static mock_proc_t g_mock_procs[MOCK_PROC_CAP];
static int         g_mock_nprocs = 0;
static int         g_mock_full_table_calls = 0;
static int         g_mock_single_calls = 0;
static int         g_mock_pidpath_calls = 0;
static int         g_mock_set_calls = 0;
static int         g_mock_set_rc = 0;

static void mock_clear_procs(void) {
    memset(g_mock_procs, 0, sizeof(g_mock_procs));
    g_mock_nprocs = 0;
}

static void mock_set_proc(pid_t pid, int32_t prio, uint32_t state,
                          const char *path, uint64_t fp_mb,
                          int entry_errno, int pidpath_ok) {
    for (int i = 0; i < g_mock_nprocs; i++) {
        if (g_mock_procs[i].pid == pid) {
            g_mock_procs[i].priority = prio;
            g_mock_procs[i].state = state;
            g_mock_procs[i].path = path;
            g_mock_procs[i].fp_bytes = fp_mb * 1024ULL * 1024ULL;
            g_mock_procs[i].entry_errno = entry_errno;
            g_mock_procs[i].pidpath_ok = pidpath_ok;
            return;
        }
    }
    if (g_mock_nprocs < MOCK_PROC_CAP) {
        mock_proc_t *mp = &g_mock_procs[g_mock_nprocs++];
        mp->pid = pid;
        mp->priority = prio;
        mp->state = state;
        mp->path = path;
        mp->fp_bytes = fp_mb * 1024ULL * 1024ULL;
        mp->entry_errno = entry_errno;
        mp->pidpath_ok = pidpath_ok;
    }
}

static mock_proc_t *mock_find_proc(pid_t pid) {
    for (int i = 0; i < g_mock_nprocs; i++) {
        if (g_mock_procs[i].pid == pid) return &g_mock_procs[i];
    }
    return NULL;
}

int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
    g_mock_pidpath_calls++;
    if (buffer && buffersize > 0) {
        ((char *)buffer)[0] = '\0';
        mock_proc_t *mp = mock_find_proc((pid_t)pid);
        if (mp && mp->pidpath_ok && mp->path) {
            int n = snprintf((char *)buffer, buffersize, "%s", mp->path);
            return (n > 0 && (uint32_t)n < buffersize) ? n : 0;
        }
    }
    errno = ESRCH;
    return 0;
}

int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize) {
    (void)pid; (void)flavor; (void)arg; (void)buffer; (void)buffersize;
    return 0;
}

int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer) {
    (void)flavor;
    if (buffer) {
        struct rusage_info_v4 *ri = (struct rusage_info_v4 *)buffer;
        memset(ri, 0, sizeof(*ri));
        mock_proc_t *mp = mock_find_proc((pid_t)pid);
        ri->ri_phys_footprint = mp ? mp->fp_bytes : (80ULL * 1024ULL * 1024ULL);
    }
    return 0;
}

int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)flags;
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST) {
        if (pid > 0 && buffer && buffersize == sizeof(memorystatus_priority_entry_t)) {
            g_mock_single_calls++;
            mock_proc_t *mp = mock_find_proc((pid_t)pid);
            if (!mp) {
                errno = ESRCH;
                return -1;
            }
            if (mp->entry_errno != 0) {
                errno = mp->entry_errno;
                return -1;
            }
            memorystatus_priority_entry_t *e = (memorystatus_priority_entry_t *)buffer;
            memset(e, 0, sizeof(*e));
            e->pid = mp->pid;
            e->priority = mp->priority;
            e->state = mp->state;
            return (int)sizeof(*e);
        }
        if (pid == 0) {
            int need = g_mock_nprocs * (int)sizeof(memorystatus_priority_entry_t);
            if (!buffer || buffersize == 0) {
                return need;
            }
            g_mock_full_table_calls++;
            memorystatus_priority_entry_t *out = (memorystatus_priority_entry_t *)buffer;
            int max_n = (int)(buffersize / sizeof(memorystatus_priority_entry_t));
            int n = (g_mock_nprocs < max_n) ? g_mock_nprocs : max_n;
            for (int i = 0; i < n; i++) {
                memset(&out[i], 0, sizeof(out[i]));
                out[i].pid = g_mock_procs[i].pid;
                out[i].priority = g_mock_procs[i].priority;
                out[i].state = g_mock_procs[i].state;
            }
            return n * (int)sizeof(memorystatus_priority_entry_t);
        }
        errno = EINVAL;
        return -1;
    }
    if (command == MEMORYSTATUS_CMD_SET_PRIORITY_PROPERTIES && buffer &&
        buffersize == sizeof(memorystatus_priority_properties_t)) {
        g_mock_set_calls++;
        if (g_mock_set_rc != 0) {
            errno = EPERM;
            return -1;
        }
        return 0;
    }
    errno = ENOSYS;
    return -1;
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

/* ---- Test assertions & file/cache helpers ---- */
static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_fail++; \
    } \
} while (0)

static void seed_bid_cache(const char *app_dir, const char *bid) {
    int slot = g_bid_cache_head;
    g_bid_cache_head = (g_bid_cache_head + 1) % MAX_BID_CACHE;
    strncpy(g_bid_cache[slot].app_dir, app_dir, sizeof(g_bid_cache[slot].app_dir) - 1);
    g_bid_cache[slot].app_dir[sizeof(g_bid_cache[slot].app_dir) - 1] = '\0';
    strncpy(g_bid_cache[slot].bid, bid, sizeof(g_bid_cache[slot].bid) - 1);
    g_bid_cache[slot].bid[sizeof(g_bid_cache[slot].bid) - 1] = '\0';
    g_bid_cache[slot].fail_time = 0;
    g_bid_cache[slot].valid = 1;
}

static char *read_repo_file(const char *relpath) {
    char alt[512];
    snprintf(alt, sizeof(alt), "../%s", relpath);
    FILE *f = fopen(relpath, "rb");
    if (!f) f = fopen(alt, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static int fn_slice(const char *src, const char *sig, const char **beg_out, const char **end_out) {
    const char *b = strstr(src, sig);
    if (!b) return 0;
    const char *brace = strchr(b, '{');
    if (!brace) return 0;
    int depth = 0;
    for (const char *p = brace; *p; p++) {
        if (*p == '{') depth++;
        else if (*p == '}') {
            depth--;
            if (depth == 0) {
                *beg_out = b;
                *end_out = p + 1;
                return 1;
            }
        }
    }
    return 0;
}

static int range_has(const char *beg, const char *end, const char *needle) {
    size_t nl = strlen(needle);
    if (nl == 0 || !beg || !end || end <= beg) return 0;
    for (const char *p = beg; p + nl <= end; p++) {
        if (memcmp(p, needle, nl) == 0) return 1;
    }
    return 0;
}

static void reset_env(void) {
    mkdir(CONFIG_DIR, 0755);
    unlink(CONFIG_PATH);
    unlink(PULSE_CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    unlink(RESTART_CONFIG_PATH);

    mock_clear_procs();
    g_mock_full_table_calls = 0;
    g_mock_single_calls = 0;
    g_mock_pidpath_calls = 0;
    g_mock_set_calls = 0;
    g_mock_set_rc = 0;

    memset(&g_self, 0, sizeof(g_self));
    memset(g_bid_cache, 0, sizeof(g_bid_cache));
    g_bid_cache_head = 0;

    memset(&s_config_stamp, 0, sizeof(s_config_stamp));
    g_config_missing = 0;
    g_config_ever_loaded = 1;
    g_config_stop_requested = 0;
    memset(g_protect, 0, sizeof(g_protect));
    memset(g_demote, 0, sizeof(g_demote));
    g_nprotect = 0;
    g_ndemote = 0;
    g_has_bid_rules = 0;

    g_napplied = 0;
    memset(g_applied, 0, sizeof(g_applied));

    pthread_mutex_lock(&s_pulse_mutex);
    g_npulse_rules = 0;
    g_npulse_app_states = 0;
    g_npulse_queue = 0;
    g_pulse_cfg_file_absent = 0;
    memset(g_pulse_rules, 0, sizeof(g_pulse_rules));
    memset(g_pulse_app_states, 0, sizeof(g_pulse_app_states));
    memset(g_pulse_queue, 0, sizeof(g_pulse_queue));
    g_pulse_global_today_count = 0;
    g_pulse_ctrl_global_today_count = 0;
    pulse_get_local_date_str(g_pulse_global_today_date, sizeof(g_pulse_global_today_date));
    pthread_mutex_unlock(&s_pulse_mutex);

    g_nbgkill_rules = 0;
    g_nbgkill_rule_states = 0;
    g_bgkill_master = 1;
    g_bgkill_bandgate = 1;
    g_bgkill_kill_frozen = 0;
    g_bgkill_cfg_file_absent = 1;
    memset(g_bgkill_rules, 0, sizeof(g_bgkill_rules));
    memset(g_bgkill_rule_states, 0, sizeof(g_bgkill_rule_states));

    g_nrestart_rules = 0;
    g_nrst_rule_states = 0;
    g_restart_cfg_file_absent = 1;
    memset(g_restart_rules, 0, sizeof(g_restart_rules));
    memset(g_rst_rule_states, 0, sizeof(g_rst_rule_states));

    appmon_reset_prev_states();
    pthread_mutex_lock(&s_appmon_mutex);
    s_appmon_head = 0;
    s_appmon_count = 0;
    g_appmon_active = 0;
    pthread_mutex_unlock(&s_appmon_mutex);

    g_fast_mode = FAST_MODE_PID1;
    s_napp_procs = -1;
    s_app_proc_epoch = 0;
    s_round_epoch = 1;
    test_logs_reset();
}

static void push_appmon_event(const char *bid, pid_t pid, uint32_t state, time_t mono) {
    pthread_mutex_lock(&s_appmon_mutex);
    if (s_appmon_count < APPMON_RING_CAP) {
        unsigned tail = (s_appmon_head + s_appmon_count) % APPMON_RING_CAP;
        memset(&s_appmon_ring[tail], 0, sizeof(s_appmon_ring[tail]));
        rst_str_copy(s_appmon_ring[tail].bid, sizeof(s_appmon_ring[tail].bid), bid);
        s_appmon_ring[tail].pid = pid;
        s_appmon_ring[tail].state = state;
        s_appmon_ring[tail].mono = mono;
        s_appmon_count++;
    }
    pthread_mutex_unlock(&s_appmon_mutex);
}

/* [1] P2: jp_slow_apply_cfg_rules() syncs plist[i].cur on RAISE / LOWER success */
static void test_p2_plist_cur_sync(void) {
    reset_env();

    const char *app_path = "/var/containers/Bundle/Application/1111/Prot.app/Prot";
    const char *bid = "com.test.p2";
    seed_bid_cache("/var/containers/Bundle/Application/1111/Prot.app", bid);

    g_nprotect = 1;
    g_has_bid_rules = 1;
    snprintf(g_protect[0].frag, sizeof(g_protect[0].frag), "bid:%s", bid);
    g_protect[0].target = BAND_PROTECT_DEFAULT; /* 90 */
    g_protect[0].is_bid = 1;

    static protected_entry_t plist[MAX_PROTECTED_LIST], dlist[MAX_PROTECTED_LIST];
    int protected_now = 0, nplist = 0, ndlist = 0, slow_actions = 0, skip = 0;

    /* RAISE success: 30 -> 90 updates plist[0].cur immediately */
    int32_t cur = 30;
    const char *bid_io = bid;
    jp_slow_apply_cfg_rules(1, 1001, &cur, 0, app_path, &bid_io,
                            applied_find(1001), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip);
    CHECK(nplist == 1 && plist[0].cur == 90 && cur == 90 && slow_actions == 1,
          "P2 RAISE success syncs plist[0].cur == 90");

    /* RAISE failure: keeps old cur=30 in plist */
    g_mock_set_rc = -1;
    nplist = 0; slow_actions = 0;
    int32_t cur_fail = 30;
    bid_io = bid;
    jp_slow_apply_cfg_rules(1, 1002, &cur_fail, 0, app_path, &bid_io,
                            applied_find(1002), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip);
    CHECK(nplist == 1 && plist[0].cur == 30 && cur_fail == 30 && slow_actions == 0,
          "P2 RAISE failure leaves plist[0].cur at 30");

    /* LOWER failure: rule lowered 90 -> 50, trusted prev=90, set fails -> keeps 90 */
    g_protect[0].target = 50;
    nplist = 0; slow_actions = 0;
    cur = 90;
    bid_io = bid;
    jp_slow_apply_cfg_rules(1, 1001, &cur, 0, app_path, &bid_io,
                            applied_find(1001), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip);
    CHECK(nplist == 1 && plist[0].cur == 90 && cur == 90 && slow_actions == 0,
          "P2 LOWER failure leaves plist[0].cur at 90");

    /* LOWER success: set succeeds -> plist[0].cur == 50 */
    g_mock_set_rc = 0;
    nplist = 0; slow_actions = 0;
    cur = 90;
    bid_io = bid;
    jp_slow_apply_cfg_rules(1, 1001, &cur, 0, app_path, &bid_io,
                            applied_find(1001), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip);
    CHECK(nplist == 1 && plist[0].cur == 50 && cur == 50 && slow_actions == 1,
          "P2 LOWER success syncs plist[0].cur == 50");

    printf("[1] P2 plist cur sync on RAISE/LOWER OK\n");
}

/* [2] P1: monotonic 60s/10s deadlines & slot matching + static source anchors */
static void test_p1_monotonic_deadlines(void) {
    struct timespec t0 = { 10, 500000000L };
    struct timespec t1 = { 12, 750000000L };
    struct timespec t2 = { 11, 200000000L };
    struct timespec t_sub = { 10, 500999999L };
    struct timespec t_back = { 5, 0L };

    CHECK(jp_timespec_diff_ms(&t0, &t1) == 2250, "diff_ms normal positive diff");
    CHECK(jp_timespec_diff_ms(&(struct timespec){10, 800000000L}, &t2) == 400,
          "diff_ms negative ns borrow");
    CHECK(jp_timespec_diff_ms(&t0, &t_sub) == 0, "diff_ms sub-ms truncates to 0");
    CHECK(jp_timespec_diff_ms(&t0, &t_back) == 0, "diff_ms rollback clamps to 0");
    CHECK(jp_timespec_diff_ms(NULL, &t1) == 0 && jp_timespec_diff_ms(&t0, NULL) == 0,
          "diff_ms NULL safety");

    CHECK(pulse_elapsed_sec_from_ms(0, 12) == 12, "elapsed_sec_from_ms 0ms uses fallback");
    CHECK(pulse_elapsed_sec_from_ms(-5, 0) == 1, "elapsed_sec_from_ms non-pos clamps fallback to 1");
    CHECK(pulse_elapsed_sec_from_ms(500, 1) == 1, "elapsed_sec_from_ms 500ms rounds to 1");
    CHECK(pulse_elapsed_sec_from_ms(1499, 1) == 1, "elapsed_sec_from_ms 1499ms -> 1");
    CHECK(pulse_elapsed_sec_from_ms(1500, 1) == 2, "elapsed_sec_from_ms 1500ms -> 2");
    CHECK(pulse_elapsed_sec_from_ms(60000, 59) == 60, "elapsed_sec_from_ms 60000ms -> 60");
    CHECK(pulse_elapsed_sec_from_ms(348000, 2) == 348, "elapsed_sec_from_ms 348s sleep jump -> 348");
    CHECK(pulse_elapsed_sec_from_ms(90000000LL, 1) == 86400, "elapsed_sec_from_ms clamps 86400");

    CHECK(!pulse_sample_slot_match(14, 15) &&
          pulse_sample_slot_match(15, 15) &&
          pulse_sample_slot_match(16, 15) &&
          pulse_sample_slot_match(17, 15) &&
          !pulse_sample_slot_match(18, 15),
          "slot_match target=15 window [15,17]");
    CHECK(!pulse_sample_slot_match(59, 60) &&
          pulse_sample_slot_match(60, 60) &&
          pulse_sample_slot_match(62, 60) &&
          !pulse_sample_slot_match(63, 60),
          "slot_match target=60 window [60,62]");
    CHECK(!pulse_sample_slot_match(348, 15) &&
          !pulse_sample_slot_match(348, 30) &&
          !pulse_sample_slot_match(348, 60),
          "slot_match rejects 348s post-sleep sample");

    /* Static source-slice anchors ensuring real_sec / post_sec cutoffs stay wired */
    char *jsrc = read_repo_file("src/jetpilotd.c");
    CHECK(jsrc != NULL, "read src/jetpilotd.c for P1 source anchors");
    if (jsrc) {
        const char *wb = NULL, *we = NULL;
        CHECK(fn_slice(jsrc, "static void *pulse_worker_thread(void *arg)", &wb, &we),
              "slice pulse_worker_thread");
        if (wb && we) {
            CHECK(range_has(wb, we, "if (sec == 60 || real_sec >= 60)"),
                  "pulse_worker_thread enforces real_sec >= 60 active cutoff");
            CHECK(range_has(wb, we, "if (real_sec >= 60) break;"),
                  "pulse_worker_thread enforces real_sec >= 60 post-restore cutoff");
            CHECK(range_has(wb, we, "if (post_sec >= 10) break;"),
                  "pulse_worker_thread enforces post_sec >= 10 survival cutoff");
        }
        const char *cb = NULL, *ce = NULL;
        CHECK(fn_slice(jsrc, "static void *pulse_ctrl_worker_thread(void *arg)", &cb, &ce),
              "slice pulse_ctrl_worker_thread");
        if (cb && ce) {
            CHECK(range_has(cb, ce, "pulse_elapsed_sec_from_ms("),
                  "pulse_ctrl_worker_thread computes monotonic real_sec");
            CHECK(range_has(cb, ce, "if (real_sec >= 60) break;"),
                  "pulse_ctrl_worker_thread enforces real_sec >= 60 cutoff");
        }
        free(jsrc);
    }

    printf("[2] P1 monotonic cutoffs & slot matching OK\n");
}

/* [3] APPMON 3-tier routing, lightweight resume, and TSan drain concurrency */
typedef struct {
    int count;
} tsan_appmon_arg_t;

static void *tsan_appmon_producer(void *arg) {
    tsan_appmon_arg_t *a = (tsan_appmon_arg_t *)arg;
    time_t base = mono_now();
    for (int i = 0; i < a->count; i++) {
        uint32_t st = (i % 2 == 0) ? JP_BKS_STATE_BG_SUSPENDED : JP_BKS_STATE_BG_RUNNING;
        push_appmon_event("com.prot.app", 2001, st, base + i);
        struct timespec req = { 0, 100000L };
        nanosleep(&req, NULL);
    }
    return NULL;
}

static void test_appmon_3tier_and_resume(void) {
    reset_env();
    g_appmon_active = 1;
    time_t mono = mono_now();

    /* Protect rules: com.prot.app (will be tracked) & com.prot.untracked (never tracked) */
    g_nprotect = 2;
    g_has_bid_rules = 1;
    snprintf(g_protect[0].frag, sizeof(g_protect[0].frag), "bid:com.prot.app");
    g_protect[0].target = 90;
    g_protect[0].is_bid = 1;
    snprintf(g_protect[1].frag, sizeof(g_protect[1].frag), "bid:com.prot.untracked");
    g_protect[1].target = 90;
    g_protect[1].is_bid = 1;

    /* Pulse rule without protect/demote */
    g_npulse_rules = 1;
    rst_str_copy(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.pulse.app");
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 300;
    g_pulse_rules[0].n_min = 15;
    g_pulse_rules[0].daymax = 5;
    g_pulse_rules[0].delay_s = 5;

    /* Slow-only bgkill rule */
    g_bgkill_cfg_file_absent = 0;
    g_bgkill_master = 1;
    g_nbgkill_rules = 1;
    rst_str_copy(g_bgkill_rules[0].bid, sizeof(g_bgkill_rules[0].bid), "com.bgk.app");
    g_bgkill_rules[0].enabled = 1;
    g_bgkill_rules[0].min = 10;
    g_bgkill_rules[0].max = 3;

    int need_bg = 0, need_fast = 0;

    /* Tracked protect app: 8 (Tier 0) -> 4 (Tier 2) -> tracked -> 2 (Tier 1) -> 4 (Tier 1) */
    push_appmon_event("com.prot.app", 2001, JP_BKS_STATE_FOREGROUND, mono);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 0,
          "FG event is Tier 0 (0/0)");

    push_appmon_event("com.prot.app", 2001, JP_BKS_STATE_BG_RUNNING, mono + 1);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 1 && need_fast == 0,
          "protect app 8->4 triggers Tier 2 slow scan (need_bg=1, need_fast=0)");

    applied_set_ex(2001, 90, 30);
    applied_fill_identity(applied_find(2001),
                          "/var/containers/Bundle/Application/P1/Prot.app/Prot",
                          "bid:com.prot.app", 90, 0, "com.prot.app");

    push_appmon_event("com.prot.app", 2001, JP_BKS_STATE_BG_SUSPENDED, mono + 2);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 1,
          "tracked protect app 4->2 routes to Tier 1 fast_round only (need_bg=0, need_fast=1)");

    push_appmon_event("com.prot.app", 2001, JP_BKS_STATE_BG_RUNNING, mono + 3);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 1,
          "tracked protect app 2->4 routes to Tier 1 fast_round only (need_bg=0, need_fast=1)");

    /* Untracked protect app: 8->4 then 4->2 still Tier 2 so it isn't missed before slow scan */
    push_appmon_event("com.prot.untracked", 2002, JP_BKS_STATE_BG_RUNNING, mono + 4);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 1,
          "untracked protect app ->4 triggers Tier 2");
    push_appmon_event("com.prot.untracked", 2002, JP_BKS_STATE_BG_SUSPENDED, mono + 5);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 1 && need_fast == 0,
          "untracked protect app 4->2 keeps Tier 2 slow scan until tracked");

    /* Pulse-only app: untracked 8->4 is Tier 2; tracked 8->4 & 4->2 route to Tier 1 in FAST_MODE_PID1 */
    push_appmon_event("com.pulse.app", 2099, JP_BKS_STATE_BG_RUNNING, mono + 6);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 1 && need_fast == 0,
          "untracked pulse app ->4 is Tier 2");
    push_appmon_event("com.pulse.app", 2003, JP_BKS_STATE_FOREGROUND, mono + 6);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 0,
          "pulse app FG is Tier 0");
    push_appmon_event("com.pulse.app", 2003, JP_BKS_STATE_BG_RUNNING, mono + 7);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 1,
          "tracked pulse app 8->4 routes to Tier 1 in FAST_MODE_PID1");
    push_appmon_event("com.pulse.app", 2003, JP_BKS_STATE_BG_SUSPENDED, mono + 8);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 1,
          "pulse app 4->2 is Tier 1");

    /* Slow bgkill-only & TERMINATED -> Tier 0 */
    push_appmon_event("com.bgk.app", 2004, JP_BKS_STATE_BG_RUNNING, mono + 9);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 0,
          "slow_bgkill_only BG is Tier 0");
    push_appmon_event("com.prot.app", 2001, JP_BKS_STATE_TERMINATED, mono + 10);
    CHECK(appmon_drain_events_ex(&need_bg, &need_fast) == 1 && need_bg == 0 && need_fast == 0,
          "TERMINATED is Tier 0");

    /* Lightweight eligibility helper matrix */
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 0, 0, 0, 0, 20000, 10000) == 1,
          "lightweight eligible when pure idle APPMON wake before timer due");
    CHECK(jp_appmon_lightweight_eligible(1, 1, 0, 0, 0, 0, 0, 20000, 10000) == 0,
          "slow_round_now disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 0, 0, 0, 0, 0, 0, 20000, 10000) == 0,
          "!prev_appmon_woke disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 1, 0, 0, 0, 0, 20000, 10000) == 0,
          "prev_lock_woke disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 1, 0, 0, 0, 20000, 10000) == 0,
          "appmon_need_fast disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 0, 1, 0, 0, 20000, 10000) == 0,
          "config_changed disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 0, 0, 1, 0, 20000, 10000) == 0,
          "diag_changed disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 0, 0, 0, 1, 20000, 10000) == 0,
          "handle_bands_req disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 0, 0, 0, 0, 20000, 20000) == 0,
          "now_ms >= next_timer_due_ms disables lightweight");
    CHECK(jp_appmon_lightweight_eligible(0, 1, 0, 0, 0, 0, 0, 0, 10000) == 0,
          "next_timer_due_ms==0 disables lightweight");

    /* Wait resume calculation */
    CHECK(jp_calc_resume_wait_ms(50000, 35000, 180000, JP_WAIT_REASON_NORMAL, JP_WAIT_REASON_NORMAL) == 15000,
          "resume wait preserves remaining normal timer");
    CHECK(jp_calc_resume_wait_ms(100000, 10000, 5000, JP_WAIT_REASON_NORMAL, JP_WAIT_REASON_GATE_5S) == 5000,
          "resume wait clamps shorter when gate opens");
    CHECK(jp_calc_resume_wait_ms(10000, 12000, 60000, JP_WAIT_REASON_NORMAL, JP_WAIT_REASON_NORMAL) == 1,
          "resume wait floors overdue timer at 1ms");
    CHECK(jp_calc_resume_wait_ms(50000, 49000, 60000, JP_WAIT_REASON_GATE_5S, JP_WAIT_REASON_NORMAL) == 60000,
          "resume wait refreshes to full backoff when pulse gate closes");

    /* TSan verification: concurrent ring producer + appmon_drain_events_ex consumer */
    pthread_t prod;
    tsan_appmon_arg_t arg = { .count = 40 };
    CHECK(pthread_create(&prod, NULL, tsan_appmon_producer, &arg) == 0, "spawn appmon producer");
    int total_drained = 0;
    for (int spin = 0; spin < 200 && total_drained < 40; spin++) {
        int nb = 0, nf = 0;
        total_drained += appmon_drain_events_ex(&nb, &nf);
        int open = 0, reason = 0;
        (void)pulse_next_wait_ms(mono_now(), 60, &open, &reason);
        struct timespec req = { 0, 500000L };
        nanosleep(&req, NULL);
    }
    pthread_join(prod, NULL);
    int nb_rem = 0, nf_rem = 0;
    total_drained += appmon_drain_events_ex(&nb_rem, &nf_rem);
    CHECK(total_drained == 40, "TSan appmon concurrent push/drain processed all 40 events");

    printf("[3] APPMON 3-tier routing & lightweight wake resume OK\n");
}

/* [4] below_target_this_bg closes 5s gate without blocking slow-round pulse_check_candidate */
static void test_below_target_gate_close(void) {
    reset_env();
    g_appmon_active = 1;
    time_t mono = 20000;
    const char *wx_dir  = "/var/containers/Bundle/Application/AAAA/WeChat.app";
    const char *wx_path = "/var/containers/Bundle/Application/AAAA/WeChat.app/WeChat";
    const char *wx_bid  = "com.tencent.xin";
    seed_bid_cache(wx_dir, wx_bid);

    g_npulse_rules = 1;
    rst_str_copy(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), wx_bid);
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 400;
    g_pulse_rules[0].delay_s = 5;
    g_pulse_rules[0].n_min = 15;
    g_pulse_rules[0].daymax = 6;

    g_npulse_app_states = 1;
    pulse_app_state_t *st = &g_pulse_app_states[0];
    rst_str_copy(st->bid, sizeof(st->bid), wx_bid);
    st->tracked_pid = 3001;
    st->in_bg = 1;
    st->bg_start_mono = mono - 10;
    st->last_fg_seen_mono = mono - 10;
    st->first_bg_seen_mono = mono - 10;
    pulse_get_local_date_str(st->day_date, sizeof(st->day_date));

    /* Below target (300 <= 400) sets below_target_this_bg and closes 5s gate */
    mock_set_proc(3001, 30, 0, wx_path, 300, 0, 1);
    uint64_t fp_out = 0;
    int skip_ctrl = 0;
    int cand = pulse_check_candidate(&g_pulse_rules[0], st, 3001, 30, wx_path, mono, &fp_out, &skip_ctrl);
    CHECK(cand == 0 && fp_out == 300 && st->below_target_this_bg == 1,
          "fp<=target sets below_target_this_bg=1 and skips candidate");

    int open = 1, reason = -1;
    int wms = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 0 && reason == JP_WAIT_REASON_NORMAL && wms == 60000,
          "below_target_this_bg closes 5s fast gate");

    /* Re-checking inside window (slow round or probe) clears below_target_this_bg once fp exceeds target */
    mock_set_proc(3001, 30, 0, wx_path, 500, 0, 1);
    cand = pulse_check_candidate(&g_pulse_rules[0], st, 3001, 30, wx_path, mono + 5, &fp_out, &skip_ctrl);
    CHECK(cand == 1 && fp_out == 500 && st->below_target_this_bg == 0,
          "fp>target clears below_target_this_bg and admits candidate");

    /* APPMON FOREGROUND resets below_target_this_bg; subsequent BG reopens gate */
    st->below_target_this_bg = 1;
    push_appmon_event(wx_bid, 3001, JP_BKS_STATE_FOREGROUND, mono + 70);
    int nb = 0, nf = 0;
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && st->below_target_this_bg == 0,
          "APPMON FOREGROUND clears below_target_this_bg");

    push_appmon_event(wx_bid, 3001, JP_BKS_STATE_BG_RUNNING, mono + 80);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && st->below_target_this_bg == 0,
          "APPMON BG after FG keeps below_target_this_bg=0");
    st->in_bg = 1;
    st->bg_start_mono = mono + 80;
    wms = pulse_next_wait_ms(mono + 82, 60, &open, &reason);
    CHECK(open == 1 && wms <= 5000, "re-entering BG reopens 5s fast gate cleanly");

    printf("[4] below_target_this_bg gate closing & slow-round recovery OK\n");
}

/* [5] pulse_fast_gate_try_direct() O(1) path + fail-closed fallback + n_pidpath */
static void test_o1_gate_and_n_pidpath(void) {
    reset_env();
    g_fast_mode = FAST_MODE_PID1;
    g_appmon_active = 1;
    time_t now_mono = mono_now();

    const char *wx_dir  = "/var/containers/Bundle/Application/AAAA/WeChat.app";
    const char *wx_path = "/var/containers/Bundle/Application/AAAA/WeChat.app/WeChat";
    const char *wx_bid  = "com.tencent.xin";
    const char *ot_dir  = "/var/containers/Bundle/Application/BBBB/Other.app";
    const char *ot_path = "/var/containers/Bundle/Application/BBBB/Other.app/Other";
    const char *ot_bid  = "com.other.app";
    seed_bid_cache(wx_dir, wx_bid);
    seed_bid_cache(ot_dir, ot_bid);

    time_t bg_ts = (now_mono > 10) ? (now_mono - 10) : ((now_mono > 1) ? (now_mono - 1) : 1);
    g_npulse_rules = 1;
    rst_str_copy(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), wx_bid);
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 400;
    g_pulse_rules[0].delay_s = (now_mono > 10) ? 5 : 0;
    g_pulse_rules[0].n_min = 15;
    g_pulse_rules[0].daymax = 6;

    g_npulse_app_states = 1;
    pulse_app_state_t *st = &g_pulse_app_states[0];
    rst_str_copy(st->bid, sizeof(st->bid), wx_bid);
    st->tracked_pid = 4001;
    st->in_bg = 1;
    st->bg_start_mono = bg_ts;
    st->last_fg_seen_mono = bg_ts;
    st->first_bg_seen_mono = bg_ts;
    pulse_get_local_date_str(st->day_date, sizeof(st->day_date));

    /* Happy path: 1 probed PID -> O(1) succeeds with 0 get_list() calls & n_pidpath==1 */
    mock_set_proc(4001, 30, 0, wx_path, 300, 0, 1);
    g_mock_full_table_calls = 0;
    g_mock_single_calls = 0;
    g_self.n_pidpath = 0;

    int rc = pulse_fast_gate_try_direct();
    CHECK(rc == 0, "O(1) pulse_fast_gate_try_direct succeeds");
    CHECK(g_mock_full_table_calls == 0 && g_mock_single_calls >= 1,
          "O(1) path skips full-table get_list() and probes single pid");
    CHECK(g_self.n_pidpath == 1,
          "O(1) path counts exactly 1 n_pidpath and pulse_round reuses mini_procs");
    CHECK(st->below_target_this_bg == 1,
          "pulse_round ran inside O(1) direct probe and updated state");

    /* Fail-closed (a): ESRCH on tracked pid */
    mock_set_proc(4001, 30, 0, wx_path, 300, ESRCH, 1);
    CHECK(pulse_fast_gate_try_direct() == -1 && g_mock_full_table_calls == 0,
          "ESRCH triggers -1 fail-closed fallback");

    /* Fail-closed (b): proc_pidpath fails */
    mock_set_proc(4001, 30, 0, wx_path, 300, 0, 0);
    CHECK(pulse_fast_gate_try_direct() == -1 && g_mock_full_table_calls == 0,
          "proc_pidpath failure triggers -1 fail-closed fallback");

    /* Fail-closed (c): PID reuse (path belongs to com.other.app) */
    mock_set_proc(4001, 30, 0, ot_path, 300, 0, 1);
    CHECK(pulse_fast_gate_try_direct() == -1 && g_mock_full_table_calls == 0,
          "PID reuse bid mismatch triggers -1 fail-closed fallback");

    /* Fail-closed (d): unknown PID pending in APPMON */
    mock_set_proc(4001, 30, 0, wx_path, 300, 0, 1);
    st->tracked_pid = 0;
    st->appmon_bg_pending_mono = now_mono;
    CHECK(pulse_fast_gate_try_direct() == -1 && g_mock_full_table_calls == 0,
          "unknown PID pending triggers -1 fail-closed fallback");
    st->tracked_pid = 4001;
    st->appmon_bg_pending_mono = 0;

    /* Fail-closed (e): mode != FAST_MODE_PID1 or !g_appmon_active */
    g_fast_mode = FAST_MODE_LISTSCAN;
    CHECK(pulse_fast_gate_try_direct() == -1, "FAST_MODE_LISTSCAN returns -1");
    g_fast_mode = FAST_MODE_PID1;
    g_appmon_active = 0;
    CHECK(pulse_fast_gate_try_direct() == -1, "!g_appmon_active returns -1");

    /* rst_ensure_app_procs() increments g_self.n_pidpath once per list entry */
    mock_set_proc(4002, 30, 0, ot_path, 120, 0, 1);
    memorystatus_priority_entry_t list[2];
    memset(list, 0, sizeof(list));
    list[0].pid = 4001; list[0].priority = 30;
    list[1].pid = 4002; list[1].priority = 30;

    s_napp_procs = -1;
    s_round_epoch++;
    g_self.n_pidpath = 0;
    rst_ensure_app_procs(list, 2);
    CHECK(g_self.n_pidpath == 2 && s_napp_procs == 2,
          "rst_ensure_app_procs increments g_self.n_pidpath for every proc_pidpath call");

    printf("[5] pulse_fast_gate_try_direct O(1) + fail-closed + n_pidpath OK\n");
}

int main(void) {
    test_p2_plist_cur_sync();
    test_p1_monotonic_deadlines();
    test_appmon_3tier_and_resume();
    test_below_target_gate_close();
    test_o1_gate_and_n_pidpath();

    unlink(CONFIG_PATH);
    unlink(PULSE_CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    unlink(RESTART_CONFIG_PATH);
    rmdir(CONFIG_DIR);

    if (g_fail != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL V0.9.4 BUILD 43 TESTS OK\n");
    return 0;
}
