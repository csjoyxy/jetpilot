/* test_v095_changes.c — v0.9.5 / Build 44-45 white-box regression & concurrency suite.
 *
 * Covers:
 *   [1] Item 1 + Build 45 P2-2: jp_pulse_post_restore_should_yield() & jp_pulse_ctrl_should_yield()
 *       truth tables, atomic g_pulse_queue_nonempty sync (TSan concurrent producer/reader),
 *       and pulse_worker_thread / pulse_ctrl_worker_thread source-slice anchors.
 *   [2] Item 2:
 *       (2a) pulse_next_wait_ms() direct rem_ms sleep when g_appmon_active==1 vs <=5s when 0;
 *       (2b) jp_lock_change_needs_slow() 30s throttle;
 *       (2c) appmon_can_fast_only_bg_enter() + appmon_drain_events_ex() matrix for tracked
 *            pure-pulse / protect mainonly=1 / slow-bgkill / untracked / multi-proc / demote /
 *            restart / non-bid / FAST_MODE_LISTSCAN.
 *   [3] Item 3a: jp_restart_sm_wait_ms() for IDLE / WAIT_PID / WAIT_SETTLE.
 *   [4] Optional B + Build 45 P1-1/P1-2: bgkill per-rule nofreeze=0|1 parsing (4-5 tokens,
 *       validation), cmd 18 apply on confirmed 8->4 APPMON & bgkill_round(), prewarm skip,
 *       frozen-process skip (band=75 FROZEN), true-foreground-only mark_fg (ignoring 90/120
 *       system elevation), 30s same-PID cooldown, zero redundant syscalls in steady bg,
 *       fg->bg re-assert after cooldown, PID-scoped APPMON TERMINATED cleanup, restore flags=1
 *       on opt-off/rule-off/delete/master-off/cfg-absent/shutdown, and PID-reuse negative checks.
 *   [5] App & daemon source anchors for noFreeze UI (P1-3 disabled-rule badge hiding),
 *       --probe-freeze, and shutdown restore.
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
#include <utime.h>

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
#define TEST_LOG_MAX 256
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

static int test_logs_count_substr(const char *sub) {
    int n = 0;
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (strstr(g_test_logs[i], sub)) n++;
    }
    pthread_mutex_unlock(&s_log_mutex);
    return n;
}

/* ---- Controllable multi-PID Darwin/libproc & cmd 18 mocks ---- */
#define MOCK_PROC_CAP 8
typedef struct {
    pid_t       pid;
    int32_t     priority;
    uint32_t    state;
    const char *path;
    uint64_t    fp_bytes;
    uint64_t    start_sec;
    uint64_t    start_usec;
    uint64_t    uniqueid;
    int         pidpath_ok;
    int         bsdinfo_ok;
} mock_proc_t;

typedef struct {
    pid_t    pid;
    uint32_t flags;
} mock_freeze_call_t;

#define MOCK_FREEZE_LOG_CAP 64
static mock_proc_t        g_mock_procs[MOCK_PROC_CAP];
static int                g_mock_nprocs = 0;
static mock_freeze_call_t g_mock_freeze_calls[MOCK_FREEZE_LOG_CAP];
static int                g_mock_nfreeze_calls = 0;
static int                g_mock_freeze_rc = 0;
static int                g_mock_freeze_errno = 0;
static int                g_mock_setprio_rc = 0;
static int                g_mock_setprio_errno = 0;
static int                g_mock_memlimit_enabled = 0;
static int                g_mock_memlimit_get_rc = 0;
static int                g_mock_memlimit_get_errno = 0;
static int                g_mock_memlimit_get_set_errno = 1;
static int                g_mock_memlimit_get_calls = 0;
static int                g_mock_memlimit_set_rc = 0;
static int                g_mock_memlimit_set_errno = 0;
static int                g_mock_memlimit_set_set_errno = 1;
static int                g_mock_memlimit_set_calls = 0;
static memorystatus_memlimit_properties_t g_mock_memlimit_props = {0};

static void mock_clear_procs(void) {
    memset(g_mock_procs, 0, sizeof(g_mock_procs));
    g_mock_nprocs = 0;
}

static void mock_clear_freeze_calls(void) {
    memset(g_mock_freeze_calls, 0, sizeof(g_mock_freeze_calls));
    g_mock_nfreeze_calls = 0;
    g_mock_freeze_rc = 0;
    g_mock_freeze_errno = 0;
}

static void mock_set_proc(pid_t pid, int32_t prio, uint32_t state,
                          const char *path, uint64_t fp_mb,
                          uint64_t start_sec, uint64_t start_usec, uint64_t uniqueid) {
    for (int i = 0; i < g_mock_nprocs; i++) {
        if (g_mock_procs[i].pid == pid) {
            g_mock_procs[i].priority = prio;
            g_mock_procs[i].state = state;
            g_mock_procs[i].path = path;
            g_mock_procs[i].fp_bytes = fp_mb * 1024ULL * 1024ULL;
            g_mock_procs[i].start_sec = start_sec;
            g_mock_procs[i].start_usec = start_usec;
            g_mock_procs[i].uniqueid = uniqueid;
            g_mock_procs[i].pidpath_ok = (path != NULL);
            g_mock_procs[i].bsdinfo_ok = 1;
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
        mp->start_sec = start_sec;
        mp->start_usec = start_usec;
        mp->uniqueid = uniqueid;
        mp->pidpath_ok = (path != NULL);
        mp->bsdinfo_ok = 1;
    }
}

static mock_proc_t *mock_find_proc(pid_t pid) {
    for (int i = 0; i < g_mock_nprocs; i++) {
        if (g_mock_procs[i].pid == pid) return &g_mock_procs[i];
    }
    return NULL;
}

int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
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
    (void)arg;
    mock_proc_t *mp = mock_find_proc((pid_t)pid);
    if (!mp || !mp->bsdinfo_ok || !buffer) {
        errno = ESRCH;
        return 0;
    }
    if (flavor == PROC_PIDTBSDINFO && buffersize >= (int)sizeof(struct proc_bsdinfo)) {
        struct proc_bsdinfo *bi = (struct proc_bsdinfo *)buffer;
        memset(bi, 0, sizeof(*bi));
        bi->pbi_pid = (uint32_t)mp->pid;
        bi->pbi_start_tvsec = mp->start_sec;
        bi->pbi_start_tvusec = mp->start_usec;
        return (int)sizeof(*bi);
    }
    if (flavor == PROC_PIDUNIQIDENTIFIERINFO &&
        buffersize >= (int)sizeof(struct proc_uniqidentifierinfo)) {
        struct proc_uniqidentifierinfo *ui = (struct proc_uniqidentifierinfo *)buffer;
        memset(ui, 0, sizeof(*ui));
        ui->p_uniqueid = mp->uniqueid;
        return (int)sizeof(*ui);
    }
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
    if (command == MEMORYSTATUS_CMD_SET_PROCESS_IS_FREEZABLE) {
        if (g_mock_nfreeze_calls < MOCK_FREEZE_LOG_CAP) {
            g_mock_freeze_calls[g_mock_nfreeze_calls].pid = (pid_t)pid;
            g_mock_freeze_calls[g_mock_nfreeze_calls].flags = flags;
            g_mock_nfreeze_calls++;
        }
        if (g_mock_freeze_rc != 0) {
            errno = g_mock_freeze_errno ? g_mock_freeze_errno : EPERM;
            return -1;
        }
        return 0;
    }
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST) {
        if (pid > 0 && buffer && buffersize == sizeof(memorystatus_priority_entry_t)) {
            mock_proc_t *mp = mock_find_proc((pid_t)pid);
            if (!mp) { errno = ESRCH; return -1; }
            memorystatus_priority_entry_t *e = (memorystatus_priority_entry_t *)buffer;
            memset(e, 0, sizeof(*e));
            e->pid = mp->pid;
            e->priority = mp->priority;
            e->state = mp->state;
            return (int)sizeof(*e);
        }
        if (pid == 0) {
            int need = g_mock_nprocs * (int)sizeof(memorystatus_priority_entry_t);
            if (!buffer || buffersize == 0) return need;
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
    if (command == MEMORYSTATUS_CMD_SET_PRIORITY_PROPERTIES) {
        if (g_mock_setprio_rc != 0) {
            errno = g_mock_setprio_errno ? g_mock_setprio_errno : EPERM;
            return g_mock_setprio_rc;
        }
        return 0;
    }
    if (g_mock_memlimit_enabled && command == MEMORYSTATUS_CMD_GET_MEMLIMIT_PROPERTIES) {
        g_mock_memlimit_get_calls++;
        if (g_mock_memlimit_get_rc != 0) {
            if (g_mock_memlimit_get_set_errno) {
                errno = g_mock_memlimit_get_errno;
            }
            return g_mock_memlimit_get_rc;
        }
        if (buffer && buffersize >= sizeof(memorystatus_memlimit_properties_t)) {
            memcpy(buffer, &g_mock_memlimit_props, sizeof(memorystatus_memlimit_properties_t));
        }
        return 0;
    }
    if (g_mock_memlimit_enabled && command == MEMORYSTATUS_CMD_SET_MEMLIMIT_PROPERTIES) {
        g_mock_memlimit_set_calls++;
        if (g_mock_memlimit_set_rc != 0) {
            if (g_mock_memlimit_set_set_errno) {
                errno = g_mock_memlimit_set_errno;
            }
            return g_mock_memlimit_set_rc;
        }
        if (buffer && buffersize >= sizeof(memorystatus_memlimit_properties_t)) {
            memcpy(&g_mock_memlimit_props, buffer, sizeof(memorystatus_memlimit_properties_t));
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

/* ---- Test assertions & helpers ---- */
static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); \
        g_fail++; \
    } \
} while (0)

static void seed_bid_cache(const char *app_dir, const char *bid) {
    int idx = g_bid_cache_head % MAX_BID_CACHE;
    g_bid_cache_head++;
    snprintf(g_bid_cache[idx].app_dir, sizeof(g_bid_cache[idx].app_dir), "%s", app_dir);
    snprintf(g_bid_cache[idx].bid, sizeof(g_bid_cache[idx].bid), "%s", bid);
    g_bid_cache[idx].valid = 1;
}

static void write_file_atomic(const char *path, const char *content) {
    static time_t s_mtime_bump = 1700000000;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    CHECK(f != NULL, "fopen tmp config");
    if (f) {
        fputs(content, f);
        fclose(f);
        struct utimbuf ut;
        s_mtime_bump += 3;
        ut.actime = s_mtime_bump;
        ut.modtime = s_mtime_bump;
        utime(tmp, &ut);
        CHECK(rename(tmp, path) == 0, "rename tmp config");
    }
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
    const char *p = strstr(src, sig);
    if (!p) return 0;
    const char *e = strstr(p, "\n}\n");
    if (!e) return 0;
    *beg_out = p;
    *end_out = e + 3;
    return 1;
}

static int range_has(const char *beg, const char *end, const char *needle) {
    size_t nlen = strlen(needle);
    for (const char *p = beg; p + nlen <= end; p++) {
        if (memcmp(p, needle, nlen) == 0) return 1;
    }
    return 0;
}

static void reset_env(void) {
    mkdir(CONFIG_DIR, 0755);
    unlink(CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);

    mock_clear_procs();
    mock_clear_freeze_calls();
    g_mock_setprio_rc = 0;
    g_mock_setprio_errno = 0;
    g_mock_memlimit_enabled = 0;
    g_mock_memlimit_get_rc = 0;
    g_mock_memlimit_get_errno = 0;
    g_mock_memlimit_get_set_errno = 1;
    g_mock_memlimit_get_calls = 0;
    g_mock_memlimit_set_rc = 0;
    g_mock_memlimit_set_errno = 0;
    g_mock_memlimit_set_set_errno = 1;
    g_mock_memlimit_set_calls = 0;
    memset(&g_mock_memlimit_props, 0, sizeof(g_mock_memlimit_props));
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    g_set_fail_total = 0;
    g_last_err_no = 0;
    g_last_err_text[0] = '\0';
    g_last_err_pid = 0;
    g_last_err_target = 0;
    g_last_err_time[0] = '\0';
    g_pulse_stop_requested = 0;
    memset(&g_self, 0, sizeof(g_self));
    memset(g_bid_cache, 0, sizeof(g_bid_cache));
    g_bid_cache_head = 0;

    memset(&s_config_stamp, 0, sizeof(s_config_stamp));
    memset(&s_bgkill_cfg_stamp, 0, sizeof(s_bgkill_cfg_stamp));
    g_config_missing = 0;
    g_config_ever_loaded = 1;
    g_config_stop_requested = 0;
    memset(g_protect, 0, sizeof(g_protect));
    memset(g_demote, 0, sizeof(g_demote));
    g_nprotect = 0;
    g_ndemote = 0;
    g_has_bid_rules = 0;
    g_loglevel = JP_LOG_INFO;

    g_napplied = 0;
    memset(g_applied, 0, sizeof(g_applied));

    pthread_mutex_lock(&s_pulse_mutex);
    g_npulse_rules = 0;
    g_npulse_app_states = 0;
    g_npulse_queue = 0;
    pulse_queue_sync_nonempty();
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
    g_nbgkill_nofreeze = 0;
    g_bgkill_master = 1;
    g_bgkill_bandgate = 1;
    g_bgkill_kill_frozen = 0;
    g_bgkill_cfg_file_absent = 1;
    g_bgkill_cfg_bad_count = 0;
    memset(g_bgkill_rules, 0, sizeof(g_bgkill_rules));
    memset(g_bgkill_rule_states, 0, sizeof(g_bgkill_rule_states));
    memset(g_bgkill_nofreeze, 0, sizeof(g_bgkill_nofreeze));

    g_nrestart_rules = 0;
    g_nrst_rule_states = 0;
    g_restart_cfg_file_absent = 1;
    memset(g_restart_rules, 0, sizeof(g_restart_rules));
    memset(g_rst_rule_states, 0, sizeof(g_rst_rule_states));
    g_rst_sm.state = RST_STATE_IDLE;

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

/* [1] Item 1: TARGET_REACHED early-yield + atomic queue flag TSan check */
typedef struct {
    int iters;
    _Atomic int stop;
    int saw_nonempty;
} tsan_yield_reader_t;

static void *tsan_yield_reader(void *arg) {
    tsan_yield_reader_t *r = (tsan_yield_reader_t *)arg;
    while (!atomic_load_explicit(&r->stop, memory_order_acquire)) {
        int qne = atomic_load_explicit(&g_pulse_queue_nonempty, memory_order_acquire);
        if (jp_pulse_post_restore_should_yield(10, qne, DIAG_DETAILED)) {
            r->saw_nonempty = 1;
        }
        struct timespec ts = { 0, 50000L };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static void test_item1_post_restore_yield(void) {
    reset_env();

    /* Mandatory 10s survival monitor: NEVER yields for elapsed < 10 regardless of queue or diag */
    for (int t = 0; t < 10; t++) {
        CHECK(jp_pulse_post_restore_should_yield(t, 0, DIAG_OFF) == 0, "no yield <10s DIAG_OFF empty");
        CHECK(jp_pulse_post_restore_should_yield(t, 1, DIAG_OFF) == 0, "no yield <10s DIAG_OFF queued");
        CHECK(jp_pulse_post_restore_should_yield(t, 1, DIAG_DETAILED) == 0, "no yield <10s DIAG_DETAILED queued");
    }

    /* >= 10s: yields when DIAG_OFF or queue_nonempty; continues when DIAG!=OFF & queue empty */
    CHECK(jp_pulse_post_restore_should_yield(10, 0, DIAG_OFF) == 1, "yields at 10s when DIAG_OFF");
    CHECK(jp_pulse_post_restore_should_yield(10, 1, DIAG_DETAILED) == 1, "yields at 10s when queued even in DIAG_DETAILED");
    CHECK(jp_pulse_post_restore_should_yield(10, 1, DIAG_BASIC) == 1, "yields at 10s when queued in DIAG_BASIC");
    CHECK(jp_pulse_post_restore_should_yield(10, 0, DIAG_DETAILED) == 0, "continues sampling when DIAG_DETAILED and queue empty");
    CHECK(jp_pulse_post_restore_should_yield(25, 0, DIAG_BASIC) == 0, "continues sampling when DIAG_BASIC and queue empty");

    /* Build 45 P2-2: ctrl worker yields immediately when real pulse queue is non-empty */
    CHECK(jp_pulse_ctrl_should_yield(0) == 0, "ctrl worker continues when queue empty");
    CHECK(jp_pulse_ctrl_should_yield(1) == 1, "ctrl worker yields when queue non-empty");

    /* Queue sync + TSan concurrent reader */
    CHECK(atomic_load_explicit(&g_pulse_queue_nonempty, memory_order_acquire) == 0, "queue flag starts 0");
    tsan_yield_reader_t reader = { .iters = 100, .stop = 0, .saw_nonempty = 0 };
    pthread_t th;
    CHECK(pthread_create(&th, NULL, tsan_yield_reader, &reader) == 0, "spawn yield reader");
    for (int i = 0; i < 60; i++) {
        g_pulse_queue[g_npulse_queue++].pid = 3000 + i;
        pulse_queue_sync_nonempty();
        CHECK(atomic_load_explicit(&g_pulse_queue_nonempty, memory_order_acquire) == 1, "queue flag 1 after push");
        struct timespec ts = { 0, 100000L };
        nanosleep(&ts, NULL);
        pulse_queue_remove_at(0);
        CHECK(atomic_load_explicit(&g_pulse_queue_nonempty, memory_order_acquire) == 0, "queue flag 0 after pop");
    }
    atomic_store_explicit(&reader.stop, 1, memory_order_release);
    pthread_join(th, NULL);
    CHECK(reader.saw_nonempty == 1, "concurrent worker reader observed queued app");

    /* Build 46 P2-1: ctrl worker behavioral verification (yield=1 vs normal) */
    {
        char today[16] = {0};
        pulse_get_local_date_str(today, sizeof(today));
        struct timespec ts_now;
        clock_gettime(CLOCK_MONOTONIC, &ts_now);

        mock_set_proc(6101, 30, 0, "/var/containers/Bundle/Application/CTRL1/Ctrl.app/Ctrl",
                      250, 1700000100, 10, 61001);
        pthread_mutex_lock(&s_pulse_mutex);
        pulse_app_state_t *cst = pulse_get_app_state("com.test.ctrl", today);
        CHECK(cst != NULL, "P2-1 create ctrl app state");
        if (cst) {
            pulse_set_tracked_pid(cst, 6101);
            cst->in_bg = 1;
            cst->bg_start_mono = (ts_now.tv_sec > 2) ? (ts_now.tv_sec - 2) : 1;
            cst->ctrl_day_count = 0;
        }
        g_pulse_ctrl_global_today_count = 0;
        pthread_mutex_unlock(&s_pulse_mutex);

        /* Subcase A: queue non-empty -> yields immediately with yield=1 and does NOT increment counts */
        test_logs_reset();
        g_pulse_queue[0].pid = 6200;
        g_npulse_queue = 1;
        pulse_queue_sync_nonempty();
        pulse_ctrl_arg_t *carg1 = (pulse_ctrl_arg_t *)calloc(1, sizeof(*carg1));
        CHECK(carg1 != NULL, "P2-1 alloc carg1");
        if (carg1) {
            snprintf(carg1->bid, sizeof(carg1->bid), "com.test.ctrl");
            carg1->pid = 6101;
            carg1->bg_lag = 0;
            carg1->bg_lag_max = 0;
            carg1->locked = 0;
            atomic_store_explicit(&g_pulse_in_progress, 1, memory_order_release);
            atomic_store_explicit(&g_pulse_current_pid, 6101, memory_order_release);
            atomic_store_explicit(&g_pulse_thread_running, 1, memory_order_release);
            pulse_ctrl_worker_thread(carg1);
            CHECK(test_logs_count_substr("PULSE_SKIP_CTRL app=com.test.ctrl pid=6101") == 1 &&
                  test_logs_count_substr("locked=0 yield=1") == 1,
                  "P2-1 yielded ctrl logs yield=1");
            pthread_mutex_lock(&s_pulse_mutex);
            pulse_app_state_t *chk1 = pulse_get_app_state("com.test.ctrl", today);
            CHECK(chk1 != NULL && chk1->ctrl_day_count == 0 &&
                  g_pulse_ctrl_global_today_count == 0,
                  "P2-1 yielded ctrl does NOT increment per-app or global ctrl counts");
            pthread_mutex_unlock(&s_pulse_mutex);
            CHECK(atomic_load_explicit(&g_pulse_in_progress, memory_order_acquire) == 0 &&
                  atomic_load_explicit(&g_pulse_thread_running, memory_order_acquire) == 0,
                  "P2-1 yielded ctrl clears worker atomic state");
        }

        /* Subcase B: non-yield exit -> preserves original log format without yield=1 and increments counts */
        test_logs_reset();
        g_npulse_queue = 0;
        pulse_queue_sync_nonempty();
        g_pulse_stop_requested = 1;
        pulse_ctrl_arg_t *carg2 = (pulse_ctrl_arg_t *)calloc(1, sizeof(*carg2));
        CHECK(carg2 != NULL, "P2-1 alloc carg2");
        if (carg2) {
            snprintf(carg2->bid, sizeof(carg2->bid), "com.test.ctrl");
            carg2->pid = 6101;
            carg2->bg_lag = 0;
            carg2->bg_lag_max = 0;
            carg2->locked = 0;
            atomic_store_explicit(&g_pulse_in_progress, 1, memory_order_release);
            atomic_store_explicit(&g_pulse_current_pid, 6101, memory_order_release);
            atomic_store_explicit(&g_pulse_thread_running, 1, memory_order_release);
            pulse_ctrl_worker_thread(carg2);
            CHECK(test_logs_count_substr("PULSE_SKIP_CTRL app=com.test.ctrl pid=6101") == 1 &&
                  test_logs_count_substr("yield=1") == 0,
                  "P2-1 non-yield ctrl omits yield=1");
            pthread_mutex_lock(&s_pulse_mutex);
            pulse_app_state_t *chk2 = pulse_get_app_state("com.test.ctrl", today);
            CHECK(chk2 != NULL && chk2->ctrl_day_count == 1 &&
                  g_pulse_ctrl_global_today_count == 1,
                  "P2-1 non-yield ctrl increments per-app and global ctrl counts");
            pthread_mutex_unlock(&s_pulse_mutex);
        }
        g_pulse_stop_requested = 0;
    }

    /* Source anchors in pulse_worker_thread */
    char *jsrc = read_repo_file("src/jetpilotd.c");
    CHECK(jsrc != NULL, "read src/jetpilotd.c for Item 1 anchors");
    if (jsrc) {
        const char *wb = NULL, *we = NULL;
        CHECK(fn_slice(jsrc, "static void *pulse_worker_thread(void *arg)", &wb, &we), "slice pulse_worker_thread");
        if (wb && we) {
            CHECK(range_has(wb, we, "jp_pulse_post_restore_should_yield("), "worker calls early-yield helper");
            CHECK(range_has(wb, we, "g_pulse_queue_nonempty"), "worker reads atomic queue flag");
            CHECK(range_has(wb, we, "if (real_sec >= 60) break;"), "60s cutoff preserved");
            CHECK(range_has(wb, we, "if (post_sec >= 10) break;"), "10s survival cutoff preserved");
        }
        const char *cb = NULL, *ce = NULL;
        CHECK(fn_slice(jsrc, "static void *pulse_ctrl_worker_thread(void *arg)", &cb, &ce),
              "slice pulse_ctrl_worker_thread");
        if (cb && ce) {
            CHECK(range_has(cb, ce, "jp_pulse_ctrl_should_yield("),
                  "ctrl worker calls queue-yield helper");
            CHECK(range_has(cb, ce, "g_pulse_queue_nonempty"),
                  "ctrl worker reads atomic queue flag");
            CHECK(range_has(cb, ce, "ctrl_yielded = 1;"),
                  "ctrl worker tracks yield flag");
            CHECK(range_has(cb, ce, "yield=1"),
                  "ctrl worker logs yield=1 on queue preemption");
            CHECK(range_has(cb, ce, "if (real_sec >= 60) break;"),
                  "ctrl worker preserves 60s cutoff");
        }
        free(jsrc);
    }

    printf("[1] Item 1 post-restore early-yield & TSan queue sync OK\n");
}

/* [2] Item 2: direct delay sleep, 30s lock throttle, and Tier 1 8->4 fast routing */
static void test_item2_daytime_wake_and_scan(void) {
    reset_env();
    time_t mono = 50000;

    /* (2a) pulse_next_wait_ms() direct delay sleep when g_appmon_active == 1 */
    g_npulse_rules = 1;
    rst_str_copy(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.xunmeng.pinduoduo");
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 350;
    g_pulse_rules[0].n_min = 15;
    g_pulse_rules[0].daymax = 6;
    g_pulse_rules[0].delay_s = 10;

    g_npulse_app_states = 1;
    rst_str_copy(g_pulse_app_states[0].bid, sizeof(g_pulse_app_states[0].bid), "com.xunmeng.pinduoduo");
    pulse_get_local_date_str(g_pulse_app_states[0].day_date, sizeof(g_pulse_app_states[0].day_date));
    g_pulse_app_states[0].tracked_pid = 4001;
    g_pulse_app_states[0].in_bg = 1;
    g_pulse_app_states[0].bg_start_mono = mono - 1;
    g_pulse_app_states[0].last_fg_seen_mono = mono - 1;
    g_pulse_app_states[0].first_bg_seen_mono = mono - 1;

    int open = 0, reason = -1;
    g_appmon_active = 0;
    int w0 = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 1 && w0 == 5000 && reason == JP_WAIT_REASON_GATE_5S,
          "2a: APPMON=0 caps delay_s=10 wait at 5000ms");

    g_appmon_active = 1;
    int w1 = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 1 && w1 == 9000 && reason == JP_WAIT_REASON_GATE_5S,
          "2a: APPMON=1 sleeps directly 9000ms to delay_s=10");

    /* Clamped by default_secs * 1000 */
    int w_def = pulse_next_wait_ms(mono, 5, &open, &reason);
    CHECK(open == 1 && w_def == 5000, "2a: direct delay wait stays <= default_secs * 1000");

    /* Clamped by PULSE_DEADLINE_BG_SEC - elapsed */
    g_pulse_app_states[0].bg_start_mono = mono - 21; /* 4s left to 25s deadline */
    g_pulse_app_states[0].last_fg_seen_mono = mono - 1;
    g_pulse_app_states[0].first_bg_seen_mono = mono - 1;
    int w_dl = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 1 && w_dl == 4000, "2a: direct delay wait clamped by 25s deadline");

    /* Once delay_s reached, falls back to 5000ms poll */
    g_pulse_app_states[0].bg_start_mono = mono - 12;
    g_pulse_app_states[0].last_fg_seen_mono = mono - 12;
    g_pulse_app_states[0].first_bg_seen_mono = mono - 12;
    int w_mat = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 1 && w_mat == 5000, "2a: post-delay wait uses 5000ms poll");

    /* (2b) jp_lock_change_needs_slow() 30s throttle */
    CHECK(jp_lock_change_needs_slow(0, 1000, 900) == 0, "2b: no lock change -> 0");
    CHECK(jp_lock_change_needs_slow(1, 1000, 0) == 1, "2b: first slow (last=0) -> 1");
    CHECK(jp_lock_change_needs_slow(1, 1000, 990) == 0, "2b: 10s since slow -> throttled (0)");
    CHECK(jp_lock_change_needs_slow(1, 1000, 971) == 0, "2b: 29s since slow -> throttled (0)");
    CHECK(jp_lock_change_needs_slow(1, 1000, 970) == 1, "2b: 30s since slow -> slow allowed (1)");
    CHECK(jp_lock_change_needs_slow(1, 900, 1000) == 1, "2b: clock rollback -> conservative slow (1)");

    /* (2c) appmon_can_fast_only_bg_enter() + appmon_drain_events_ex() matrix */
    reset_env();
    g_appmon_active = 1;
    g_fast_mode = FAST_MODE_PID1;

    /* Setup: WeChat (protect mainonly=1 + pulse), MultiProt (protect mainonly=0),
     * PurePulse (pulse only), PulsePlusSlowBgk (pulse + bgkill min=15),
     * DemoteApp (demote), RstApp (pulse + restart), FastBgkApp (pulse + bgkill min=0) */
    g_nprotect = 2;
    g_has_bid_rules = 1;
    snprintf(g_protect[0].frag, sizeof(g_protect[0].frag), "bid:com.tencent.xin");
    g_protect[0].target = 90; g_protect[0].is_bid = 1; g_protect[0].main_only = 1;
    snprintf(g_protect[1].frag, sizeof(g_protect[1].frag), "bid:com.multi.prot");
    g_protect[1].target = 90; g_protect[1].is_bid = 1; g_protect[1].main_only = 0;

    g_ndemote = 1;
    snprintf(g_demote[0].frag, sizeof(g_demote[0].frag), "bid:com.demote.app");
    g_demote[0].target = 20; g_demote[0].is_bid = 1;

    g_npulse_rules = 5;
    const char *pbids[5] = { "com.tencent.xin", "com.pure.pulse", "com.pulse.bgk", "com.rst.pulse", "com.bgk0.pulse" };
    for (int i = 0; i < 5; i++) {
        rst_str_copy(g_pulse_rules[i].bid, sizeof(g_pulse_rules[i].bid), pbids[i]);
        g_pulse_rules[i].enabled = 1;
        g_pulse_rules[i].target_mb = 350;
        g_pulse_rules[i].n_min = 15;
        g_pulse_rules[i].daymax = 6;
        g_pulse_rules[i].delay_s = 5;
    }

    g_restart_cfg_file_absent = 0;
    g_nrestart_rules = 1;
    rst_str_copy(g_restart_rules[0].bid, sizeof(g_restart_rules[0].bid), "com.rst.pulse");

    g_bgkill_cfg_file_absent = 0;
    g_bgkill_master = 1;
    g_nbgkill_rules = 2;
    rst_str_copy(g_bgkill_rules[0].bid, sizeof(g_bgkill_rules[0].bid), "com.pulse.bgk");
    g_bgkill_rules[0].enabled = 1; g_bgkill_rules[0].min = 15; g_bgkill_rules[0].max = 5;
    rst_str_copy(g_bgkill_rules[1].bid, sizeof(g_bgkill_rules[1].bid), "com.bgk0.pulse");
    g_bgkill_rules[1].enabled = 1; g_bgkill_rules[1].min = 0; g_bgkill_rules[1].max = 5;

    int nb = 0, nf = 0;

    /* Tracked WeChat (protect mainonly=1 + pulse): 8->4 routes to Tier 1! */
    applied_set_ex(5001, 90, 30);
    applied_fill_identity(applied_find(5001),
                          "/var/containers/Bundle/Application/WC/WeChat.app/WeChat",
                          "bid:com.tencent.xin", 90, 0, "com.tencent.xin");
    push_appmon_event("com.tencent.xin", 5001, JP_BKS_STATE_FOREGROUND, mono);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 0 && nf == 0, "2c: WeChat FG Tier 0");
    push_appmon_event("com.tencent.xin", 5001, JP_BKS_STATE_BG_RUNNING, mono + 1);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 0 && nf == 1,
          "2c: tracked WeChat (protect mainonly=1 + pulse) 8->4 routes to Tier 1");

    /* Untracked WeChat pid 5099 (not in g_applied): stays Tier 2 */
    push_appmon_event("com.tencent.xin", 5099, JP_BKS_STATE_FOREGROUND, mono + 2);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.tencent.xin", 5099, JP_BKS_STATE_BG_RUNNING, mono + 3);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 1 && nf == 0,
          "2c: untracked protect mainonly=1 pid stays Tier 2");

    /* Multi-process protect (main_only=0): stays Tier 2 even if tracked */
    applied_set_ex(5002, 90, 30);
    applied_fill_identity(applied_find(5002),
                          "/var/containers/Bundle/Application/MP/Multi.app/Multi",
                          "bid:com.multi.prot", 90, 0, "com.multi.prot");
    push_appmon_event("com.multi.prot", 5002, JP_BKS_STATE_FOREGROUND, mono + 4);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.multi.prot", 5002, JP_BKS_STATE_BG_RUNNING, mono + 5);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 1 && nf == 0,
          "2c: protect mainonly=0 8->4 stays Tier 2");

    /* Tracked pure pulse: 8->4 -> Tier 1; untracked -> Tier 2 */
    push_appmon_event("com.pure.pulse", 5003, JP_BKS_STATE_FOREGROUND, mono + 6);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.pure.pulse", 5003, JP_BKS_STATE_BG_RUNNING, mono + 7);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 0 && nf == 1,
          "2c: tracked pure pulse 8->4 routes to Tier 1");
    push_appmon_event("com.pure.pulse", 5098, JP_BKS_STATE_BG_RUNNING, mono + 8);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 1 && nf == 0,
          "2c: untracked pure pulse ->4 stays Tier 2");

    /* Tracked pulse + slow bgkill (min=15): 8->4 routes to Tier 1 AND starts bgkill bg timer */
    push_appmon_event("com.pulse.bgk", 5004, JP_BKS_STATE_FOREGROUND, mono + 9);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.pulse.bgk", 5004, JP_BKS_STATE_BG_RUNNING, mono + 10);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 0 && nf == 1,
          "2c: tracked pulse + slow bgkill 8->4 routes to Tier 1");
    bgkill_rule_state_t *bst = bgkill_get_rule_state("com.pulse.bgk");
    CHECK(bst && bst->in_bg == 1 && bst->bg_start_mono == mono + 10,
          "2c: Tier 1 routing refreshes slow bgkill bg_start_mono");

    /* Restart / bgkill min=0 / demote: stay Tier 2 */
    push_appmon_event("com.rst.pulse", 5005, JP_BKS_STATE_FOREGROUND, mono + 11);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.rst.pulse", 5005, JP_BKS_STATE_BG_RUNNING, mono + 12);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 1 && nf == 0,
          "2c: restart rule stays Tier 2");

    push_appmon_event("com.bgk0.pulse", 5006, JP_BKS_STATE_FOREGROUND, mono + 13);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.bgk0.pulse", 5006, JP_BKS_STATE_BG_RUNNING, mono + 14);
    CHECK(appmon_drain_events_ex(&nb, &nf) == 1 && nb == 1 && nf == 0,
          "2c: bgkill min=0 stays Tier 2");

    CHECK(appmon_can_fast_only_bg_enter("com.demote.app", 5007) == 0, "2c: demote rule returns 0");

    /* Non-bid protect rule disables fast-only bypass (fail-closed) */
    g_protect[g_nprotect].is_bid = 0;
    snprintf(g_protect[g_nprotect].frag, sizeof(g_protect[g_nprotect].frag), "Legacy.app/");
    g_nprotect++;
    CHECK(appmon_can_fast_only_bg_enter("com.pure.pulse", 5003) == 0,
          "2c: non-bid protect rule fails closed to slow scan");
    g_nprotect--;

    /* FAST_MODE_LISTSCAN disables fast-only bypass */
    g_fast_mode = FAST_MODE_LISTSCAN;
    CHECK(appmon_can_fast_only_bg_enter("com.pure.pulse", 5003) == 0,
          "2c: FAST_MODE_LISTSCAN fails closed to slow scan");

    printf("[2] Item 2 direct delay sleep, 30s lock throttle & Tier 1 8->4 routing OK\n");
}

/* [3] Item 3a: jp_restart_sm_wait_ms() */
static void test_item3_restart_sm_wait(void) {
    struct timespec t0 = { 1000, 0 };
    struct timespec ts;
    int force = -1;

    ts = (struct timespec){ 1005, 0 };
    CHECK(jp_restart_sm_wait_ms(RST_STATE_IDLE, &t0, &ts, &force) == 0 && force == 0,
          "3a: IDLE returns 0 / force=0");

    ts = (struct timespec){ 1000, 500000000L }; /* 0.5s */
    CHECK(jp_restart_sm_wait_ms(RST_STATE_WAIT_PID, &t0, &ts, &force) == 3500 && force == 0,
          "3a/P2-3: WAIT_PID at 0.5s waits 3500ms, force=0");

    ts = (struct timespec){ 1003, 800000000L }; /* 3.8s -> floored to 500ms */
    CHECK(jp_restart_sm_wait_ms(RST_STATE_WAIT_PID, &t0, &ts, &force) == 500 && force == 0,
          "3a/P2-3: WAIT_PID near 4s floors wait at 500ms");

    ts = (struct timespec){ 1004, 100000000L }; /* 4.1s */
    CHECK(jp_restart_sm_wait_ms(RST_STATE_WAIT_PID, &t0, &ts, &force) == 4000 && force == 1,
          "3a/P2-3: WAIT_PID >= 4s sets force_slow=1 and caps wait at 4000ms");

    ts = (struct timespec){ 1004, 0 }; /* 4.0s into WAIT_SETTLE */
    CHECK(jp_restart_sm_wait_ms(RST_STATE_WAIT_SETTLE, &t0, &ts, &force) == 6200 && force == 0,
          "3a: WAIT_SETTLE at 4s sleeps 6200ms directly to 10.2s");

    ts = (struct timespec){ 1009, 900000000L }; /* 9.9s -> floored to 500ms */
    CHECK(jp_restart_sm_wait_ms(RST_STATE_WAIT_SETTLE, &t0, &ts, &force) == 500 && force == 0,
          "3a: WAIT_SETTLE at 9.9s floors wait at 500ms");

    ts = (struct timespec){ 1010, 0 }; /* 10.0s */
    CHECK(jp_restart_sm_wait_ms(RST_STATE_WAIT_SETTLE, &t0, &ts, &force) == 1000 && force == 1,
          "3a: WAIT_SETTLE >= 10s sets force_slow=1");

    /* Build 46 P2-3: RST SM wait reason must NOT advance locked backoff passes */
    for (int p = 0; p <= 4; p++) {
        CHECK(jp_locked_backoff_next_passes(p, 1, JP_WAIT_REASON_RST_SM) == p,
              "P2-3: JP_WAIT_REASON_RST_SM preserves g_locked_passes");
    }
    CHECK(jp_calc_resume_wait_ms(50000, 49000, 60000,
                                 JP_WAIT_REASON_RST_SM, JP_WAIT_REASON_NORMAL) == 60000,
          "P2-3: transitioning RST_SM -> NORMAL resumes full normal wait");
    memset(&g_self, 0, sizeof(g_self));
    self_classify_wakeup(0, 0, 0, JP_WAIT_REASON_RST_SM, 1);
    CHECK(g_self.wk_timeout_slow == 1 && g_self.wk_gate_250 == 0 && g_self.wk_gate_5s == 0,
          "P2-3: JP_WAIT_REASON_RST_SM classifies as timeout_slow without polluting gate counters");

    printf("[3] Item 3a restart SM settle wait & slow trigger OK\n");
}

/* [4] Optional B: bgkill per-rule nofreeze=0|1 parsing, apply, restore, and PID-reuse safety */
static void test_optb_bgkill_nofreeze(void) {
    reset_env();
    const char *alipay_dir = "/var/containers/Bundle/Application/AAA1/Alipay.app";
    const char *alipay_bin = "/var/containers/Bundle/Application/AAA1/Alipay.app/Alipay";
    const char *other_dir  = "/var/containers/Bundle/Application/BBB2/Other.app";
    const char *other_bin  = "/var/containers/Bundle/Application/BBB2/Other.app/Other";
    const char *sys_daemon = "/usr/libexec/runningboardd";

    seed_bid_cache(alipay_dir, "com.alipay.iphoneclient");
    seed_bid_cache(other_dir, "com.other.app");

    /* 4.1 Config parsing: 4 tokens (default 0), 5 tokens (nofreeze=1 / nofreeze=0 / reordered), invalid lines */
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n"
        "bid:com.plain.app on min=15 max=3\n"
        "bid:com.explicit0.app on nofreeze=0 min=20 max=4\n"
        "bid:com.bad.val on min=10 max=5 nofreeze=2\n"
        "bid:com.bad.str on min=10 max=5 nofreeze=yes\n"
        "bid:com.bad.dup on min=10 max=5 nofreeze=1 nofreeze=0\n"
        "bid:com.bad.miss on min=10 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.1 load bgkill.txt with nofreeze");
    CHECK(g_nbgkill_rules == 3 && g_bgkill_cfg_bad_count == 4,
          "4.1 parsed 3 valid rules and rejected 4 malformed lines");
    CHECK(g_bgkill_rules[0].nofreeze == 1 && g_bgkill_rules[1].nofreeze == 0 && g_bgkill_rules[2].nofreeze == 0,
          "4.1 parsed nofreeze flags accurately (1, 0, 0)");

    /* 4.2 Confirmed 8->4 APPMON applies SET_PROCESS_IS_FREEZABLE(pid, 0) in O(1)
     * Use real mono_now() so bgkill_round()'s CLOCK_MONOTONIC does not see bg_s >= 600
     * on hosts with uptime > 80000s (~22.2h) and kill mock PID 7001 with ESRCH. */
    g_appmon_active = 1;
    mock_set_proc(7001, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 120, 1700001000, 12345, 90001);
    time_t mono = mono_now();
    int nb = 0, nf = 0;

    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_FOREGROUND, mono);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 0, "4.2 FG event does not call cmd 18");

    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_BG_RUNNING, mono + 2);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 1 &&
          g_mock_freeze_calls[0].pid == 7001 &&
          g_mock_freeze_calls[0].flags == 0,
          "4.2 confirmed 8->4 immediately calls cmd 18 flags=0 in O(1)");
    CHECK(test_logs_count_substr("nofreeze pid=7001 bid=com.alipay.iphoneclient rc=0") == 1,
          "4.2 logs BGK nofreeze rc=0");

    /* 4.3 Steady bgkill_round() makes ZERO redundant cmd 18 calls */
    memorystatus_priority_entry_t list[1];
    memset(list, 0, sizeof(list));
    list[0].pid = 7001; list[0].priority = 30; list[0].state = JP_MEMSTAT_SUSPENDED;
    s_round_epoch++;
    bgkill_round(list, 1);
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1, "4.3 steady background makes 0 redundant cmd 18 calls");

    /* 4.4 Cooldown & fg->bg re-assert (Build 45 P1-1):
     * Within 30s cooldown, rapid fg->bg suppresses redundant cmd 18 (keeping nf_was_fg=1);
     * after >= 30s, fg->bg re-asserts flags=0 once (defending against runningboardd reset). */
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_FOREGROUND, mono + 15);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 1, "4.4a FG marks nf_was_fg without calling cmd 18");
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_BG_RUNNING, mono + 20);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 1 && g_bgkill_nofreeze[0].nf_was_fg == 1,
          "4.4b within 30s cooldown skips redundant cmd 18 and preserves nf_was_fg=1");
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_FOREGROUND, mono + 33);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_BG_RUNNING, mono + 35);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 2 &&
          g_mock_freeze_calls[1].pid == 7001 &&
          g_mock_freeze_calls[1].flags == 0 &&
          g_bgkill_nofreeze[0].nf_was_fg == 0,
          "4.4c after 30s cooldown fg->bg re-asserts cmd 18 flags=0 once");

    /* 4.4d System elevation (90 / 120) in bgkill_round MUST NOT mark nf_was_fg or trigger re-apply */
    g_bgkill_nofreeze[0].nf_last_apply_mono = 0; /* clear cooldown so only mark_fg guards it */
    list[0].pid = 7001; list[0].priority = 90; list[0].state = 0;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_bgkill_nofreeze[0].nf_was_fg == 0,
          "4.4d band=90 system elevation does not mark nf_was_fg");
    list[0].priority = BAND_SYSTEM_ELEVATED; list[0].state = 0;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_bgkill_nofreeze[0].nf_was_fg == 0,
          "4.4d band=120 system elevation does not mark nf_was_fg");
    list[0].priority = 30; list[0].state = JP_MEMSTAT_SUSPENDED;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 2,
          "4.4d drop from 90/120 back to bg makes 0 redundant cmd 18 calls");

    /* 4.4e Without APPMON, exact BAND_FOREGROUND(100) marks nf_was_fg, while 90/120 still do not */
    g_appmon_active = 0;
    list[0].priority = BAND_SYSTEM_ELEVATED; list[0].state = 0;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_bgkill_nofreeze[0].nf_was_fg == 0,
          "4.4e no-APPMON band=120 still does not mark nf_was_fg");
    list[0].priority = BAND_FOREGROUND; list[0].state = 0;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_bgkill_nofreeze[0].nf_was_fg == 1,
          "4.4e no-APPMON exact BAND_FOREGROUND(100) marks nf_was_fg");
    g_bgkill_nofreeze[0].nf_was_fg = 0;
    g_appmon_active = 1;

    /* 4.4f Stale APPMON TERMINATED(old_pid) MUST NOT wipe new_pid's nofreeze record (Build 45 P1-2) */
    push_appmon_event("com.alipay.iphoneclient", 6999, JP_BKS_STATE_TERMINATED, mono + 40);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_nbgkill_nofreeze == 1 && g_bgkill_nofreeze[0].nf_pid == 7001,
          "4.4f stale TERMINATED(old_pid) preserves active new_pid nofreeze slot");
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_TERMINATED, mono + 41);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_nbgkill_nofreeze == 0,
          "4.4f matching TERMINATED(cur_pid) clears nofreeze slot");
    /* Re-apply for 4.5 toggle-off test */
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_FOREGROUND, mono + 42);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.alipay.iphoneclient", 7001, JP_BKS_STATE_BG_RUNNING, mono + 43);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 3 && g_mock_freeze_calls[2].flags == 0,
          "4.4f re-applied flags=0 to 7001 before 4.5");

    /* 4.5 Toggling nofreeze=1 -> nofreeze=0 in config immediately restores flags=1 */
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=0\n");
    CHECK(bgkill_load_config() == 0, "4.5 reload with nofreeze=0");
    CHECK(g_mock_nfreeze_calls == 4 &&
          g_mock_freeze_calls[3].pid == 7001 &&
          g_mock_freeze_calls[3].flags == 1,
          "4.5 toggling nofreeze=0 restores cmd 18 flags=1");
    CHECK(g_nbgkill_nofreeze == 0, "4.5 nofreeze slot cleared after restore");

    /* 4.5b Already-frozen process (band=75 + JP_MEMSTAT_FROZEN) is skipped for cmd 18 (Build 45 P1-1) */
    mock_clear_freeze_calls();
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.5b reload with nofreeze=1");
    mock_clear_procs();
    mock_set_proc(7010, BAND_FREEZER, JP_MEMSTAT_SUSPENDED | JP_MEMSTAT_FROZEN,
                  alipay_bin, 120, 1700001900, 100, 90010);
    list[0].pid = 7010;
    list[0].priority = BAND_FREEZER;
    list[0].state = JP_MEMSTAT_SUSPENDED | JP_MEMSTAT_FROZEN;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 0 && g_nbgkill_nofreeze == 0,
          "4.5b already-frozen band=75 process skips cmd 18 in bgkill_round");
    /* Also verify APPMON 8->4 live-entry check skips if process is already frozen */
    push_appmon_event("com.alipay.iphoneclient", 7010, JP_BKS_STATE_FOREGROUND, mono + 50);
    (void)appmon_drain_events_ex(&nb, &nf);
    push_appmon_event("com.alipay.iphoneclient", 7010, JP_BKS_STATE_BG_RUNNING, mono + 51);
    (void)appmon_drain_events_ex(&nb, &nf);
    CHECK(g_mock_nfreeze_calls == 0,
          "4.5b APPMON 8->4 live-entry check skips frozen band=75 process");
    /* Once thawed (band=30, FROZEN cleared), cmd 18 applies normally */
    mock_set_proc(7010, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 120, 1700001900, 100, 90010);
    list[0].priority = 30;
    list[0].state = JP_MEMSTAT_SUSPENDED;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].pid == 7010 &&
          g_mock_freeze_calls[0].flags == 0,
          "4.5b thawed process receives cmd 18 flags=0 normally");
    bgkill_nofreeze_clear_bid("com.alipay.iphoneclient");

    /* 4.6 Prewarm shell (<40MB, never FG) is NOT touched by bgkill_round; applies once >= 40MB */
    mock_clear_freeze_calls();
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.6 re-enable nofreeze=1");
    mock_clear_procs();
    mock_set_proc(7002, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 20, 1700002000, 111, 90002);
    list[0].pid = 7002; list[0].priority = 30; list[0].state = JP_MEMSTAT_SUSPENDED;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 0, "4.6 prewarm shell (<40MB never FG) skipped for nofreeze");
    /* Promote footprint >= 40MB */
    mock_set_proc(7002, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 85, 1700002000, 111, 90002);
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 &&
          g_mock_freeze_calls[0].pid == 7002 &&
          g_mock_freeze_calls[0].flags == 0,
          "4.6 bgkill_round applies flags=0 once prewarm_hold clears");

    /* 4.7 Disabling rule (on -> off) restores flags=1 */
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient off min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.7 disable rule");
    CHECK(g_mock_nfreeze_calls == 2 &&
          g_mock_freeze_calls[1].pid == 7002 &&
          g_mock_freeze_calls[1].flags == 1,
          "4.7 rule off restores flags=1");

    /* 4.8 global off (master_off) & shutdown restore flags=1 */
    mock_clear_freeze_calls();
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.8 enable rule");
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.8 applied flags=0");
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global off\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.8 global off");
    CHECK(g_mock_nfreeze_calls == 2 && g_mock_freeze_calls[1].flags == 1, "4.8 master_off restores flags=1");

    /* Re-apply then test bgkill.txt deleted (cfg_absent) */
    mock_clear_freeze_calls();
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.8b re-enable");
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.8b applied flags=0");
    unlink(BGKILL_CONFIG_PATH);
    CHECK(bgkill_load_config() == -1, "4.8b bgkill.txt deleted returns -1");
    CHECK(g_mock_nfreeze_calls == 2 && g_mock_freeze_calls[1].flags == 1, "4.8b cfg_absent restores flags=1");

    /* 4.9 CRITICAL PID-REUSE SAFETY: reused PID MUST NEVER receive flags=1! */
    /* Case A: PID reused by a system daemon (/usr/libexec/runningboardd) */
    mock_clear_freeze_calls();
    write_file_atomic(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.alipay.iphoneclient on min=10 max=5 nofreeze=1\n");
    CHECK(bgkill_load_config() == 0, "4.9a reload");
    mock_clear_procs();
    mock_set_proc(7003, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700003000, 222, 90003);
    list[0].pid = 7003; list[0].priority = 30; list[0].state = JP_MEMSTAT_SUSPENDED;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.9a applied flags=0 to 7003");
    /* Simulate Alipay exited and PID 7003 was reused by runningboardd (even with same start_sec!) */
    mock_set_proc(7003, 180, 0, sys_daemon, 20, 1700003000, 222, 90003);
    test_logs_reset();
    g_loglevel = JP_LOG_WARN;
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(g_mock_nfreeze_calls == 1,
          "4.9a PID reused by system daemon REFUSES to call cmd 18 flags=1");
    CHECK(test_logs_count_substr("nofreeze_restore_skip reason=identity pid=7003") == 1,
          "4.9a P2-2 PID reuse skip emits at JP_WARN");
    g_loglevel = JP_LOG_INFO;

    /* Case B: Same binary path, DIFFERENT start_sec / uniqueid (app relaunched on same PID) */
    mock_clear_freeze_calls();
    mock_clear_procs();
    mock_set_proc(7004, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700004000, 333, 90004);
    list[0].pid = 7004;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.9b applied flags=0 to 7004");
    mock_set_proc(7004, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700004999, 444, 90099);
    test_logs_reset();
    g_loglevel = JP_LOG_WARN;
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(g_mock_nfreeze_calls == 1,
          "4.9b changed start_sec/uniqueid REFUSES to call cmd 18 flags=1");
    CHECK(test_logs_count_substr("nofreeze_restore_skip reason=identity pid=7004") == 1,
          "4.9b P2-2 changed start_sec/uniqueid emits at JP_WARN");
    g_loglevel = JP_LOG_INFO;

    /* Case C: PID reused by a different user App bundle */
    mock_clear_freeze_calls();
    mock_clear_procs();
    mock_set_proc(7005, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700005000, 555, 90005);
    list[0].pid = 7005;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.9c applied flags=0 to 7005");
    mock_set_proc(7005, 30, JP_MEMSTAT_SUSPENDED, other_bin, 100, 1700005000, 555, 90005);
    test_logs_reset();
    g_loglevel = JP_LOG_WARN;
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(g_mock_nfreeze_calls == 1,
          "4.9c PID reused by other app bundle REFUSES to call cmd 18 flags=1");
    CHECK(test_logs_count_substr("nofreeze_restore_skip reason=identity pid=7005") == 1,
          "4.9c P2-2 other app bundle reuse emits at JP_WARN");
    g_loglevel = JP_LOG_INFO;

    /* Case C2 (P2-2): Dead process (ESRCH) stays silent at JP_INFO, logs reason=esrch at JP_DEBUG */
    mock_clear_freeze_calls();
    mock_clear_procs();
    mock_set_proc(7007, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700007000, 777, 90007);
    list[0].pid = 7007;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.9c2 applied flags=0 to 7007");
    mock_clear_procs(); /* simulate 7007 dead -> proc_pidpath sets ESRCH */
    test_logs_reset();
    g_loglevel = JP_LOG_INFO;
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(g_mock_nfreeze_calls == 1 &&
          test_logs_count_substr("nofreeze_restore_skip") == 0,
          "4.9c2 P2-2 dead PID (ESRCH) stays silent at JP_INFO");

    mock_clear_freeze_calls();
    mock_set_proc(7008, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700008000, 888, 90008);
    list[0].pid = 7008;
    s_round_epoch++;
    bgkill_round(list, 1);
    mock_clear_procs();
    test_logs_reset();
    g_loglevel = JP_LOG_DEBUG;
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(test_logs_count_substr("nofreeze_restore_skip reason=esrch pid=7008") == 1,
          "4.9c2 P2-2 dead PID (ESRCH) logs reason=esrch at JP_DEBUG");
    g_loglevel = JP_LOG_INFO;

    /* Case D: Valid live process on clean shutdown DOES restore flags=1 and logs rc=0 */
    mock_clear_freeze_calls();
    mock_clear_procs();
    mock_set_proc(7006, 30, JP_MEMSTAT_SUSPENDED, alipay_bin, 100, 1700006000, 666, 90006);
    list[0].pid = 7006;
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 && g_mock_freeze_calls[0].flags == 0, "4.9d applied flags=0 to 7006");
    test_logs_reset();
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(g_mock_nfreeze_calls == 2 &&
          g_mock_freeze_calls[1].pid == 7006 &&
          g_mock_freeze_calls[1].flags == 1,
          "4.9d verified live process restores flags=1 on shutdown");
    CHECK(test_logs_count_substr("nofreeze_restore pid=7006 bid=com.alipay.iphoneclient trigger=shutdown rc=0") == 1 &&
          test_logs_count_substr("errno=") == 0,
          "4.9d P2-2 restore success keeps rc=0 format");

    /* Case E (P2-2): Restore syscall failure logs rc=-1 errno=%d at JP_WARN */
    mock_clear_freeze_calls();
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1, "4.9e re-applied flags=0 to 7006");
    test_logs_reset();
    g_loglevel = JP_LOG_WARN;
    g_mock_freeze_rc = -1;
    g_mock_freeze_errno = EPERM;
    bgkill_nofreeze_restore_all("cfg_change");
    char expected_fail_log[160];
    snprintf(expected_fail_log, sizeof(expected_fail_log),
             "nofreeze_restore pid=7006 bid=com.alipay.iphoneclient trigger=cfg_change rc=-1 errno=%d",
             EPERM);
    CHECK(test_logs_count_substr(expected_fail_log) == 1,
          "4.9e P2-2 restore failure logs rc=-1 errno=%d at JP_WARN");
    g_loglevel = JP_LOG_INFO;

    /* 4.10 Kernel failure logs once without spamming steady rounds */
    mock_clear_freeze_calls();
    test_logs_reset();
    g_mock_freeze_rc = -1;
    g_mock_freeze_errno = EPERM;
    s_round_epoch++;
    bgkill_round(list, 1);
    s_round_epoch++;
    bgkill_round(list, 1);
    CHECK(g_mock_nfreeze_calls == 1 &&
          test_logs_count_substr("nofreeze_fail pid=7006 bid=com.alipay.iphoneclient errno=") == 1,
          "4.10 kernel error logs once and suppresses repeated steady-bg retries");

    printf("[4] Optional B bgkill nofreeze=0|1 parsing, apply/restore & PID-reuse safety OK\n");
}

/* [5] App & daemon source anchors */
static void test_v095_source_anchors(void) {
    char *js = read_repo_file("src/jetpilotd.c");
    char *mh = read_repo_file("src/app/JPModels.h");
    char *mm = read_repo_file("src/app/JPModels.m");
    char *bh = read_repo_file("src/app/JPBgKillTabVC.h");
    char *bm = read_repo_file("src/app/JPBgKillTabVC.m");
    char *rpm = read_repo_file("src/app/JPRestartPulseTabVC.m");
    CHECK(js && mh && mm && bh && bm && rpm, "read daemon and App source files");
    if (js && mh && mm && bh && bm && rpm) {
        CHECK(strstr(js, "#define MEMORYSTATUS_CMD_SET_PROCESS_IS_FREEZABLE 18") != NULL,
              "daemon defines MEMORYSTATUS_CMD_SET_PROCESS_IS_FREEZABLE 18");
        CHECK(strstr(js, "\"--probe-freeze\"") != NULL,
              "daemon provides --probe-freeze CLI");
        CHECK(strstr(js, "bgkill_nofreeze_restore_all(\"shutdown\");") != NULL,
              "daemon restores nofreeze on clean shutdown");
        CHECK(strstr(js, "jp_lock_change_needs_slow(") != NULL,
              "daemon wires jp_lock_change_needs_slow");
        CHECK(strstr(js, "jp_restart_sm_wait_ms(") != NULL &&
              strstr(js, "JP_WAIT_REASON_RST_SM") != NULL,
              "daemon wires jp_restart_sm_wait_ms and JP_WAIT_REASON_RST_SM");
        const char *rb = NULL, *re = NULL;
        CHECK(fn_slice(js, "static void bgkill_nofreeze_restore_idx(int idx, const char *reason)", &rb, &re),
              "slice bgkill_nofreeze_restore_idx");
        if (rb && re) {
            CHECK(range_has(rb, re, "JPLOG(JP_DEBUG, \"%-6s nofreeze_restore_skip reason=esrch") &&
                  range_has(rb, re, "JPLOG(JP_WARN, \"%-6s nofreeze_restore_skip reason=identity") &&
                  range_has(rb, re, "JPLOG(JP_WARN, \"%-6s nofreeze_restore_skip reason=path") &&
                  range_has(rb, re, "JPLOG(JP_WARN, \"%-6s nofreeze_restore_skip reason=bid") &&
                  range_has(rb, re, "rc=-1 errno=%d"),
                  "bgkill_nofreeze_restore_idx uses JP_WARN on reuse/failure and JP_DEBUG on ESRCH");
        }
        CHECK(strstr(mh, "BOOL noFreeze;") != NULL,
              "JPModels.h declares JPBgKillRule.noFreeze");
        CHECK(strstr(mm, "isEqualToString:@\"nofreeze\"") != NULL &&
              strstr(mm, "nofreeze=1") != NULL,
              "JPModels.m parses and serializes nofreeze=1");
        CHECK(strstr(bh, "BOOL currentNoFreeze;") != NULL &&
              strstr(bh, "UILabel *paramLabel;") != NULL,
              "JPBgKillTabVC.h declares currentNoFreeze and paramLabel");
        CHECK(strstr(bm, "禁止系统冻结") != NULL &&
              strstr(bm, "noFreezeSwitchToggled:") != NULL &&
              strstr(bm, "· 禁冻结") != NULL &&
              strstr(bm, "self.rule.noFreeze ? @\" · 禁冻结\" : @\"\"") != NULL &&
              strstr(bm, "未启用 · 今日 %ld 次%@") == NULL &&
              strstr(bm, "self.paramLabel.numberOfLines = 0;") != NULL &&
              strstr(bm, "self.statusLabel.numberOfLines = 0;") != NULL &&
              strstr(bm, "self.paramLabel.text = @\"未启用\";") == NULL &&
              strstr(bm, "已停用 · 今日 %ld 次") != NULL &&
              strstr(bm, "self.statusLabel.text = [NSString stringWithFormat:@\"今日 %ld 次\", (long)today];") != NULL &&
              strstr(bm, "后台立即清理%@") != NULL &&
              strstr(bm, "后台 %ld 分钟清理%@") != NULL &&
              strstr(bm, "self.paramLabel.text = paramText;") != NULL &&
              strstr(bm, "后台 %ld 分钟清理%@ · 今日 %ld 次") == NULL &&
              strstr(bm, "已在后台 %ld 分钟清理 · 今日 %ld 次%@") == NULL &&
              strstr(bm, "[self.paramLabel.trailingAnchor constraintEqualToAnchor:self.ruleSwitch.leadingAnchor constant:-8]") != NULL &&
              strstr(bm, "[self.statusLabel.trailingAnchor constraintEqualToAnchor:self.ruleSwitch.leadingAnchor constant:-8]") != NULL,
              "JPBgKillTabVC.m keeps param summary visible when disabled and shows disabled status on statusLabel");
        const char *rc_beg = strstr(rpm, "@implementation JPRestartRuleCardView");
        const char *rc_end = rc_beg ? strstr(rc_beg, "@end") : NULL;
        CHECK(rc_beg && rc_end &&
              range_has(rc_beg, rc_end, "self.paramLabel.numberOfLines = 0;") &&
              range_has(rc_beg, rc_end, "self.statusLabel.numberOfLines = 0;") &&
              range_has(rc_beg, rc_end, "NSLineBreakByWordWrapping") &&
              range_has(rc_beg, rc_end, "%ld MB · 后台 %@\\n每天 %ld 次 · %@%@") &&
              range_has(rc_beg, rc_end, "· 含后台断言") &&
              range_has(rc_beg, rc_end, "已开启 · 近 7 天 %ld 次") &&
              range_has(rc_beg, rc_end, "[self.paramLabel.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-8]") &&
              range_has(rc_beg, rc_end, "[self.statusLabel.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-8]"),
              "JPRestartPulseTabVC.m wraps restart card paramLabel onto two lines without truncation");
    }
    free(js); free(mh); free(mm); free(bh); free(bm); free(rpm);
    printf("[5] v0.9.5-v0.9.6 daemon & App source anchors OK\n");
}

/* [6] v0.9.6 M2: set_priority() distinguishes ESRCH vs EPERM */
static void test_v096_m2_set_priority(void) {
    reset_env();

    /* 6.1 ESRCH: returns -1 with errno=ESRCH, does NOT increment g_set_fail_total or g_last_err_* */
    g_mock_setprio_rc = -1;
    g_mock_setprio_errno = ESRCH;
    int rc = set_priority(8800, 36);
    CHECK(rc == -1 && errno == ESRCH, "M2 ESRCH preserves rc=-1 and errno=ESRCH");
    CHECK(g_set_fail_total == 0 && g_last_err_no == 0 && g_last_err_pid == 0,
          "M2 ESRCH does not increment g_set_fail_total or populate g_last_err_*");

    /* 6.2 EPERM: increments g_set_fail_total and records g_last_err_* */
    g_mock_setprio_rc = -1;
    g_mock_setprio_errno = EPERM;
    rc = set_priority(8801, 36);
    CHECK(rc == -1 && errno == EPERM, "M2 EPERM preserves rc=-1 and errno=EPERM");
    CHECK(g_set_fail_total == 1 && g_last_err_no == EPERM &&
          g_last_err_pid == 8801 && g_last_err_target == 36,
          "M2 EPERM increments g_set_fail_total and records last error details");

    /* 6.3 Subsequent ESRCH does NOT increment total or overwrite prior EPERM details */
    g_mock_setprio_rc = -1;
    g_mock_setprio_errno = ESRCH;
    rc = set_priority(8802, 33);
    CHECK(rc == -1 && errno == ESRCH, "M2 subsequent ESRCH returns -1/ESRCH");
    CHECK(g_set_fail_total == 1 && g_last_err_no == EPERM &&
          g_last_err_pid == 8801 && g_last_err_target == 36,
          "M2 subsequent ESRCH leaves g_set_fail_total and prior EPERM untouched");

    /* 6.4 Slow-round caller skips JP_ERR FAIL log on ESRCH and logs JP_ERR on EPERM */
    const char *wx_dir = "/var/containers/Bundle/Application/WX88/WeChat.app";
    const char *wx_bin = "/var/containers/Bundle/Application/WX88/WeChat.app/WeChat";
    seed_bid_cache(wx_dir, "com.tencent.xin");
    g_nprotect = 1;
    snprintf(g_protect[0].frag, sizeof(g_protect[0].frag), "bid:com.tencent.xin");
    g_protect[0].target = 36;
    g_protect[0].is_bid = 1;
    g_protect[0].main_only = 0;

    const char *wx_bid = "com.tencent.xin";
    protected_entry_t plist[4];
    protected_entry_t dlist[4];
    int nplist = 0, ndlist = 0, protected_now = 0, slow_actions = 0, skip_flag = 0;
    int32_t cur = 20;

    test_logs_reset();
    g_loglevel = JP_LOG_INFO;
    g_mock_setprio_rc = -1;
    g_mock_setprio_errno = ESRCH;
    jp_slow_apply_cfg_rules(1, 8803, &cur, 0, wx_bin, &wx_bid, NULL,
                            &protected_now, plist, &nplist, dlist, &ndlist,
                            &slow_actions, &skip_flag);
    CHECK(test_logs_count_substr("FAIL errno=") == 0 && g_set_fail_total == 1,
          "M2 slow-round RAISE ESRCH emits no JP_ERR FAIL at JP_INFO");

    test_logs_reset();
    g_loglevel = JP_LOG_DEBUG;
    cur = 20;
    wx_bid = "com.tencent.xin";
    jp_slow_apply_cfg_rules(1, 8803, &cur, 0, wx_bin, &wx_bid, NULL,
                            &protected_now, plist, &nplist, dlist, &ndlist,
                            &slow_actions, &skip_flag);
    CHECK(test_logs_count_substr("skip=esrch") == 1 && test_logs_count_substr("FAIL errno=") == 0,
          "M2 slow-round RAISE ESRCH emits skip=esrch at JP_DEBUG");

    test_logs_reset();
    g_loglevel = JP_LOG_INFO;
    g_mock_setprio_rc = -1;
    g_mock_setprio_errno = EPERM;
    cur = 20;
    wx_bid = "com.tencent.xin";
    jp_slow_apply_cfg_rules(1, 8804, &cur, 0, wx_bin, &wx_bid, NULL,
                            &protected_now, plist, &nplist, dlist, &ndlist,
                            &slow_actions, &skip_flag);
    char exp_eperm[64];
    snprintf(exp_eperm, sizeof(exp_eperm), "FAIL errno=%d", EPERM);
    CHECK(test_logs_count_substr(exp_eperm) == 1 && g_set_fail_total == 2,
          "M2 slow-round RAISE EPERM emits JP_ERR FAIL and increments g_set_fail_total");

    printf("[6] v0.9.6 M2 set_priority ESRCH vs EPERM OK\n");
}

/* [7] task-20261224-02 regressions: PULSE_SKIP_CTRL DIAG_BASIC gate, memlimit errno=0/ESRCH/EPERM, _Atomic TSan */
typedef struct {
    _Atomic int stop;
    _Atomic int saw_stop_flag;
    _Atomic int reads;
} tsan_atomic_probe_t;

static void *tsan_atomic_reader_fn(void *arg) {
    tsan_atomic_probe_t *p = (tsan_atomic_probe_t *)arg;
    int iter = 0;
    while (!atomic_load_explicit(&p->stop, memory_order_acquire)) {
        int lvl = jp_loglevel_now();
        (void)lvl;
        JPLOG(JP_DEBUG, "TSAN_ATOMIC_PROBE iter=%d", iter);
        if (jp_pulse_stop_requested()) {
            atomic_store_explicit(&p->saw_stop_flag, 1, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&p->reads, 1, memory_order_relaxed);
        iter++;
    }
    return NULL;
}

static void test_task_20261224_02_regressions(void) {
    /* 7.1 PULSE_SKIP_CTRL DIAG_BASIC gate on cooldown_hit & daymax_hit */
    reset_env();
    {
        const char *app_dir = "/var/containers/Bundle/Application/CTRLG/CtrlGate.app";
        const char *app_bin = "/var/containers/Bundle/Application/CTRLG/CtrlGate.app/CtrlGate";
        const char *bid = "com.test.ctrlgate";
        seed_bid_cache(app_dir, bid);
        mock_set_proc(6301, 30, 0, app_bin, 400, 1700000100, 10, 63001);

        pulse_rule_t rule;
        memset(&rule, 0, sizeof(rule));
        rst_str_copy(rule.bid, sizeof(rule.bid), bid);
        rule.enabled = 1;
        rule.target_mb = 200;
        rule.n_min = 30;
        rule.daymax = 5;
        rule.delay_s = 5;

        pulse_app_state_t st;
        memset(&st, 0, sizeof(st));
        rst_str_copy(st.bid, sizeof(st.bid), bid);
        pulse_get_local_date_str(st.day_date, sizeof(st.day_date));
        st.tracked_pid = 6301;
        st.in_bg = 1;
        time_t now_mono = 60000;
        st.bg_start_mono = now_mono - 10;
        st.last_fg_seen_mono = now_mono - 10;
        st.first_bg_seen_mono = now_mono - 10;

        /* Subcase A: cooldown_hit */
        st.last_pulse_mono = now_mono - 60;
        st.day_count = 1;
        uint64_t fp = 0;
        int skip_ctrl = -1;

        atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
        CHECK(pulse_check_candidate(&rule, &st, 6301, 30, app_bin, now_mono, &fp, &skip_ctrl) == 0 &&
              skip_ctrl == 0,
              "7.1a cooldown_hit under DIAG_OFF sets skip_ctrl==0");

        atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
        skip_ctrl = -1;
        CHECK(pulse_check_candidate(&rule, &st, 6301, 30, app_bin, now_mono, &fp, &skip_ctrl) == 0 &&
              skip_ctrl == 1,
              "7.1a cooldown_hit under DIAG_BASIC sets skip_ctrl==1");

        atomic_store_explicit(&g_diag_level, DIAG_DETAILED, memory_order_release);
        skip_ctrl = -1;
        CHECK(pulse_check_candidate(&rule, &st, 6301, 30, app_bin, now_mono, &fp, &skip_ctrl) == 0 &&
              skip_ctrl == 1,
              "7.1a cooldown_hit under DIAG_DETAILED sets skip_ctrl==1");

        /* Subcase B: daymax_hit */
        st.last_pulse_mono = 0;
        st.day_count = rule.daymax;

        atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
        skip_ctrl = -1;
        CHECK(pulse_check_candidate(&rule, &st, 6301, 30, app_bin, now_mono, &fp, &skip_ctrl) == 0 &&
              skip_ctrl == 0,
              "7.1b daymax_hit under DIAG_OFF sets skip_ctrl==0");

        atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
        skip_ctrl = -1;
        CHECK(pulse_check_candidate(&rule, &st, 6301, 30, app_bin, now_mono, &fp, &skip_ctrl) == 0 &&
              skip_ctrl == 1,
              "7.1b daymax_hit under DIAG_BASIC sets skip_ctrl==1");

        atomic_store_explicit(&g_diag_level, DIAG_DETAILED, memory_order_release);
        skip_ctrl = -1;
        CHECK(pulse_check_candidate(&rule, &st, 6301, 30, app_bin, now_mono, &fp, &skip_ctrl) == 0 &&
              skip_ctrl == 1,
              "7.1b daymax_hit under DIAG_DETAILED sets skip_ctrl==1");

        atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    }

    /* 7.2 pulse_get/set_memlimit_props errno=0 & ESRCH/EPERM + pulse_do_restore early abort */
    reset_env();
    {
        g_mock_memlimit_enabled = 1;
        memorystatus_memlimit_properties_t props;
        memset(&props, 0, sizeof(props));

        /* Stale errno=ENOENT + failure without setting errno -> returns EIO (not ENOENT, not -1) */
        g_mock_memlimit_get_rc = -1;
        g_mock_memlimit_get_set_errno = 0;
        errno = ENOENT;
        int rc_get_stale = pulse_get_memlimit_props(6401, &props);
        CHECK(rc_get_stale == EIO, "7.2 get_memlimit_props clears stale errno and returns EIO");

        g_mock_memlimit_set_rc = -1;
        g_mock_memlimit_set_set_errno = 0;
        errno = ENOENT;
        int rc_set_stale = pulse_set_memlimit_props(6401, &props);
        CHECK(rc_set_stale == EIO, "7.2 set_memlimit_props clears stale errno and returns EIO");

        /* Exact ESRCH & EPERM propagation */
        g_mock_memlimit_get_set_errno = 1;
        g_mock_memlimit_get_errno = ESRCH;
        CHECK(pulse_get_memlimit_props(6401, &props) == ESRCH, "7.2 get_memlimit_props returns ESRCH");
        g_mock_memlimit_get_errno = EPERM;
        CHECK(pulse_get_memlimit_props(6401, &props) == EPERM, "7.2 get_memlimit_props returns EPERM");

        g_mock_memlimit_set_set_errno = 1;
        g_mock_memlimit_set_errno = ESRCH;
        CHECK(pulse_set_memlimit_props(6401, &props) == ESRCH, "7.2 set_memlimit_props returns ESRCH");
        g_mock_memlimit_set_errno = EPERM;
        CHECK(pulse_set_memlimit_props(6401, &props) == EPERM, "7.2 set_memlimit_props returns EPERM");

        /* pulse_do_restore() retry path: ESRCH and EPERM abort on attempt 0 (calls == 1) */
        const char *app_dir = "/var/containers/Bundle/Application/RSTMEM/RstMem.app";
        const char *app_bin = "/var/containers/Bundle/Application/RSTMEM/RstMem.app/RstMem";
        const char *bid = "com.test.rstmem";
        seed_bid_cache(app_dir, bid);
        mock_set_proc(6401, 30, 0, app_bin, 200, 1700000200, 20, 64001);
        g_mock_memlimit_props.memlimit_active = 2048;
        g_mock_memlimit_props.memlimit_active_attr = 0;
        g_mock_memlimit_props.memlimit_inactive = 500;
        g_mock_memlimit_props.memlimit_inactive_attr = 0;
        g_mock_memlimit_get_rc = 0;
        g_mock_memlimit_get_errno = 0;

        /* ESRCH on set inside retry loop -> stops immediately (set_calls == 1) */
        test_logs_reset();
        jp_loglevel_set(JP_LOG_INFO);
        g_mock_memlimit_set_rc = -1;
        g_mock_memlimit_set_set_errno = 1;
        g_mock_memlimit_set_errno = ESRCH;
        g_mock_memlimit_set_calls = 0;
        char verdict[64] = {0};
        int r1 = pulse_do_restore(6401, bid, verdict, sizeof(verdict));
        CHECK(r1 == 1 && strcmp(verdict, "RESTORE_FAILED") == 0,
              "7.2 pulse_do_restore ESRCH returns RESTORE_FAILED");
        CHECK(g_mock_memlimit_set_calls == 1,
              "7.2 pulse_do_restore ESRCH breaks immediately after 1 attempt");
        char exp_esrch[64];
        snprintf(exp_esrch, sizeof(exp_esrch), "err=%d(esrch)", ESRCH);
        CHECK(test_logs_count_substr(exp_esrch) == 1,
              "7.2 pulse_do_restore ESRCH logs err=ESRCH(esrch)");

        /* EPERM on set inside retry loop -> stops immediately (set_calls == 1) & logs at JP_WARN */
        test_logs_reset();
        jp_loglevel_set(JP_LOG_WARN);
        g_mock_memlimit_set_rc = -1;
        g_mock_memlimit_set_set_errno = 1;
        g_mock_memlimit_set_errno = EPERM;
        g_mock_memlimit_set_calls = 0;
        verdict[0] = '\0';
        int r2 = pulse_do_restore(6401, bid, verdict, sizeof(verdict));
        CHECK(r2 == 1 && strcmp(verdict, "RESTORE_FAILED") == 0,
              "7.2 pulse_do_restore EPERM returns RESTORE_FAILED");
        CHECK(g_mock_memlimit_set_calls == 1,
              "7.2 pulse_do_restore EPERM breaks immediately after 1 attempt");
        char exp_eperm[64];
        snprintf(exp_eperm, sizeof(exp_eperm), "err=%d(eperm)", EPERM);
        CHECK(test_logs_count_substr("RESTORE_FAILED app=com.test.rstmem pid=6401 reason=retry") == 1 &&
              test_logs_count_substr(exp_eperm) == 1,
              "7.2 pulse_do_restore EPERM logs JP_WARN diagnostic with err=EPERM(eperm)");

        g_mock_memlimit_enabled = 0;
        jp_loglevel_set(JP_LOG_INFO);
    }

    /* 7.3 TSan concurrency test for _Atomic g_loglevel & g_pulse_stop_requested */
    reset_env();
    {
        tsan_atomic_probe_t probe = { .stop = 0, .saw_stop_flag = 0, .reads = 0 };
        pthread_t th;
        CHECK(pthread_create(&th, NULL, tsan_atomic_reader_fn, &probe) == 0,
              "7.3 spawn atomic reader thread");
        const int lvls[4] = { JP_LOG_OFF, JP_LOG_WARN, JP_LOG_INFO, JP_LOG_DEBUG };
        for (int i = 0; i < 2000; i++) {
            jp_loglevel_set(lvls[i & 3]);
            atomic_store_explicit(&g_pulse_stop_requested, (i & 1), memory_order_release);
            if ((i % 200) == 0) {
                struct timespec ts = { 0, 50000L };
                nanosleep(&ts, NULL);
            }
        }
        atomic_store_explicit(&g_pulse_stop_requested, 1, memory_order_release);
        struct timespec ts_fin = { 0, 200000L };
        nanosleep(&ts_fin, NULL);
        atomic_store_explicit(&probe.stop, 1, memory_order_release);
        pthread_join(th, NULL);
        CHECK(atomic_load_explicit(&probe.reads, memory_order_relaxed) > 0,
              "7.3 concurrent reader performed atomic reads");
        CHECK(atomic_load_explicit(&probe.saw_stop_flag, memory_order_relaxed) == 1,
              "7.3 concurrent reader observed g_pulse_stop_requested==1");
        atomic_store_explicit(&g_pulse_stop_requested, 0, memory_order_release);
        jp_loglevel_set(JP_LOG_INFO);
    }

    printf("[7] task-20261224-02 PULSE_SKIP_CTRL DIAG gate, memlimit errno/ESRCH/EPERM, _Atomic TSan OK\n");
}

/* [8] task-20261226-01 UI bleeding-stop pack #1 static regression anchors */
static void test_ui_bleeding_stop_anchors(void) {
    char *svh = read_repo_file("src/app/JPSharedViews.h");
    char *svm = read_repo_file("src/app/JPSharedViews.m");
    char *mtm = read_repo_file("src/app/JPMainTabVC.m");
    char *rpm = read_repo_file("src/app/JPRestartPulseTabVC.m");
    char *bm  = read_repo_file("src/app/JPBgKillTabVC.m");
    CHECK(svh && svm && mtm && rpm && bm, "8.0 read UI bleeding-stop source files");
    if (svh && svm && mtm && rpm && bm) {
        /* Item 1: two-line wrapping rule cards (JPPulseRuleCardView & JPRuleCardView) */
        const char *pc_beg = strstr(rpm, "@implementation JPPulseRuleCardView");
        const char *pc_end = pc_beg ? strstr(pc_beg, "@end") : NULL;
        CHECK(pc_beg && pc_end &&
              range_has(pc_beg, pc_end, "self.paramLabel.numberOfLines = 0;") &&
              range_has(pc_beg, pc_end, "self.statusLabel.numberOfLines = 0;") &&
              range_has(pc_beg, pc_end, "NSLineBreakByWordWrapping") &&
              range_has(pc_beg, pc_end, "目标 %ld MB · 等待 %ld 秒\\n%@ · 每天 %ld 次") &&
              range_has(pc_beg, pc_end, "[self.paramLabel.trailingAnchor constraintEqualToAnchor:self.toggleSwitch.leadingAnchor constant:-10]") &&
              range_has(pc_beg, pc_end, "[self.statusLabel.trailingAnchor constraintEqualToAnchor:self.toggleSwitch.leadingAnchor constant:-10]") &&
              !range_has(pc_beg, pc_end, "self.paramLabel.numberOfLines = 1;") &&
              !range_has(pc_beg, pc_end, "self.statusLabel.numberOfLines = 1;"),
              "8.1 JPPulseRuleCardView wraps paramLabel & statusLabel onto two lines without truncation");

        const char *rc_beg = strstr(svm, "@implementation JPRuleCardView");
        const char *rc_end = rc_beg ? strstr(rc_beg, "@end") : NULL;
        CHECK(rc_beg && rc_end &&
              range_has(rc_beg, rc_end, "self.pathLabel.numberOfLines = 0;") &&
              range_has(rc_beg, rc_end, "self.statusLabel.numberOfLines = 0;") &&
              range_has(rc_beg, rc_end, "NSLineBreakByWordWrapping") &&
              range_has(rc_beg, rc_end, "[self.pathLabel.trailingAnchor constraintEqualToAnchor:self.bandLabel.leadingAnchor constant:-8]") &&
              range_has(rc_beg, rc_end, "[self.statusLabel.trailingAnchor constraintEqualToAnchor:self.bandLabel.leadingAnchor constant:-8]") &&
              !range_has(rc_beg, rc_end, "self.statusLabel.numberOfLines = 1;"),
              "8.2 JPRuleCardView wraps pathLabel & statusLabel without single-line truncation");

        /* Item 2: Tab 3 disabled card preserves param summary and shows disabled status on statusLabel */
        const char *bk_beg = strstr(bm, "@implementation JPBgKillRuleCardView");
        const char *bk_end = bk_beg ? strstr(bk_beg, "@end") : NULL;
        const char *dis_beg = (bk_beg && bk_end) ? strstr(bk_beg, "else if (!self.rule.isEnabled)") : NULL;
        const char *dis_end = (dis_beg && dis_beg < bk_end) ? strstr(dis_beg, "} else {") : NULL;
        CHECK(bk_beg && bk_end && dis_beg && dis_end && dis_end < bk_end &&
              range_has(dis_beg, dis_end, "self.paramLabel.text = paramText;") &&
              range_has(dis_beg, dis_end, "已停用 · 今日 %ld 次") &&
              strstr(bm, "self.paramLabel.text = @\"未启用\";") == NULL,
              "8.3 JPBgKillRuleCardView preserves paramText when disabled and never overwrites with 未启用");

        /* Item 3: 44x44 hit targets (JPExpandHitButton + anti-passthrough + AutoLayout >=44pt) */
        CHECK(strstr(svh, "@interface JPExpandHitButton : UIButton") != NULL &&
              strstr(svh, "+ (instancetype)systemButton44;") != NULL,
              "8.4 JPSharedViews.h declares JPExpandHitButton and +systemButton44");
        const char *eh_beg = strstr(svm, "@implementation JPExpandHitButton");
        const char *eh_end = eh_beg ? strstr(eh_beg, "@end") : NULL;
        CHECK(eh_beg && eh_end &&
              range_has(eh_beg, eh_end, "pointInside:(CGPoint)point withEvent:(UIEvent *)event"),
              "8.5 JPSharedViews.m implements JPExpandHitButton pointInside:withEvent:");

        const char *bku_beg = strstr(bm, "@implementation JPBgKillUnknownLineCardView");
        const char *bku_end = bku_beg ? strstr(bku_beg, "@end") : NULL;
        const char *rru_beg = strstr(rpm, "@implementation JPRestartUnknownLineCardView");
        const char *rru_end = rru_beg ? strstr(rru_beg, "@end") : NULL;
        const char *ppu_beg = strstr(rpm, "@implementation JPPulseUnknownLineCardView");
        const char *ppu_end = ppu_beg ? strstr(ppu_beg, "@end") : NULL;
        CHECK(rc_beg && rc_end &&
              range_has(rc_beg, rc_end, "self.deleteButton = [JPExpandHitButton systemButton44];") &&
              bku_beg && bku_end &&
              range_has(bku_beg, bku_end, "self.deleteButton = [JPExpandHitButton systemButton44];") &&
              rru_beg && rru_end &&
              range_has(rru_beg, rru_end, "self.deleteButton = [JPExpandHitButton systemButton44];") &&
              ppu_beg && ppu_end &&
              range_has(ppu_beg, ppu_end, "self.deleteButton = [JPExpandHitButton systemButton44];"),
              "8.6 all 4 delete buttons use [JPExpandHitButton systemButton44]");

        CHECK(rc_beg && rc_end &&
              range_has(rc_beg, rc_end, "gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer shouldReceiveTouch:(UITouch *)touch") &&
              range_has(rc_beg, rc_end, "[self.deleteButton pointInside:") &&
              !range_has(rc_beg, rc_end, "CGRectContainsPoint(self.deleteButton.frame,") &&
              rru_beg && rru_end &&
              range_has(rru_beg, rru_end, "gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer shouldReceiveTouch:(UITouch *)touch") &&
              range_has(rru_beg, rru_end, "[self.deleteButton pointInside:") &&
              !range_has(rru_beg, rru_end, "CGRectContainsPoint(self.deleteButton.frame,"),
              "8.7 JPRuleCardView & JPRestartUnknownLineCardView guard tap gesture against expanded deleteButton hit area");

        CHECK(strstr(mtm, "UIButton *minusBtn = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(mtm, "UIButton *plusBtn = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(mtm, "self.slcSettingsButton = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(mtm, "[self.slcSettingsButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(mtm, "slcBtnMinH.priority = 999;") != NULL &&
              strstr(mtm, "[self.versionWarningBanner.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(mtm, "warnMinH.priority = 999;") != NULL &&
              strstr(mtm, "UIButton *repoButton = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(mtm, "UIButton *logButton = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(mtm, "[repoButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(mtm, "[logButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL,
              "8.8 JPMainTabVC.m upgrades minus/plus/slcSettings/repo/log buttons and versionWarningBanner to >=44pt");

        CHECK(strstr(svm, "self.killedStatsEntryButton = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(svm, "[self.killedStatsEntryButton.heightAnchor constraintEqualToConstant:44]") != NULL &&
              strstr(svm, "[self.killedStatsEntryButton.heightAnchor constraintEqualToConstant:30]") == NULL &&
              strstr(svm, "UIButton *manualBtn = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(svm, "[manualBtn.widthAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(svm, "[manualBtn.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(svm, "self.levelButton = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(svm, "[self.levelButton.widthAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(svm, "[self.levelButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL,
              "8.9 JPSharedViews.m upgrades killedStatsEntryButton/manualBtn/levelButton to >=44pt");

        CHECK(strstr(rpm, "self.diagLevelButton = [JPExpandHitButton systemButton44];") != NULL &&
              strstr(rpm, "[self.diagLevelButton.widthAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(rpm, "[self.diagLevelButton.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(rpm, "[self.versionWarningBanner.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(rpm, "warnMinH.priority = 999;") != NULL,
              "8.10 JPRestartPulseTabVC.m upgrades diagLevelButton & versionWarningBanner to >=44pt");

        CHECK(strstr(bm, "[self.versionWarningBanner.heightAnchor constraintGreaterThanOrEqualToConstant:44]") != NULL &&
              strstr(bm, "warnMinH.priority = 999;") != NULL,
              "8.11 JPBgKillTabVC.m upgrades versionWarningBanner to >=44pt with priority 999");

        /* Item 4: remove 0.5 -> 1.0 flicker animations */
        const char *pt_beg = NULL, *pt_end = NULL;
        CHECK(fn_slice(svm, "- (void)protectedColumnTapped {", &pt_beg, &pt_end) &&
              !range_has(pt_beg, pt_end, "animateWithDuration") &&
              !range_has(pt_beg, pt_end, "alpha = 0.5") &&
              range_has(pt_beg, pt_end, "self.onTapProtected()"),
              "8.12 JPStatusCardView -protectedColumnTapped has no 0.5 flicker animation and keeps callback");

        const char *sc_beg = NULL, *sc_end = NULL;
        CHECK(fn_slice(mtm, "- (void)scrollToKilledStatsCard {", &sc_beg, &sc_end) &&
              !range_has(sc_beg, sc_end, "animateWithDuration") &&
              !range_has(sc_beg, sc_end, "alpha = 0.5") &&
              range_has(sc_beg, sc_end, "scrollRectToVisible:rect animated:YES"),
              "8.13 MainViewController -scrollToKilledStatsCard has no 0.5 flicker animation and keeps scroll");
    }
    free(svh); free(svm); free(mtm); free(rpm); free(bm);
    printf("[8] task-20261226-01 UI bleeding-stop pack #1 static anchors OK\n");
}

int main(void) {
    test_item1_post_restore_yield();
    test_item2_daytime_wake_and_scan();
    test_item3_restart_sm_wait();
    test_optb_bgkill_nofreeze();
    test_v095_source_anchors();
    test_v096_m2_set_priority();
    test_task_20261224_02_regressions();
    test_ui_bleeding_stop_anchors();

    unlink(CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    rmdir(CONFIG_DIR);

    if (g_fail != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL V0.9.5 CHANGES TESTS OK\n");
    return 0;
}
