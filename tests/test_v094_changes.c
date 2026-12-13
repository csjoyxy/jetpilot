/* test_v094_changes.c — v0.9.4 / Build 41 regression suite (white-box #include "jetpilotd.c").
 *
 * Covers:
 *   [1] A1: bgkill_load_config() global kill_frozen=0|1 parsing, default 0 when absent/omitted,
 *           duplicate/invalid/extra-token rejection -> cfg_bad++ & fallback 0,
 *           toggle resets frozen_skip_logged, bgkill_round() outer frozen gate with one-shot
 *           JP_INFO skip=frozen log, re-arm after reset, kill_frozen=1 allowing idle frozen,
 *           and asserted band-75 still blocked even when kill_frozen=1.
 *   [2] B1: source-slice assertions for demote_applied cleanup ordering (never removing prev
 *           before set_priority) and slow-round fallback applied_remove(pid) when unmatched.
 *   [3] B2: jp_is_frozen_band() matrix + real fast_reassert_one() skipping demote on frozen 75
 *           while updating sys_band=75, negative controls for unfrozen demote and frozen protect.
 *   [4] B3: real flock() contention via fork() + pipe sync for jp_flock_ex_nb_retry()
 *           (retry succeeds after peer releases; times out with EWOULDBLOCK/EAGAIN if held).
 *   [5] B4: load_config() protect mainonly=1/0, omitted band (defaults 90), CRLF & inline '#',
 *           path_matches() reusing memp_is_main_app_binary() against PlugIns/Extensions/XPCServices,
 *           and rules_changed=1 when toggling mainonly only (no debug 24h extension or re-enable).
 *   [6] App-side static source anchors across JPModels.{h,m}, JPBgKillTabVC.{h,m},
 *       JPMainTabVC.{h,m}, and JPSharedViews.m.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define JP_TEST_LOG_SINK 1

static int   g_mock_kill_calls = 0;
static pid_t g_mock_kill_last_pid = 0;
static int   g_mock_kill_last_sig = 0;

static int jp_test_kill(pid_t pid, int sig) {
    g_mock_kill_calls++;
    g_mock_kill_last_pid = pid;
    g_mock_kill_last_sig = sig;
    return 0;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define main jp_daemon_main
#define kill(p, s) jp_test_kill((p), (s))
#include "jetpilotd.c"
#undef kill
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

static int test_logs_count_substr(const char *needle) {
    int cnt = 0;
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (strstr(g_test_logs[i], needle) != NULL) cnt++;
    }
    pthread_mutex_unlock(&s_log_mutex);
    return cnt;
}

/* ---- Controllable Darwin/libproc link stubs ---- */
static pid_t       g_mock_pidpath_pid = 0;
static const char *g_mock_pidpath_str = NULL;
static uint64_t    g_mock_fp_bytes = 80ULL * 1024ULL * 1024ULL;

static pid_t    g_mock_single_pid = 0;
static int32_t  g_mock_single_prio = 0;
static uint32_t g_mock_single_state = 0;

static int     g_mock_set_rc = 0;
static int     g_mock_set_calls = 0;
static pid_t   g_mock_set_last_pid = 0;
static int32_t g_mock_set_last_band = 0;

static memorystatus_priority_entry_t g_mock_full_list[16];
static int                           g_mock_full_count = 0;

int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
    if (buffer && buffersize > 0) {
        ((char *)buffer)[0] = '\0';
        if (g_mock_pidpath_pid > 0 && pid == (int)g_mock_pidpath_pid && g_mock_pidpath_str) {
            int n = snprintf((char *)buffer, buffersize, "%s", g_mock_pidpath_str);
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
    (void)pid; (void)flavor;
    if (buffer) {
        struct rusage_info_v4 *ri = (struct rusage_info_v4 *)buffer;
        memset(ri, 0, sizeof(*ri));
        ri->ri_phys_footprint = g_mock_fp_bytes;
    }
    return 0;
}

int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)flags;
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST && pid > 0) {
        if (g_mock_single_pid > 0 && pid == (int32_t)g_mock_single_pid &&
            buffer && buffersize == sizeof(memorystatus_priority_entry_t)) {
            memorystatus_priority_entry_t *pe = (memorystatus_priority_entry_t *)buffer;
            memset(pe, 0, sizeof(*pe));
            pe->pid = pid;
            pe->priority = g_mock_single_prio;
            pe->state = g_mock_single_state;
            return (int)sizeof(*pe);
        }
        errno = ESRCH;
        return -1;
    }
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST && pid == 0 && g_mock_full_count > 0) {
        size_t need = (size_t)g_mock_full_count * sizeof(memorystatus_priority_entry_t);
        if (!buffer || buffersize == 0) {
            return (int)need;
        }
        if (buffersize < need) need = buffersize;
        memcpy(buffer, g_mock_full_list, need);
        return (int)need;
    }
    if (command == MEMORYSTATUS_CMD_SET_PRIORITY_PROPERTIES && buffer &&
        buffersize == sizeof(memorystatus_priority_properties_t)) {
        const memorystatus_priority_properties_t *props =
            (const memorystatus_priority_properties_t *)buffer;
        g_mock_set_calls++;
        g_mock_set_last_pid = (pid_t)pid;
        g_mock_set_last_band = props->priority;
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

/* ---- Assertion & file helpers ---- */
static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_fail++; \
    } \
} while (0)

static void write_file_atomic_with_mtime(const char *path, const char *content, time_t mtime_sec) {
    static int seq = 0;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.t.%d.%d", path, (int)getpid(), ++seq);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0, "open temp file");
    if (fd >= 0) {
        size_t len = strlen(content);
        ssize_t w = write(fd, content, len);
        CHECK(w == (ssize_t)len, "write temp file");
        close(fd);
        if (mtime_sec > 0) {
            struct timespec ts[2];
            ts[0].tv_sec = mtime_sec; ts[0].tv_nsec = 0;
            ts[1].tv_sec = mtime_sec; ts[1].tv_nsec = 0;
            CHECK(utimensat(AT_FDCWD, tmp, ts, 0) == 0, "utimensat temp file");
        }
        CHECK(rename(tmp, path) == 0, "rename temp file");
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

static void reset_env(void) {
    mkdir(CONFIG_DIR, 0755);
    unlink(CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);

    memset(&s_config_stamp, 0, sizeof(s_config_stamp));
    memset(&s_bgkill_cfg_stamp, 0, sizeof(s_bgkill_cfg_stamp));
    g_config_missing = 0;
    g_config_ever_loaded = 0;
    g_config_stop_requested = 0;
    memset(g_protect, 0, sizeof(g_protect));
    memset(g_demote, 0, sizeof(g_demote));
    g_nprotect = 0;
    g_ndemote = 0;
    g_has_bid_rules = 0;
    g_loglevel = JP_LOG_INFO;
    g_loglevel_debug_since = 0;
    g_loglevel_auto_fallback = 0;

    g_nbgkill_rules = 0;
    g_nbgkill_rule_states = 0;
    g_bgkill_master = 1;
    g_bgkill_bandgate = 1;
    g_bgkill_kill_frozen = 0;
    g_bgkill_cfg_file_absent = 1;
    g_bgkill_cfg_bad_count = 0;

    g_napplied = 0;
    g_rst_sm.state = RST_STATE_IDLE;
    atomic_store_explicit(&g_pulse_in_progress, 0, memory_order_release);
    atomic_store_explicit(&g_pulse_current_pid, 0, memory_order_release);
    s_napp_procs = -1;
    s_app_proc_epoch = 0;
    s_round_epoch = 1;

    g_mock_kill_calls = 0;
    g_mock_kill_last_pid = 0;
    g_mock_kill_last_sig = 0;
    g_mock_set_rc = 0;
    g_mock_set_calls = 0;
    g_mock_set_last_pid = 0;
    g_mock_set_last_band = 0;
    memset(g_mock_full_list, 0, sizeof(g_mock_full_list));
    g_mock_full_count = 0;
    g_mock_pidpath_pid = 0;
    g_mock_pidpath_str = NULL;
    g_mock_single_pid = 0;
    g_mock_single_prio = 0;
    g_mock_single_state = 0;
    g_mock_fp_bytes = 80ULL * 1024ULL * 1024ULL;
    test_logs_reset();
}

static void seed_bgkill_frozen_proc(const char *bid, pid_t pid, const char *path,
                                    int32_t band, uint32_t state) {
    struct timespec ts_mono;
    clock_gettime(CLOCK_MONOTONIC, &ts_mono);
    time_t now_wall = time(NULL);
    struct tm tm_now;
    localtime_r(&now_wall, &tm_now);

    s_round_epoch++;
    s_app_proc_epoch = s_round_epoch;
    s_napp_procs = 1;
    memset(&s_app_procs[0], 0, sizeof(s_app_procs[0]));
    s_app_procs[0].pid = pid;
    s_app_procs[0].priority = band;
    s_app_procs[0].state = state;
    snprintf(s_app_procs[0].path, sizeof(s_app_procs[0].path), "%s", path);
    snprintf(s_app_procs[0].bid, sizeof(s_app_procs[0].bid), "%s", bid);

    g_mock_pidpath_pid = pid;
    g_mock_pidpath_str = path;
    g_mock_single_pid = pid;
    g_mock_single_prio = band;
    g_mock_single_state = state;

    bgkill_rule_state_t *st = bgkill_get_rule_state(bid);
    CHECK(st != NULL, "seed bgkill_get_rule_state");
    if (st) {
        st->tracked_pid = pid;
        st->ever_fg = 1;
        st->prewarm_hold = 0;
        st->prewarm_logged = 0;
        st->in_bg = 1;
        st->bg_start_mono = ts_mono.tv_sec - 700;
        st->bg_rounds = 3;
        st->today_count = 0;
        st->today_y = tm_now.tm_year + 1900;
        st->today_m = tm_now.tm_mon + 1;
        st->today_d = tm_now.tm_mday;
    }
}

/* [1] A1: bgkill global kill_frozen=0|1 parsing & outer gate */
static void test_a1_bgkill_kill_frozen(void) {
    reset_env();

    /* Absent file keeps default 0 */
    g_bgkill_kill_frozen = 1;
    CHECK(bgkill_load_config() == -1, "absent bgkill.txt returns -1");
    CHECK(g_bgkill_kill_frozen == 0, "absent bgkill.txt resets kill_frozen to 0");

    /* Omitted directive defaults to 0 */
    write_file_atomic_with_mtime(BGKILL_CONFIG_PATH,
        "global on\n"
        "bid:com.demo.app on min=10 max=5\n", 0);
    CHECK(bgkill_load_config() == 0 && g_bgkill_cfg_bad_count == 0, "load bgkill without kill_frozen");
    CHECK(g_bgkill_kill_frozen == 0, "omitted kill_frozen defaults to 0");

    /* Status output reflects kill_frozen */
    char *sbuf = NULL;
    size_t slen = 0;
    FILE *sm = open_memstream(&sbuf, &slen);
    CHECK(sm != NULL, "open_memstream for bgkill_write_status");
    if (sm) {
        bgkill_write_status(sm);
        fclose(sm);
        CHECK(sbuf && strstr(sbuf, "bgkill_kill_frozen=off\n") != NULL, "status emits bgkill_kill_frozen=off");
        free(sbuf);
    }

    /* bgkill_round() skips idle frozen band-75 when kill_frozen=0 and emits one-shot JP_INFO log */
    const char *app_path = "/var/containers/Bundle/Application/1111/Demo.app/Demo";
    const uint32_t idle_frozen = JP_MEMSTAT_SUSPENDED | JP_MEMSTAT_FROZEN;
    memorystatus_priority_entry_t list[1];
    memset(list, 0, sizeof(list));
    list[0].pid = 4242;
    list[0].priority = BAND_FREEZER;
    list[0].state = idle_frozen;

    g_loglevel = JP_LOG_INFO;
    test_logs_reset();
    seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    bgkill_rule_state_t *st = bgkill_get_rule_state("com.demo.app");
    CHECK(g_mock_kill_calls == 0, "kill_frozen=0 blocks SIGKILL on idle frozen 75");
    CHECK(st && st->in_bg == 0 && st->bg_start_mono == 0 && st->bg_rounds == 0,
          "kill_frozen=0 clears bg timer fields");
    CHECK(st && st->frozen_skip_logged == 1, "kill_frozen=0 latches frozen_skip_logged");
    CHECK(test_logs_count_substr("skip=frozen pid=4242 bid=com.demo.app") == 1,
          "kill_frozen=0 emits skip=frozen once at JP_INFO");

    /* Second maturity while still latched must not duplicate log */
    seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 0, "second round still blocked");
    CHECK(test_logs_count_substr("skip=frozen pid=4242 bid=com.demo.app") == 1,
          "second frozen skip suppressed while latched");

    /* Reset via band != 75 skip re-arms frozen_skip_logged */
    seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, 40, JP_MEMSTAT_SUSPENDED);
    list[0].priority = 40;
    list[0].state = JP_MEMSTAT_SUSPENDED;
    bgkill_round(list, 1);
    CHECK(st && st->frozen_skip_logged == 0, "leaving band 75 resets frozen_skip_logged");

    seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
    list[0].priority = BAND_FREEZER;
    list[0].state = idle_frozen;
    bgkill_round(list, 1);
    CHECK(test_logs_count_substr("skip=frozen pid=4242 bid=com.demo.app") == 2,
          "re-entering frozen 75 logs skip=frozen again after reset");

    /* Enable kill_frozen=1 -> resets frozen_skip_logged and logs change */
    test_logs_reset();
    write_file_atomic_with_mtime(BGKILL_CONFIG_PATH,
        "global on\n"
        "kill_frozen=1\n"
        "bid:com.demo.app on min=10 max=5\n", 0);
    CHECK(bgkill_load_config() == 0 && g_bgkill_cfg_bad_count == 0, "load kill_frozen=1");
    CHECK(g_bgkill_kill_frozen == 1, "kill_frozen toggled on");
    CHECK(st && st->frozen_skip_logged == 0, "toggling kill_frozen clears frozen_skip_logged");
    CHECK(test_logs_count_substr("kill_frozen=on") == 1, "toggle logs kill_frozen=on");

    /* Asserted band-75 must still be blocked even when kill_frozen=1 */
    const uint32_t asserted_frozen = idle_frozen | JP_MEMSTAT_ASSERTION;
    list[0].priority = BAND_FREEZER;
    list[0].state = asserted_frozen;
    seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, asserted_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 0, "kill_frozen=1 still blocks asserted band-75");

    /* Idle frozen band-75 is allowed when kill_frozen=1 */
    list[0].priority = BAND_FREEZER;
    list[0].state = idle_frozen;
    seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 1 && g_mock_kill_last_pid == 4242 && g_mock_kill_last_sig == SIGKILL,
          "kill_frozen=1 allows SIGKILL on idle frozen 75");

    /* P1-1: protect 75 / orig 30 applied entry (jp_natural_band returns 30) must NOT bypass kill_frozen=0 */
    g_mock_kill_calls = 0;
    g_napplied = 0;
    g_bgkill_bandgate = 1;
    g_bgkill_kill_frozen = 0;
    applied_set_ex(4243, BAND_FREEZER, BAND_BACKGROUND);
    applied_fill_identity(applied_find(4243), app_path, "bid:com.demo.app", BAND_FREEZER, 0, "com.demo.app");
    CHECK(jp_natural_band(4243, BAND_FREEZER) == BAND_BACKGROUND,
          "P1-1 precondition: jp_natural_band falls back to orig=30");
    list[0].pid = 4243;
    list[0].priority = BAND_FREEZER;
    list[0].state = idle_frozen;
    test_logs_reset();
    seed_bgkill_frozen_proc("com.demo.app", 4243, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    st = bgkill_get_rule_state("com.demo.app");
    CHECK(g_mock_kill_calls == 0, "P1-1 kill_frozen=0 blocks frozen protect-75/orig-30 proc");
    CHECK(st && st->frozen_skip_logged == 1, "P1-1 latches frozen_skip_logged for protect-75/orig-30");
    CHECK(test_logs_count_substr("skip=frozen pid=4243 bid=com.demo.app") == 1,
          "P1-1 emits skip=frozen once for pid 4243");
    /* Second maturity while still frozen at cur=75 (main_nat=30) must remain latched */
    seed_bgkill_frozen_proc("com.demo.app", 4243, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 0 && test_logs_count_substr("skip=frozen pid=4243 bid=com.demo.app") == 1,
          "P1-1 keeps frozen_skip_logged latched when cur=75 frozen despite main_nat=30");
    /* Enabling kill_frozen=1 kills pid 4243 */
    g_bgkill_kill_frozen = 1;
    seed_bgkill_frozen_proc("com.demo.app", 4243, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 1 && g_mock_kill_last_pid == 4243,
          "P1-1 kill_frozen=1 allows SIGKILL on frozen protect-75/orig-30 proc");

    /* P1-1: protect 90 / orig 30 applied entry carrying JP_MEMSTAT_FROZEN must also honor kill_frozen=0 */
    g_mock_kill_calls = 0;
    g_napplied = 0;
    g_bgkill_bandgate = 1;
    g_bgkill_kill_frozen = 0;
    applied_set_ex(4246, BAND_PROTECT_DEFAULT, BAND_BACKGROUND);
    applied_fill_identity(applied_find(4246), app_path, "bid:com.demo.app", BAND_PROTECT_DEFAULT, 0, "com.demo.app");
    CHECK(jp_natural_band(4246, BAND_PROTECT_DEFAULT) == BAND_BACKGROUND,
          "P1-1 protect-90 precondition: jp_natural_band falls back to orig=30");
    list[0].pid = 4246;
    list[0].priority = BAND_PROTECT_DEFAULT;
    list[0].state = idle_frozen;
    test_logs_reset();
    seed_bgkill_frozen_proc("com.demo.app", 4246, app_path, BAND_PROTECT_DEFAULT, idle_frozen);
    bgkill_round(list, 1);
    st = bgkill_get_rule_state("com.demo.app");
    CHECK(g_mock_kill_calls == 0 && st && st->frozen_skip_logged == 1 &&
          test_logs_count_substr("skip=frozen pid=4246 bid=com.demo.app") == 1,
          "P1-1 kill_frozen=0 blocks frozen protect-90/orig-30 proc and logs once");
    seed_bgkill_frozen_proc("com.demo.app", 4246, app_path, BAND_PROTECT_DEFAULT, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 0 && test_logs_count_substr("skip=frozen pid=4246 bid=com.demo.app") == 1,
          "P1-1 keeps frozen_skip_logged latched for frozen protect-90/orig-30 proc");
    /* Unfrozen protect-90/orig-30 (Suspended only) is NOT blocked by kill_frozen=0 */
    applied_set_ex(4247, BAND_PROTECT_DEFAULT, BAND_BACKGROUND);
    applied_fill_identity(applied_find(4247), app_path, "bid:com.demo.app", BAND_PROTECT_DEFAULT, 0, "com.demo.app");
    list[0].pid = 4247;
    list[0].priority = BAND_PROTECT_DEFAULT;
    list[0].state = JP_MEMSTAT_SUSPENDED;
    seed_bgkill_frozen_proc("com.demo.app", 4247, app_path, BAND_PROTECT_DEFAULT, JP_MEMSTAT_SUSPENDED);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 1 && g_mock_kill_last_pid == 4247,
          "P1-1 kill_frozen=0 allows unfrozen protect-90/orig-30 proc");
    /* Enabling kill_frozen=1 kills frozen protect-90/orig-30 proc */
    g_bgkill_kill_frozen = 1;
    list[0].pid = 4246;
    list[0].priority = BAND_PROTECT_DEFAULT;
    list[0].state = idle_frozen;
    seed_bgkill_frozen_proc("com.demo.app", 4246, app_path, BAND_PROTECT_DEFAULT, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 2 && g_mock_kill_last_pid == 4246,
          "P1-1 kill_frozen=1 allows SIGKILL on frozen protect-90/orig-30 proc");

    /* P1-1: bandgate=0 still honors kill_frozen=0 for actually frozen band-75 */
    g_napplied = 0;
    g_bgkill_bandgate = 0;
    g_bgkill_kill_frozen = 0;
    g_mock_kill_calls = 0;
    list[0].pid = 4244;
    list[0].priority = BAND_FREEZER;
    list[0].state = idle_frozen;
    seed_bgkill_frozen_proc("com.demo.app", 4244, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 0, "P1-1 bandgate=0 still blocks frozen band-75 when kill_frozen=0");
    /* bandgate=0 + kill_frozen=0 does not block unfrozen band-75 */
    list[0].state = 0;
    seed_bgkill_frozen_proc("com.demo.app", 4244, app_path, BAND_FREEZER, 0);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 1 && g_mock_kill_last_pid == 4244,
          "P1-1 bandgate=0 allows unfrozen band-75 when kill_frozen=0");
    /* bandgate=0 + kill_frozen=1 allows frozen band-75 */
    g_bgkill_kill_frozen = 1;
    list[0].pid = 4245;
    list[0].state = idle_frozen;
    seed_bgkill_frozen_proc("com.demo.app", 4245, app_path, BAND_FREEZER, idle_frozen);
    bgkill_round(list, 1);
    CHECK(g_mock_kill_calls == 2 && g_mock_kill_last_pid == 4245,
          "P1-1 bandgate=0 allows frozen band-75 when kill_frozen=1");
    g_bgkill_bandgate = 1;
    g_bgkill_kill_frozen = 0;

    /* P2-1: frozen_skip_logged resets across sub-min drop, is_fg_screen, recheck fail/elevated, asserted band-75 */
    {
        struct timespec ts_now;
        clock_gettime(CLOCK_MONOTONIC, &ts_now);
        st = bgkill_get_rule_state("com.demo.app");
        list[0].pid = 4242;

        /* Sub-min leave from 75 -> 30 (early continue before min*60) */
        seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_BACKGROUND, JP_MEMSTAT_SUSPENDED);
        list[0].priority = BAND_BACKGROUND;
        list[0].state = JP_MEMSTAT_SUSPENDED;
        if (st) {
            st->frozen_skip_logged = 1;
            st->bg_start_mono = ts_now.tv_sec - 60;
        }
        bgkill_round(list, 1);
        CHECK(st && st->frozen_skip_logged == 0, "P2-1 sub-min drop to 30 resets frozen_skip_logged");

        /* is_fg_screen via system elevated band 90 (< 100) */
        seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_PROTECT_DEFAULT, JP_MEMSTAT_SUSPENDED);
        list[0].priority = BAND_PROTECT_DEFAULT;
        list[0].state = JP_MEMSTAT_SUSPENDED;
        if (st) st->frozen_skip_logged = 1;
        bgkill_round(list, 1);
        CHECK(st && st->frozen_skip_logged == 0, "P2-1 is_fg_screen band 90 resets frozen_skip_logged");

        /* Condition 6 recheck read failure */
        seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
        list[0].priority = BAND_FREEZER;
        list[0].state = idle_frozen;
        g_mock_single_pid = 0;
        if (st) st->frozen_skip_logged = 1;
        bgkill_round(list, 1);
        CHECK(st && st->frozen_skip_logged == 0, "P2-1 recheck read fail resets frozen_skip_logged");

        /* Condition 6 recheck system elevated band 90 */
        seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
        g_mock_single_prio = BAND_PROTECT_DEFAULT;
        g_mock_single_state = 0;
        if (st) st->frozen_skip_logged = 1;
        bgkill_round(list, 1);
        CHECK(st && st->frozen_skip_logged == 0, "P2-1 recheck elevated band 90 resets frozen_skip_logged");

        /* Condition 7 band block on band-75 with assertion bit */
        seed_bgkill_frozen_proc("com.demo.app", 4242, app_path, BAND_FREEZER, idle_frozen);
        g_mock_single_prio = BAND_FREEZER;
        g_mock_single_state = asserted_frozen;
        if (st) st->frozen_skip_logged = 1;
        bgkill_round(list, 1);
        CHECK(st && st->frozen_skip_logged == 0, "P2-1 asserted band-75 skip resets frozen_skip_logged");
    }

    /* Explicit kill_frozen=0 */
    write_file_atomic_with_mtime(BGKILL_CONFIG_PATH,
        "global on\n"
        "kill_frozen=0\n"
        "bid:com.demo.app on min=10 max=5\n", 0);
    CHECK(bgkill_load_config() == 0 && g_bgkill_cfg_bad_count == 0 && g_bgkill_kill_frozen == 0,
          "explicit kill_frozen=0 accepted");

    /* Duplicate kill_frozen= line rejected and falls back to 0 */
    write_file_atomic_with_mtime(BGKILL_CONFIG_PATH,
        "global on\n"
        "kill_frozen=1\n"
        "kill_frozen=1\n"
        "bid:com.demo.app on min=10 max=5\n", 0);
    CHECK(bgkill_load_config() == 0 && g_bgkill_cfg_bad_count == 1 && g_bgkill_kill_frozen == 0,
          "duplicate kill_frozen increments cfg_bad and resets to 0");

    /* Invalid values and extra token rejected and fall back to 0 */
    const char *bad_cfgs[3] = {
        "global on\nkill_frozen=2\nbid:com.demo.app on min=10 max=5\n",
        "global on\nkill_frozen=on\nbid:com.demo.app on min=10 max=5\n",
        "global on\nkill_frozen=1 extra\nbid:com.demo.app on min=10 max=5\n"
    };
    for (int i = 0; i < 3; i++) {
        g_bgkill_kill_frozen = 1;
        write_file_atomic_with_mtime(BGKILL_CONFIG_PATH, bad_cfgs[i], 0);
        CHECK(bgkill_load_config() == 0 && g_bgkill_cfg_bad_count == 1 && g_bgkill_kill_frozen == 0,
              "invalid kill_frozen increments cfg_bad and resets to 0");
    }

    printf("[1] A1 bgkill global kill_frozen parsing & gate OK\n");
}

/* [2] B1 + slow-round B2 + P2-5: real white-box tests on jp_slow_apply_cfg_rules() */
static void test_b1_b2_slow_cfg_rules(void) {
    const char *app_path = "/var/containers/Bundle/Application/2222/Demo.app/Demo";
    const char *bid_demo = "com.demo.app";
    static protected_entry_t plist[MAX_PROTECTED_LIST], dlist[MAX_PROTECTED_LIST];
    int protected_now = 0, nplist = 0, ndlist = 0, slow_actions = 0, skip_this_round = 0;

    /* Ensure main() actually invokes jp_slow_apply_cfg_rules() */
    char *jsrc = read_repo_file("src/jetpilotd.c");
    CHECK(jsrc != NULL, "read src/jetpilotd.c");
    if (jsrc) {
        const char *pm = strstr(jsrc, "int main(");
        CHECK(pm && strstr(pm, "jp_slow_apply_cfg_rules(") != NULL,
              "main() delegates slow-round rule dispatch to jp_slow_apply_cfg_rules()");
        free(jsrc);
    }

    /* B1-a: protect -> demote skipped because frozen at 75: zero set_priority & stale kind=0 removed */
    reset_env();
    g_ndemote = 1;
    g_has_bid_rules = 1;
    snprintf(g_demote[0].frag, sizeof(g_demote[0].frag), "bid:com.demo.app");
    g_demote[0].target = BAND_BACKGROUND;
    g_demote[0].is_bid = 1;
    applied_set_ex(801, 50, 20);
    applied_fill_identity(applied_find(801), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    int32_t cur = BAND_FREEZER;
    const char *bid_io = bid_demo;
    ndlist = 0; slow_actions = 0;
    jp_slow_apply_cfg_rules(1, 801, &cur, JP_MEMSTAT_FROZEN, app_path, &bid_io,
                            applied_find(801), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 0 && slow_actions == 0,
          "slow-round demote skips frozen band-75 with zero set_priority");
    CHECK(applied_find(801) == NULL,
          "B1 protect->demote skipped removes stale kind=0 applied entry");
    CHECK(ndlist == 1 && dlist[0].cur == BAND_FREEZER,
          "slow-round demote still records frozen cur=75 in dlist");

    /* B1-b: protect -> demote succeeds: updates kind=1/target=30 while preserving original orig=20 */
    reset_env();
    g_ndemote = 1;
    g_has_bid_rules = 1;
    snprintf(g_demote[0].frag, sizeof(g_demote[0].frag), "bid:com.demo.app");
    g_demote[0].target = BAND_BACKGROUND;
    g_demote[0].is_bid = 1;
    applied_set_ex(802, 50, 20);
    applied_fill_identity(applied_find(802), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    cur = 50;
    bid_io = bid_demo;
    ndlist = 0; slow_actions = 0;
    jp_slow_apply_cfg_rules(1, 802, &cur, 0, app_path, &bid_io,
                            applied_find(802), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    applied_t *a802 = applied_find(802);
    CHECK(g_mock_set_calls == 1 && g_mock_set_last_pid == 802 && g_mock_set_last_band == BAND_BACKGROUND,
          "B1 protect->demote executes set_priority to 30");
    CHECK(cur == BAND_BACKGROUND && slow_actions == 1, "B1 successful demote updates cur and slow_actions");
    CHECK(a802 && a802->kind == 1 && a802->target == BAND_BACKGROUND && a802->orig_known == 1 && a802->orig == 20,
          "B1 successful demote preserves pre-existing orig=20 without polluting to 50");

    /* B1-c: protect -> demote set_priority failure still clears stale kind=0 entry */
    reset_env();
    g_ndemote = 1;
    g_has_bid_rules = 1;
    g_mock_set_rc = -1;
    snprintf(g_demote[0].frag, sizeof(g_demote[0].frag), "bid:com.demo.app");
    g_demote[0].target = BAND_BACKGROUND;
    g_demote[0].is_bid = 1;
    applied_set_ex(803, 50, 20);
    applied_fill_identity(applied_find(803), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    cur = 50;
    bid_io = bid_demo;
    nplist = 0; ndlist = 0; slow_actions = 0;
    jp_slow_apply_cfg_rules(1, 803, &cur, 0, app_path, &bid_io,
                            applied_find(803), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 1 && applied_find(803) == NULL,
          "B1 failed protect->demote removes stale kind=0 entry");

    /* B2-slow: existing demote (kind=1) frozen at 75 skips set_priority and retains applied entry; unfrozen demotes */
    reset_env();
    g_ndemote = 1;
    g_has_bid_rules = 1;
    snprintf(g_demote[0].frag, sizeof(g_demote[0].frag), "bid:com.demo.app");
    g_demote[0].target = BAND_BACKGROUND;
    g_demote[0].is_bid = 1;
    applied_set_ex(804, BAND_BACKGROUND, 40);
    applied_fill_identity(applied_find(804), app_path, "bid:com.demo.app", BAND_BACKGROUND, 1, bid_demo);
    cur = BAND_FREEZER;
    bid_io = bid_demo;
    nplist = 0; ndlist = 0; slow_actions = 0;
    jp_slow_apply_cfg_rules(1, 804, &cur, JP_MEMSTAT_FROZEN, app_path, &bid_io,
                            applied_find(804), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 0 && slow_actions == 0 && applied_find(804) != NULL,
          "B2 slow-round demote (kind=1) skips frozen 75 and preserves entry");
    jp_slow_apply_cfg_rules(1, 804, &cur, 0, app_path, &bid_io,
                            applied_find(804), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 1 && cur == BAND_BACKGROUND && slow_actions == 1,
          "B2 slow-round demote (kind=1) demotes unfrozen 75 to 30");

    /* B1-d: hot-deleted rule with drifted band (cur != prev->band) removes stale g_applied entry */
    reset_env();
    applied_set_ex(805, 50, 40);
    applied_fill_identity(applied_find(805), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    cur = 40;
    bid_io = bid_demo;
    jp_slow_apply_cfg_rules(1, 805, &cur, 0, app_path, &bid_io,
                            applied_find(805), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 0 && applied_find(805) == NULL,
          "B1 hot-deleted drifted entry removed without set_priority");

    /* B1-e: hot-deleted rule while process is foreground removes stale entry */
    reset_env();
    applied_set_ex(806, 50, 40);
    applied_fill_identity(applied_find(806), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    cur = BAND_FOREGROUND;
    bid_io = bid_demo;
    jp_slow_apply_cfg_rules(1, 806, &cur, 0, app_path, &bid_io,
                            applied_find(806), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 0 && applied_find(806) == NULL,
          "B1 hot-deleted foreground entry removed without set_priority");

    /* B1-return-fail: RETURN set_priority failure preserves entry for retry */
    reset_env();
    g_mock_set_rc = -1;
    applied_set_ex(807, 50, 20);
    applied_fill_identity(applied_find(807), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    cur = 50;
    bid_io = bid_demo;
    jp_slow_apply_cfg_rules(1, 807, &cur, 0, app_path, &bid_io,
                            applied_find(807), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(g_mock_set_calls == 1 && applied_find(807) != NULL,
          "B1 failed RETURN preserves g_applied entry for next-round retry");

    /* P2-5: transient app_bid == NULL with g_has_bid_rules == 1 preserves bid entry and orig */
    reset_env();
    g_has_bid_rules = 1;
    applied_set_ex(808, 50, 20);
    applied_fill_identity(applied_find(808), app_path, "bid:com.demo.app", 50, 0, bid_demo);
    cur = 40;
    bid_io = NULL;
    jp_slow_apply_cfg_rules(1, 808, &cur, 0, app_path, &bid_io,
                            applied_find(808), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(applied_find(808) != NULL && applied_find(808)->orig == 20,
          "P2-5 preserves bid g_applied entry and orig when app_bid transiently NULL");
    g_has_bid_rules = 0; /* Last bid rule removed -> now safe to clean up */
    jp_slow_apply_cfg_rules(1, 808, &cur, 0, app_path, &bid_io,
                            applied_find(808), &protected_now, plist, &nplist,
                            dlist, &ndlist, &slow_actions, &skip_this_round);
    CHECK(applied_find(808) == NULL,
          "P2-5 removes bid entry once no bid rules remain");

    printf("[2] B1 + slow-round B2 + P2-5 white-box behavior OK\n");
}

/* [3] B2: demote skips frozen band 75 */
static void test_b2_demote_skip_frozen(void) {
    reset_env();

    CHECK(jp_is_frozen_band(BAND_FREEZER, JP_MEMSTAT_FROZEN) == 1, "75 + FROZEN -> 1");
    CHECK(jp_is_frozen_band(BAND_FREEZER, JP_MEMSTAT_FROZEN | JP_MEMSTAT_ASSERTION) == 1,
          "75 + FROZEN|ASSERTION -> 1");
    CHECK(jp_is_frozen_band(BAND_FREEZER, JP_MEMSTAT_SUSPENDED) == 0, "75 + SUSPENDED -> 0");
    CHECK(jp_is_frozen_band(BAND_BACKGROUND, JP_MEMSTAT_FROZEN) == 0, "30 + FROZEN -> 0");

    applied_t dem;
    memset(&dem, 0, sizeof(dem));
    dem.pid = 701;
    dem.kind = 1;
    dem.target = BAND_BACKGROUND;
    dem.band = BAND_BACKGROUND;
    dem.has_identity = 1;
    snprintf(dem.frag, sizeof(dem.frag), "bid:com.autonavi.amap");
    snprintf(dem.label, sizeof(dem.label), "main");

    CHECK(fast_reassert_one(&dem, BAND_FREEZER, JP_MEMSTAT_FROZEN) == 0,
          "demote fast_reassert_one skips frozen 75");
    CHECK(g_mock_set_calls == 0, "demote on frozen 75 performs zero set_priority");
    CHECK(dem.sys_band_known == 1 && dem.sys_band == BAND_FREEZER,
          "demote skip still records sys_band=75");

    /* Negative control: unfrozen demote at 40 still demotes */
    applied_set_ex(702, BAND_BACKGROUND, 40);
    applied_t *dem2 = applied_find(702);
    applied_fill_identity(dem2, "/var/containers/Bundle/Application/1/A.app/A",
                          "bid:com.a", BAND_BACKGROUND, 1, "com.a");
    CHECK(fast_reassert_one(dem2, 40, 0) == 1, "unfrozen demote at 40 reasserts");
    CHECK(g_mock_set_calls == 1 && g_mock_set_last_pid == 702 && g_mock_set_last_band == BAND_BACKGROUND,
          "unfrozen demote calls set_priority(702, 30)");

    /* Negative control: protect at 75 targeting 90 still raises even when frozen */
    applied_set_ex(703, 90, 40);
    applied_t *pro = applied_find(703);
    applied_fill_identity(pro, "/var/containers/Bundle/Application/2/B.app/B",
                          "bid:com.b", 90, 0, "com.b");
    CHECK(fast_reassert_one(pro, BAND_FREEZER, JP_MEMSTAT_FROZEN) == 1,
          "protect on frozen 75 still raises to 90");
    CHECK(g_mock_set_calls == 2 && g_mock_set_last_pid == 703 && g_mock_set_last_band == 90,
          "protect calls set_priority(703, 90)");

    /* Real fast_round_pid1() and fast_round_listscan() coverage against production code */
    reset_env();
    applied_set_ex(704, BAND_BACKGROUND, 40);
    applied_fill_identity(applied_find(704), "/var/containers/Bundle/Application/3/C.app/C",
                          "bid:com.c", BAND_BACKGROUND, 1, "com.c");
    applied_prune();
    g_mock_single_pid = 704;
    g_mock_single_prio = BAND_FREEZER;
    g_mock_single_state = JP_MEMSTAT_FROZEN;
    CHECK(fast_round_pid1() == 0 && g_mock_set_calls == 0,
          "fast_round_pid1 skips frozen band-75 demote");
    CHECK(applied_find(704) && applied_find(704)->sys_band == BAND_FREEZER && applied_find(704)->sys_band_known == 1,
          "fast_round_pid1 records sys_band=75 on skip");

    reset_env();
    applied_set_ex(705, BAND_BACKGROUND, 40);
    applied_fill_identity(applied_find(705), "/var/containers/Bundle/Application/4/D.app/D",
                          "bid:com.d", BAND_BACKGROUND, 1, "com.d");
    applied_set_ex(706, 90, 40);
    applied_fill_identity(applied_find(706), "/var/containers/Bundle/Application/5/E.app/E",
                          "bid:com.e", 90, 0, "com.e");
    applied_prune();
    g_mock_full_count = 2;
    g_mock_full_list[0].pid = 705; g_mock_full_list[0].priority = BAND_FREEZER; g_mock_full_list[0].state = JP_MEMSTAT_FROZEN;
    g_mock_full_list[1].pid = 706; g_mock_full_list[1].priority = BAND_FREEZER; g_mock_full_list[1].state = JP_MEMSTAT_FROZEN;
    CHECK(fast_round_listscan() == 1 && g_mock_set_calls == 1 && g_mock_set_last_pid == 706,
          "fast_round_listscan skips frozen demote 705 while raising protect 706");
    CHECK(applied_find(705) && applied_find(705)->sys_band == BAND_FREEZER && applied_find(705)->sys_band_known == 1,
          "fast_round_listscan records sys_band=75 on skip");

    printf("[3] B2 demote frozen band-75 skip OK\n");
}

/* [4] B3: jp_flock_ex_nb_retry() real flock() contention */
static void test_b3_flock_retry(void) {
    char lpath[512];
    snprintf(lpath, sizeof(lpath), "%s/test_b3.lock", CONFIG_DIR);
    unlink(lpath);

    /* Case A: child holds lock briefly (~40ms), parent retries and acquires */
    int ready_a[2];
    CHECK(pipe(ready_a) == 0, "pipe ready_a");
    pid_t ca = fork();
    CHECK(ca >= 0, "fork child A");
    if (ca == 0) {
        close(ready_a[0]);
        int cfd = open(lpath, O_RDWR | O_CREAT, 0600);
        if (cfd < 0 || flock(cfd, LOCK_EX) != 0) _exit(2);
        if (write(ready_a[1], "R", 1) != 1) _exit(3);
        close(ready_a[1]);
        usleep(40 * 1000);
        flock(cfd, LOCK_UN);
        close(cfd);
        _exit(0);
    }
    close(ready_a[1]);
    char sig = 0;
    CHECK(read(ready_a[0], &sig, 1) == 1 && sig == 'R', "child A acquired lock");
    close(ready_a[0]);

    int pfd_a = open(lpath, O_RDWR | O_CREAT, 0600);
    CHECK(pfd_a >= 0, "open parent lock fd A");
    int err_a = -1;
    if (pfd_a >= 0) {
        CHECK(jp_flock_ex_nb_retry(pfd_a, 25, 20 * 1000, &err_a) == 0 && err_a == 0,
              "jp_flock_ex_nb_retry succeeds after peer releases");
        close(pfd_a);
    }
    int status_a = 0;
    waitpid(ca, &status_a, 0);
    CHECK(WIFEXITED(status_a) && WEXITSTATUS(status_a) == 0, "child A exited cleanly");

    /* Case B: child holds lock across all retries, parent returns -1 with EWOULDBLOCK/EAGAIN */
    int ready_b[2], stop_b[2];
    CHECK(pipe(ready_b) == 0 && pipe(stop_b) == 0, "pipes B");
    pid_t cb = fork();
    CHECK(cb >= 0, "fork child B");
    if (cb == 0) {
        close(ready_b[0]);
        close(stop_b[1]);
        int cfd = open(lpath, O_RDWR | O_CREAT, 0600);
        if (cfd < 0 || flock(cfd, LOCK_EX) != 0) _exit(2);
        if (write(ready_b[1], "R", 1) != 1) _exit(3);
        close(ready_b[1]);
        char dummy = 0;
        if (read(stop_b[0], &dummy, 1) < 0) _exit(4);
        close(stop_b[0]);
        flock(cfd, LOCK_UN);
        close(cfd);
        _exit(0);
    }
    close(ready_b[1]);
    close(stop_b[0]);
    sig = 0;
    CHECK(read(ready_b[0], &sig, 1) == 1 && sig == 'R', "child B acquired lock");
    close(ready_b[0]);

    int pfd_b = open(lpath, O_RDWR | O_CREAT, 0600);
    CHECK(pfd_b >= 0, "open parent lock fd B");
    int err_b = 0;
    if (pfd_b >= 0) {
        CHECK(jp_flock_ex_nb_retry(pfd_b, 3, 20 * 1000, &err_b) == -1 &&
              (err_b == EWOULDBLOCK || err_b == EAGAIN),
              "jp_flock_ex_nb_retry returns EWOULDBLOCK when lock stays held");
        close(pfd_b);
    }
    CHECK(write(stop_b[1], "S", 1) == 1, "signal child B to release");
    close(stop_b[1]);
    int status_b = 0;
    waitpid(cb, &status_b, 0);
    CHECK(WIFEXITED(status_b) && WEXITSTATUS(status_b) == 0, "child B exited cleanly");
    unlink(lpath);

    printf("[4] B3 flock retry helper OK\n");
}

/* [5] B4: protect mainonly=1 parsing, path_matches filtering, and rules_changed isolation */
static void test_b4_protect_mainonly(void) {
    reset_env();
    time_t now = time(NULL);
    int changed = 0;

    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\r\n"
        "protect #x 80\r\n"
        "demote #x\r\n"
        "protect bid:com.atebits.Tweetie2 33 mainonly=1 # twitter\r\n"
        "protect bid:com.foo mainonly=1\r\n"
        "protect bid:com.bar 40 mainonly=0\r\n"
        "demote bid:com.baz 20\r\n",
        now - 300);
    CHECK(load_config(&changed) == 0 && changed == 1, "load config with mainonly, CRLF, and comments");
    CHECK(g_nprotect == 3 && g_ndemote == 1, "parsed 3 protect and 1 demote (skipping #x frags)");
    CHECK(g_protect[0].target == 33 && g_protect[0].main_only == 1 && g_protect[0].is_bid == 1,
          "Tweetie2 band=33 main_only=1");
    CHECK(g_protect[1].target == BAND_PROTECT_DEFAULT && g_protect[1].main_only == 1,
          "omitted band with mainonly=1 defaults to 90");
    CHECK(g_protect[2].target == 40 && g_protect[2].main_only == 0,
          "explicit mainonly=0 keeps main_only=0");
    CHECK(g_demote[0].target == 20 && g_demote[0].main_only == 0,
          "demote keeps target=20 main_only=0");

    /* path_matches() filtering */
    int32_t out_target = 0;
    const char *out_frag = NULL;
    const char *tw_main = "/var/containers/Bundle/Application/AAA/Twitter.app/Twitter";
    const char *tw_priv = "/private/var/containers/Bundle/Application/AAA/Twitter.app/Twitter";
    const char *tw_plugin = "/var/containers/Bundle/Application/AAA/Twitter.app/PlugIns/NotificationService.appex/NotificationService";
    const char *tw_ext = "/private/var/containers/Bundle/Application/AAA/Twitter.app/Extensions/Widget.appex/Widget";
    const char *tw_xpc = "/var/containers/Bundle/Application/AAA/Twitter.app/XPCServices/Helper.xpc/Helper";
    const char *bar_plugin = "/var/containers/Bundle/Application/BBB/Bar.app/PlugIns/Share.appex/Share";

    CHECK(path_matches(tw_main, "com.atebits.Tweetie2", g_protect, g_nprotect, &out_target, &out_frag) == 1 &&
          out_target == 33, "mainonly=1 matches /var main binary");
    CHECK(path_matches(tw_priv, "com.atebits.Tweetie2", g_protect, g_nprotect, &out_target, &out_frag) == 1,
          "mainonly=1 matches /private/var main binary");
    CHECK(path_matches(tw_plugin, "com.atebits.Tweetie2", g_protect, g_nprotect, &out_target, &out_frag) == 0,
          "mainonly=1 blocks PlugIns .appex");
    CHECK(path_matches(tw_ext, "com.atebits.Tweetie2", g_protect, g_nprotect, &out_target, &out_frag) == 0,
          "mainonly=1 blocks Extensions .appex");
    CHECK(path_matches(tw_xpc, "com.atebits.Tweetie2", g_protect, g_nprotect, &out_target, &out_frag) == 0,
          "mainonly=1 blocks XPCServices .xpc");
    CHECK(path_matches(bar_plugin, "com.bar", g_protect, g_nprotect, &out_target, &out_frag) == 1,
          "mainonly=0 still matches PlugIns .appex");

    /* Toggling mainonly only must count as rules_changed=1 (do not extend active debug 24h timer) */
    time_t orig_since = g_loglevel_debug_since;
    CHECK(g_loglevel == JP_LOG_DEBUG && orig_since == now - 300, "debug timer initialized from mtime");
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.atebits.Tweetie2 33\n"
        "protect bid:com.foo mainonly=1\n"
        "protect bid:com.bar 40 mainonly=0\n"
        "demote bid:com.baz 20\n",
        0);
    CHECK(load_config(&changed) == 0 && changed == 1 && g_protect[0].main_only == 0, "toggle mainonly off");
    CHECK(g_loglevel == JP_LOG_DEBUG && g_loglevel_debug_since == orig_since,
          "toggling mainonly does not extend debug 24h timer");

    /* After 24h auto-fallback to info, toggling mainonly must NOT re-enable debug */
    CHECK(loglevel_auto_fallback_check(orig_since + JP_LOGLEVEL_AUTO_FALLBACK_SEC) == 1,
          "debug auto-falls back at 24h");
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.atebits.Tweetie2 33 mainonly=1\n"
        "protect bid:com.foo mainonly=1\n"
        "protect bid:com.bar 40 mainonly=0\n"
        "demote bid:com.baz 20\n",
        0);
    CHECK(load_config(&changed) == 0 && changed == 1 && g_protect[0].main_only == 1, "toggle mainonly back on");
    CHECK(g_loglevel == JP_LOG_INFO && g_loglevel_auto_fallback == 1,
          "post-fallback mainonly toggle does not re-enable debug");

    /* P1-3 / P2-2: ERANGE overflow and demote inline comment / invalid tokens fall back to defaults */
    write_file_atomic_with_mtime(CONFIG_PATH,
        "protect bid:com.overflow 99999999999999999999999999\n"
        "demote bid:com.dcomment # note\n"
        "demote bid:com.dbad 20abc\n"
        "demote bid:com.dstr mainonly=1\n"
        "demote bid:com.dzero 0\n",
        0);
    CHECK(load_config(&changed) == 0 && g_nprotect == 1 && g_ndemote == 4,
          "load config overflow and demote fallback edge cases");
    CHECK(g_protect[0].target == BAND_PROTECT_DEFAULT, "protect ERANGE falls back to 90");
    CHECK(g_demote[0].target == BAND_BACKGROUND, "demote inline # falls back to 30");
    CHECK(g_demote[1].target == BAND_BACKGROUND, "demote 20abc falls back to 30");
    CHECK(g_demote[2].target == BAND_BACKGROUND, "demote mainonly=1 falls back to 30");
    CHECK(g_demote[3].target == BAND_IDLE, "demote explicit 0 stays 0");

    printf("[5] B4 protect mainonly parsing, filtering & debug-fallback isolation OK\n");
}

/* [6] App-side static source anchors */
static void test_app_source_anchors(void) {
    char *mh = read_repo_file("src/app/JPModels.h");
    char *mm = read_repo_file("src/app/JPModels.m");
    char *bh = read_repo_file("src/app/JPBgKillTabVC.h");
    char *bm = read_repo_file("src/app/JPBgKillTabVC.m");
    char *th = read_repo_file("src/app/JPMainTabVC.h");
    char *tm = read_repo_file("src/app/JPMainTabVC.m");
    char *sv = read_repo_file("src/app/JPSharedViews.m");
    CHECK(mh && mm && bh && bm && th && tm && sv, "read App source files");
    if (mh && mm && bh && bm && th && tm && sv) {
        CHECK(strstr(mh, "BOOL mainOnly;") != NULL, "JPModels.h declares JPRule.mainOnly");
        CHECK(strstr(mh, "BOOL isKillFrozenLine;") != NULL, "JPModels.h declares isKillFrozenLine");
        CHECK(strstr(mh, "BOOL killFrozen;") != NULL, "JPModels.h declares killFrozen");
        CHECK(strstr(mm, "hasPrefix:@\"kill_frozen=\"") != NULL, "JPModels.m parses kill_frozen=");
        CHECK(strstr(mm, "@\"kill_frozen=1\"") != NULL, "JPModels.m writes kill_frozen=1");
        CHECK(strstr(mm, "self.lines = newLines;") != NULL, "JPModels.m commits newLines after rename");
        CHECK(strstr(mm, "JPIsKillFrozenRawLine(l.rawText)") != NULL,
              "JPModels.m strips duplicate/invalid kill_frozen= raw lines on save");
        CHECK(strstr(bh, "killFrozenCard") != NULL && strstr(bh, "killFrozenSwitch") != NULL,
              "JPBgKillTabVC.h declares killFrozen card/switch");
        CHECK(strstr(bm, "createKillFrozenCard") != NULL &&
              strstr(bm, "killFrozenSwitchToggled:") != NULL &&
              strstr(bm, "清理已冻结进程") != NULL &&
              strstr(bm, "!line.isKillFrozenLine") != NULL,
              "JPBgKillTabVC.m wires killFrozen switch UI and excludes line from empty-state count");
        CHECK(strstr(bm, "[self.killFrozenSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired") != NULL &&
              strstr(bm, "[self.killFrozenSwitch setContentHuggingPriority:UILayoutPriorityRequired") != NULL &&
              strstr(bm, "[sub.trailingAnchor constraintEqualToAnchor:self.killFrozenSwitch.leadingAnchor constant:-12]") != NULL &&
              strstr(bm, "[self.masterSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired") != NULL &&
              strstr(bm, "[self.masterSwitch setContentHuggingPriority:UILayoutPriorityRequired") != NULL &&
              strstr(bm, "[self.ruleSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired") != NULL &&
              strstr(bm, "[self.ruleSwitch setContentHuggingPriority:UILayoutPriorityRequired") != NULL,
              "JPBgKillTabVC.m locks horizontal compression/hugging priorities on all card switches");
        CHECK(strstr(th, "BOOL currentMainOnly;") != NULL, "JPMainTabVC.h declares currentMainOnly");
        CHECK(strstr(tm, "mainonly=1") != NULL &&
              strstr(tm, "mainOnlySwitchToggled:") != NULL &&
              strstr(tm, "仅保护主进程") != NULL &&
              strstr(tm, "JPParseStrictDecimalBand(") != NULL &&
              strstr(tm, "strtol(s, &end, 10)") != NULL,
              "JPMainTabVC.m shares strict decimal parser with ERANGE guard and renders mainonly switch");
        const char *dem_sec = strstr(tm, "[verb isEqualToString:@\"demote\"]");
        CHECK(dem_sec && strstr(dem_sec, "if ([frag hasPrefix:@\"#\"]) continue;") != NULL &&
              strstr(dem_sec, "JPParseStrictDecimalBand(cleanTokens[2], &v)") != NULL,
              "JPMainTabVC.m demote skips # frag/comment and uses strict decimal parser");
        CHECK(strstr(sv, "· 仅主进程") != NULL, "JPSharedViews.m renders mainonly badge");
    }
    free(mh); free(mm); free(bh); free(bm); free(th); free(tm); free(sv);
    printf("[6] App source anchors OK\n");
}

int main(void) {
    test_a1_bgkill_kill_frozen();
    test_b1_b2_slow_cfg_rules();
    test_b2_demote_skip_frozen();
    test_b3_flock_retry();
    test_b4_protect_mainonly();
    test_app_source_anchors();

    unlink(CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    rmdir(CONFIG_DIR);

    if (g_fail != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL v0.9.4 CHANGES TESTS OK\n");
    return 0;
}
