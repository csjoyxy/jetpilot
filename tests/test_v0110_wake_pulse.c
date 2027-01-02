/* test_v0110_wake_pulse.c — JetPilot v0.11.0 Delayed RBS Wake-Pulse white-box & TSan suite.
 *
 * Covers:
 *   [1] True-frozen predicate matrix (0x0/0x1/0x7/0x5/0x47 -> 0; 0x2/0x3/0x43 -> 1)
 *   [2] pulse.txt 6/7-token wake=0|1 & split delay_s validation + unresponsive clear + deadline helper
 *   [3] pulse_next_wait_ms / pulse_check_candidate / pulse_revalidate_conditions (wake=0 regression,
 *       wake=1 0x7 vs 0x3, VM pressure gate CRITICAL/error vs NORMAL/WARN, long delay sleep)
 *   [4] pulse_wake_nofreeze <-> bgkill_nofreeze bidirectional cooperation, PID-reuse safety,
 *       all cleanup paths (fg/rule_off/wake_off/shutdown/TTL)
 *   [5] pulse_worker_thread wake-pulse white-box (5a TARGET_REACHED & WAKE_STABLE, 5b ABORT_FG,
 *       5c acquire failure, 5d unsuspend timeout, 5e 2x no-drop unresponsive, 5f S=0 no-wake,
 *       5g TSan concurrency stress)
 *   [6] Source / plist / check-release.sh / App ObjC mechanical static assertions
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

#define JP_RBS_WAKE_TEST_HOOKS 1
#define JP_TEST_LOG_SINK 1

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define main jp_daemon_main
#include "../src/jetpilotd.c"
#undef main
#pragma GCC diagnostic pop

/* ---- Captured test log sink ---- */
#define TEST_LOG_MAX 512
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

static int test_logs_count_token_in_line(const char *line_sub, const char *tok) {
    int n = 0;
    size_t tlen = strlen(tok);
    if (tlen == 0) return 0;
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (!strstr(g_test_logs[i], line_sub)) continue;
        const char *p = g_test_logs[i];
        while ((p = strstr(p, tok)) != NULL) {
            n++;
            p += tlen;
        }
    }
    pthread_mutex_unlock(&s_log_mutex);
    return n;
}

/* ---- Thread-safe Darwin/XNU/RBS mock layer ---- */
static pthread_mutex_t s_mock_mutex = PTHREAD_MUTEX_INITIALIZER;

#define MOCK_PROC_CAP 64
typedef struct {
    pid_t       pid;
    int32_t     priority;
    uint32_t    state;
    const char *path;
    uint64_t    fp_bytes;
    uint64_t    cpu_ns;
    uint64_t    start_sec;
    uint64_t    start_usec;
    uint64_t    uniqueid;
    int         pidpath_ok;
    int         bsdinfo_ok;
    int         rusage_calls;
    int         freezable; /* kernel freezable flag (1=freezable default, 0=nofreeze) */
} mock_proc_t;

typedef struct {
    pid_t    pid;
    uint32_t flags;
} mock_freeze_call_t;

#define MOCK_FREEZE_LOG_CAP 4096
static mock_proc_t        g_mock_procs[MOCK_PROC_CAP];
static int                g_mock_nprocs = 0;
static mock_freeze_call_t g_mock_freeze_calls[MOCK_FREEZE_LOG_CAP];
static int                g_mock_nfreeze_calls = 0;
static int                g_mock_freeze_flags0_total = 0;
static int                g_mock_freeze_flags1_total = 0;
static int                g_mock_freeze_rc = 0;
static int                g_mock_freeze_errno = 0;

static int g_mock_pressure_rc = 0;
static int g_mock_pressure_errno = 0;
static int g_mock_pressure_level = 1; /* NORMAL */

static memorystatus_memlimit_properties_t g_mock_memlimit_props = {0};
static int g_mock_memlimit_set_calls = 0;
static int g_mock_memlimit_set_nonfatal_ok = 1;
static int32_t g_mock_memlimit_last_armed = -1;

/* Per-scenario dynamic callback invoked on each footprint read (under s_mock_mutex) */
typedef void (*mock_fp_step_cb_t)(mock_proc_t *mp, int call_idx);
static mock_fp_step_cb_t g_mock_fp_step_cb = NULL;

/* RBS mock state */
static int g_mock_rbs_acquire_calls = 0;
static int g_mock_rbs_invalidate_calls = 0;
static int g_mock_rbs_acquire_fail = 0;
static int g_mock_rbs_unsuspend_on_acquire = 1;
static int g_mock_rbs_dummy_obj = 1;
static int g_mock_event_seq = 0;
static int g_mock_rbs_invalidate_seq = 0;
static int g_mock_cpu_read_last_seq = 0;
static int g_mock_cpu_read_total = 0;
static int g_mock_cpu_read_calls_after_inv = 0;
static pid_t g_mock_kill_after_cpu_start_pid = 0;

static mock_proc_t *mock_find_proc_locked(pid_t pid) {
    for (int i = 0; i < g_mock_nprocs; i++) {
        if (g_mock_procs[i].pid == pid) return &g_mock_procs[i];
    }
    return NULL;
}

static void mock_clear_all(void) {
    pthread_mutex_lock(&s_mock_mutex);
    memset(g_mock_procs, 0, sizeof(g_mock_procs));
    g_mock_nprocs = 0;
    memset(g_mock_freeze_calls, 0, sizeof(g_mock_freeze_calls));
    g_mock_nfreeze_calls = 0;
    g_mock_freeze_flags0_total = 0;
    g_mock_freeze_flags1_total = 0;
    g_mock_freeze_rc = 0;
    g_mock_freeze_errno = 0;
    g_mock_pressure_rc = 0;
    g_mock_pressure_errno = 0;
    g_mock_pressure_level = 1;
    memset(&g_mock_memlimit_props, 0, sizeof(g_mock_memlimit_props));
    g_mock_memlimit_props.memlimit_active = 2048;
    g_mock_memlimit_props.memlimit_active_attr = MEMORYSTATUS_MEMLIMIT_ATTR_FATAL;
    g_mock_memlimit_props.memlimit_inactive = 2048;
    g_mock_memlimit_props.memlimit_inactive_attr = MEMORYSTATUS_MEMLIMIT_ATTR_FATAL;
    g_mock_memlimit_set_calls = 0;
    g_mock_memlimit_set_nonfatal_ok = 1;
    g_mock_memlimit_last_armed = -1;
    g_mock_fp_step_cb = NULL;
    g_mock_rbs_acquire_calls = 0;
    g_mock_rbs_invalidate_calls = 0;
    g_mock_rbs_acquire_fail = 0;
    g_mock_rbs_unsuspend_on_acquire = 1;
    g_mock_event_seq = 0;
    g_mock_rbs_invalidate_seq = 0;
    g_mock_cpu_read_last_seq = 0;
    g_mock_cpu_read_total = 0;
    g_mock_cpu_read_calls_after_inv = 0;
    g_mock_kill_after_cpu_start_pid = 0;
    pthread_mutex_unlock(&s_mock_mutex);
}

static void mock_clear_freeze_calls(void) {
    pthread_mutex_lock(&s_mock_mutex);
    memset(g_mock_freeze_calls, 0, sizeof(g_mock_freeze_calls));
    g_mock_nfreeze_calls = 0;
    g_mock_freeze_flags0_total = 0;
    g_mock_freeze_flags1_total = 0;
    pthread_mutex_unlock(&s_mock_mutex);
}

static int mock_get_pid_freezable(pid_t pid) {
    int f = -1;
    pthread_mutex_lock(&s_mock_mutex);
    mock_proc_t *mp = mock_find_proc_locked(pid);
    if (mp) f = mp->freezable;
    pthread_mutex_unlock(&s_mock_mutex);
    return f;
}

static int mock_get_freeze_flags0_total(void) {
    pthread_mutex_lock(&s_mock_mutex);
    int n = g_mock_freeze_flags0_total;
    pthread_mutex_unlock(&s_mock_mutex);
    return n;
}

static int mock_count_freeze_calls(pid_t pid, uint32_t flags) {
    int n = 0;
    pthread_mutex_lock(&s_mock_mutex);
    for (int i = 0; i < g_mock_nfreeze_calls; i++) {
        if (g_mock_freeze_calls[i].pid == pid && g_mock_freeze_calls[i].flags == flags) {
            n++;
        }
    }
    pthread_mutex_unlock(&s_mock_mutex);
    return n;
}

static void mock_set_proc(pid_t pid, int32_t prio, uint32_t state,
                          const char *path, uint64_t fp_mb,
                          uint64_t start_sec, uint64_t start_usec, uint64_t uniqueid) {
    pthread_mutex_lock(&s_mock_mutex);
    mock_proc_t *mp = mock_find_proc_locked(pid);
    if (!mp && g_mock_nprocs < MOCK_PROC_CAP) {
        mp = &g_mock_procs[g_mock_nprocs++];
        memset(mp, 0, sizeof(*mp));
    }
    if (mp) {
        int is_new = (mp->pid != pid);
        mp->pid = pid;
        mp->priority = prio;
        mp->state = state;
        mp->path = path;
        mp->fp_bytes = fp_mb * 1024ULL * 1024ULL;
        mp->cpu_ns = 100000000ULL;
        mp->start_sec = start_sec;
        mp->start_usec = start_usec;
        mp->uniqueid = uniqueid;
        mp->pidpath_ok = (path != NULL);
        mp->bsdinfo_ok = 1;
        mp->rusage_calls = 0;
        if (is_new) mp->freezable = 1;
    }
    pthread_mutex_unlock(&s_mock_mutex);
}

static int mock_rbs_acquire(pid_t pid, jp_rbs_wake_handle_t *out, char *err_buf, size_t err_sz) {
    pthread_mutex_lock(&s_mock_mutex);
    g_mock_rbs_acquire_calls++;
    if (g_mock_rbs_acquire_fail) {
        pthread_mutex_unlock(&s_mock_mutex);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "RBSServiceErrorDomain:1");
        return -1;
    }
    if (g_mock_rbs_unsuspend_on_acquire) {
        mock_proc_t *mp = mock_find_proc_locked(pid);
        if (mp) {
            mp->state &= ~JP_MEMSTAT_SUSPENDED;
        }
    }
    pthread_mutex_unlock(&s_mock_mutex);
    out->assertion = &g_mock_rbs_dummy_obj;
    out->pid = pid;
    out->acquired = 1;
    return 0;
}

static int mock_rbs_invalidate(jp_rbs_wake_handle_t *h, char *err_buf, size_t err_sz) {
    (void)h;
    if (err_buf && err_sz > 0) err_buf[0] = '\0';
    pthread_mutex_lock(&s_mock_mutex);
    g_mock_rbs_invalidate_calls++;
    g_mock_event_seq++;
    g_mock_rbs_invalidate_seq = g_mock_event_seq;
    pthread_mutex_unlock(&s_mock_mutex);
    return 0;
}

static int mock_rbs_is_valid(const jp_rbs_wake_handle_t *h) {
    return (h && h->acquired && h->assertion) ? 1 : 0;
}

int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
    pthread_mutex_lock(&s_mock_mutex);
    if (buffer && buffersize > 0) {
        ((char *)buffer)[0] = '\0';
        mock_proc_t *mp = mock_find_proc_locked((pid_t)pid);
        if (mp && mp->pidpath_ok && mp->path) {
            int n = snprintf((char *)buffer, buffersize, "%s", mp->path);
            pthread_mutex_unlock(&s_mock_mutex);
            return (n > 0 && (uint32_t)n < buffersize) ? n : 0;
        }
    }
    pthread_mutex_unlock(&s_mock_mutex);
    errno = ESRCH;
    return 0;
}

int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize) {
    (void)arg;
    pthread_mutex_lock(&s_mock_mutex);
    if (flavor == PROC_PIDTASKINFO) {
        g_mock_event_seq++;
        g_mock_cpu_read_total++;
        g_mock_cpu_read_last_seq = g_mock_event_seq;
        if (g_mock_rbs_invalidate_calls > 0) {
            g_mock_cpu_read_calls_after_inv++;
        }
    }
    mock_proc_t *mp = mock_find_proc_locked((pid_t)pid);
    if (!mp || !mp->bsdinfo_ok || !buffer) {
        pthread_mutex_unlock(&s_mock_mutex);
        errno = ESRCH;
        return 0;
    }
    if (flavor == PROC_PIDTBSDINFO && buffersize >= (int)sizeof(struct proc_bsdinfo)) {
        struct proc_bsdinfo *bi = (struct proc_bsdinfo *)buffer;
        memset(bi, 0, sizeof(*bi));
        bi->pbi_pid = (uint32_t)mp->pid;
        bi->pbi_start_tvsec = mp->start_sec;
        bi->pbi_start_tvusec = mp->start_usec;
        pthread_mutex_unlock(&s_mock_mutex);
        return (int)sizeof(*bi);
    }
    if (flavor == PROC_PIDUNIQIDENTIFIERINFO &&
        buffersize >= (int)sizeof(struct proc_uniqidentifierinfo)) {
        struct proc_uniqidentifierinfo *ui = (struct proc_uniqidentifierinfo *)buffer;
        memset(ui, 0, sizeof(*ui));
        ui->p_uniqueid = mp->uniqueid;
        pthread_mutex_unlock(&s_mock_mutex);
        return (int)sizeof(*ui);
    }
    if (flavor == PROC_PIDTASKINFO && buffersize >= (int)sizeof(struct proc_taskinfo)) {
        struct proc_taskinfo *ti = (struct proc_taskinfo *)buffer;
        memset(ti, 0, sizeof(*ti));
        ti->pti_total_user = mp->cpu_ns;
        ti->pti_total_system = 1000000ULL;
        if (g_mock_cpu_read_total == 1 &&
            g_mock_kill_after_cpu_start_pid > 0 &&
            (pid_t)pid == g_mock_kill_after_cpu_start_pid) {
            mp->bsdinfo_ok = 0;
            mp->pidpath_ok = 0;
        }
        pthread_mutex_unlock(&s_mock_mutex);
        return (int)sizeof(*ti);
    }
    pthread_mutex_unlock(&s_mock_mutex);
    return 0;
}

int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer) {
    (void)flavor;
    pthread_mutex_lock(&s_mock_mutex);
    mock_proc_t *mp = mock_find_proc_locked((pid_t)pid);
    if (!mp) {
        pthread_mutex_unlock(&s_mock_mutex);
        errno = ESRCH;
        return -1;
    }
    mp->rusage_calls++;
    mp->cpu_ns += 50000000ULL; /* +50ms CPU per read when awake */
    if (g_mock_fp_step_cb) {
        g_mock_fp_step_cb(mp, mp->rusage_calls);
    }
    uint64_t fp = mp->fp_bytes;
    uint64_t cpu = mp->cpu_ns;
    pthread_mutex_unlock(&s_mock_mutex);
    if (buffer) {
        struct rusage_info_v4 *ri = (struct rusage_info_v4 *)buffer;
        memset(ri, 0, sizeof(*ri));
        ri->ri_phys_footprint = fp;
        ri->ri_user_time = cpu;
        ri->ri_system_time = 1000000ULL;
    }
    return 0;
}

int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    pthread_mutex_lock(&s_mock_mutex);
    if (command == MEMORYSTATUS_CMD_SET_PROCESS_IS_FREEZABLE) {
        if (g_mock_nfreeze_calls < MOCK_FREEZE_LOG_CAP) {
            g_mock_freeze_calls[g_mock_nfreeze_calls].pid = (pid_t)pid;
            g_mock_freeze_calls[g_mock_nfreeze_calls].flags = flags;
            g_mock_nfreeze_calls++;
        }
        if (flags == 0) g_mock_freeze_flags0_total++;
        else g_mock_freeze_flags1_total++;
        int rc = g_mock_freeze_rc;
        int err = g_mock_freeze_errno ? g_mock_freeze_errno : EPERM;
        if (rc == 0) {
            mock_proc_t *mp = mock_find_proc_locked((pid_t)pid);
            if (mp) mp->freezable = flags ? 1 : 0;
        }
        pthread_mutex_unlock(&s_mock_mutex);
        if (rc != 0) {
            errno = err;
            return -1;
        }
        return 0;
    }
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST) {
        if (pid > 0 && buffer && buffersize == sizeof(memorystatus_priority_entry_t)) {
            mock_proc_t *mp = mock_find_proc_locked((pid_t)pid);
            if (!mp) {
                pthread_mutex_unlock(&s_mock_mutex);
                errno = ESRCH;
                return -1;
            }
            memorystatus_priority_entry_t *e = (memorystatus_priority_entry_t *)buffer;
            memset(e, 0, sizeof(*e));
            e->pid = mp->pid;
            e->priority = mp->priority;
            e->state = mp->state;
            pthread_mutex_unlock(&s_mock_mutex);
            return (int)sizeof(*e);
        }
        if (pid == 0) {
            int need = g_mock_nprocs * (int)sizeof(memorystatus_priority_entry_t);
            if (!buffer || buffersize == 0) {
                pthread_mutex_unlock(&s_mock_mutex);
                return need;
            }
            memorystatus_priority_entry_t *out = (memorystatus_priority_entry_t *)buffer;
            int max_n = (int)(buffersize / sizeof(memorystatus_priority_entry_t));
            int n = (g_mock_nprocs < max_n) ? g_mock_nprocs : max_n;
            for (int i = 0; i < n; i++) {
                memset(&out[i], 0, sizeof(out[i]));
                out[i].pid = g_mock_procs[i].pid;
                out[i].priority = g_mock_procs[i].priority;
                out[i].state = g_mock_procs[i].state;
            }
            pthread_mutex_unlock(&s_mock_mutex);
            return n * (int)sizeof(memorystatus_priority_entry_t);
        }
        pthread_mutex_unlock(&s_mock_mutex);
        errno = EINVAL;
        return -1;
    }
    if (command == MEMORYSTATUS_CMD_GET_MEMLIMIT_PROPERTIES) {
        if (buffer && buffersize >= sizeof(memorystatus_memlimit_properties_t)) {
            memcpy(buffer, &g_mock_memlimit_props, sizeof(memorystatus_memlimit_properties_t));
        }
        pthread_mutex_unlock(&s_mock_mutex);
        return 0;
    }
    if (command == MEMORYSTATUS_CMD_SET_MEMLIMIT_PROPERTIES) {
        g_mock_memlimit_set_calls++;
        if (buffer && buffersize >= sizeof(memorystatus_memlimit_properties_t)) {
            const memorystatus_memlimit_properties_t *p = (const memorystatus_memlimit_properties_t *)buffer;
            if (p->memlimit_inactive != 2048) {
                if ((p->memlimit_inactive_attr & MEMORYSTATUS_MEMLIMIT_ATTR_FATAL) != 0) {
                    g_mock_memlimit_set_nonfatal_ok = 0;
                }
                g_mock_memlimit_last_armed = p->memlimit_inactive;
            }
            memcpy(&g_mock_memlimit_props, buffer, sizeof(memorystatus_memlimit_properties_t));
        }
        pthread_mutex_unlock(&s_mock_mutex);
        return 0;
    }
    pthread_mutex_unlock(&s_mock_mutex);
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
    (void)newp; (void)newlen;
    if (name && strcmp(name, "kern.memorystatus_vm_pressure_level") == 0) {
        pthread_mutex_lock(&s_mock_mutex);
        int rc = g_mock_pressure_rc;
        int err = g_mock_pressure_errno;
        int lvl = g_mock_pressure_level;
        pthread_mutex_unlock(&s_mock_mutex);
        if (rc != 0) {
            errno = err ? err : EIO;
            return -1;
        }
        if (oldp && oldlenp && *oldlenp >= sizeof(int)) {
            *(int *)oldp = lvl;
            *oldlenp = sizeof(int);
        }
        return 0;
    }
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

static void write_file_str(const char *path, const char *content) {
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "FAIL: fopen(%s) errno=%d\n", path, errno);
        g_fail++;
        return;
    }
    fputs(content, f);
    fclose(f);
    static time_t bump = 1798800000;
    bump += 2;
    struct utimbuf ut = { bump, bump };
    utime(path, &ut);
}

static char *read_repo_file(const char *rel) {
    char p1[512], p2[512];
    snprintf(p1, sizeof(p1), "%s", rel);
    snprintf(p2, sizeof(p2), "../%s", rel);
    FILE *f = fopen(p1, "rb");
    if (!f) f = fopen(p2, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (4 << 20)) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nr = fread(buf, 1, (size_t)sz, f);
    buf[nr] = '\0';
    fclose(f);
    return buf;
}

static void reset_env(void) {
    mkdir(CONFIG_DIR, 0755);
    unlink(PULSE_CONFIG_PATH);
    unlink(BGKILL_CONFIG_PATH);
    unlink(PULSE_STATE_PATH);
    unlink(PULSE_STATE_TMP_PATH);

    mock_clear_all();
    test_logs_reset();
    jp_rbs_test_acquire_fn = mock_rbs_acquire;
    jp_rbs_test_invalidate_fn = mock_rbs_invalidate;
    jp_rbs_test_is_valid_fn = mock_rbs_is_valid;
    jp_rbs_test_wake_tick_us = 1000;  /* 1ms per 500ms logical tick */
    jp_rbs_test_poll_step_us = 1000;  /* 1ms per 100ms / 1s step */

    g_loglevel = JP_LOG_INFO;
    atomic_store(&g_diag_level, DIAG_OFF);
    atomic_store(&g_pulse_in_progress, 0);
    atomic_store(&g_pulse_current_pid, 0);
    atomic_store(&g_pulse_thread_running, 0);
    atomic_store(&g_pulse_stop_requested, 0);
    atomic_store(&g_pulse_queue_nonempty, 0);
    atomic_store(&g_pulse_wake_fail_log_mono, 0);
    g_pulse_thread_has_handle = 0;
    g_pulse_current_bid[0] = '\0';
    g_got_sigterm = 0;
    g_appmon_active = 1;

    pthread_rwlock_wrlock(&s_rule_lock);
    memset(g_pulse_rules, 0, sizeof(g_pulse_rules));
    g_npulse_rules = 0;
    memset(g_restart_rules, 0, sizeof(g_restart_rules));
    g_nrestart_rules = 0;
    pthread_rwlock_unlock(&s_rule_lock);
    g_pulse_cfg_file_absent = 1;
    g_pulse_cfg_first_load = 1;
    g_pulse_cfg_bad_count = 0;
    memset(&s_pulse_cfg_stamp, 0, sizeof(s_pulse_cfg_stamp));

    pthread_mutex_lock(&s_pulse_mutex);
    memset(g_pulse_app_states, 0, sizeof(g_pulse_app_states));
    g_npulse_app_states = 0;
    g_pulse_global_today_count = 0;
    g_pulse_global_today_date[0] = '\0';
    g_pulse_ctrl_global_today_count = 0;
    memset(g_pulse_queue, 0, sizeof(g_pulse_queue));
    g_npulse_queue = 0;
    pthread_mutex_unlock(&s_pulse_mutex);

    memset(g_bgkill_rules, 0, sizeof(g_bgkill_rules));
    g_nbgkill_rules = 0;
    g_bgkill_master = 1;
    g_bgkill_cfg_file_absent = 1;
    memset(&s_bgkill_cfg_stamp, 0, sizeof(s_bgkill_cfg_stamp));
    memset(g_bgkill_rule_states, 0, sizeof(g_bgkill_rule_states));
    g_nbgkill_rule_states = 0;

    pthread_mutex_lock(&s_nofreeze_mutex);
    memset(g_bgkill_nofreeze, 0, sizeof(g_bgkill_nofreeze));
    g_nbgkill_nofreeze = 0;
    memset(g_pulse_wake_nofreeze, 0, sizeof(g_pulse_wake_nofreeze));
    g_npulse_wake_nofreeze = 0;
    pthread_mutex_unlock(&s_nofreeze_mutex);

    memset(g_bid_cache, 0, sizeof(g_bid_cache));
    g_bid_cache_head = 0;
    s_napp_procs = 0;
    s_round_epoch++;
}

/* [1] True-frozen predicate full matrix */
static void test_1_truly_frozen_matrix(void) {
    CHECK(jp_memstat_is_truly_frozen(0x0U) == 0, "0x0 active -> not truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x1U) == 0, "0x1 suspended -> not truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x7U) == 0, "0x7 S|F|T thawed -> not truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x5U) == 0, "0x5 S|T -> not truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x47U) == 0, "0x47 Assertion|S|F|T -> not truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x2U) == 1, "0x2 F only -> truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x3U) == 1, "0x3 S|F -> truly frozen");
    CHECK(jp_memstat_is_truly_frozen(0x43U) == 1, "0x43 Assertion|S|F -> truly frozen");
    printf("[1] True-frozen predicate full matrix OK\n");
}

/* [2] pulse.txt config parsing matrix + unresponsive clear + deadline helper */
static void test_2_pulse_cfg_parsing(void) {
    reset_env();
    const char *cfg =
        "bid:com.app.old6 on target=400 n=10 daymax=5 delay_s=20\n"
        "bid:com.app.wake0 on target=400 n=10 daymax=5 delay_s=20 wake=0\n"
        "bid:com.app.wake1a on target=400 n=10 daymax=5 delay_s=0 wake=1\n"
        "bid:com.app.wake1b on target=400 n=10 daymax=5 delay_s=60 wake=1\n"
        "bid:com.app.wake1c on target=400 n=10 daymax=5 delay_s=600 wake=1\n"
        "bid:com.app.rev on target=400 n=10 daymax=5 wake=1 delay_s=120\n"
        "bid:com.bad.d21 on target=400 n=10 daymax=5 delay_s=21 wake=0\n"
        "bid:com.bad.d601 on target=400 n=10 daymax=5 delay_s=601 wake=1\n"
        "bid:com.bad.w2 on target=400 n=10 daymax=5 delay_s=10 wake=2\n"
        "bid:com.bad.wyes on target=400 n=10 daymax=5 delay_s=10 wake=yes\n"
        "bid:com.bad.dup on target=400 n=10 daymax=5 wake=1 wake=1\n"
        "bid:com.bad.t8 on target=400 n=10 daymax=5 delay_s=10 wake=1 extra=1\n";
    write_file_str(PULSE_CONFIG_PATH, cfg);
    CHECK(pulse_load_config() == 0, "pulse_load_config loads mixed valid/invalid lines");
    CHECK(g_npulse_rules == 6, "exactly 6 valid rules parsed");
    CHECK(g_pulse_cfg_bad_count == 6, "exactly 6 invalid lines rejected");

    pulse_rule_t r;
    CHECK(pulse_find_rule("com.app.old6", &r) && r.wake == 0 && r.delay_s == 20, "6-token default wake=0");
    CHECK(pulse_rule_deadline_sec(&r) == 25, "wake=0 deadline == 25");
    CHECK(pulse_find_rule("com.app.wake0", &r) && r.wake == 0 && r.delay_s == 20, "7-token wake=0");
    CHECK(pulse_find_rule("com.app.wake1a", &r) && r.wake == 1 && r.delay_s == 0, "wake=1 delay_s=0");
    CHECK(pulse_rule_deadline_sec(&r) == 30, "wake=1 delay_s=0 deadline == 30");
    CHECK(pulse_find_rule("com.app.wake1b", &r) && r.wake == 1 && r.delay_s == 60, "wake=1 delay_s=60");
    CHECK(pulse_rule_deadline_sec(&r) == 90, "wake=1 delay_s=60 deadline == 90");
    CHECK(pulse_find_rule("com.app.wake1c", &r) && r.wake == 1 && r.delay_s == 600, "wake=1 delay_s=600");
    CHECK(pulse_rule_deadline_sec(&r) == 630, "wake=1 delay_s=600 deadline == 630");
    CHECK(pulse_find_rule("com.app.rev", &r) && r.wake == 1 && r.delay_s == 120, "reverse order wake=1 delay_s=120");
    CHECK(pulse_rule_deadline_sec(&r) == 150, "wake=1 delay_s=120 deadline == 150");

    /* wake 0<->1 change clears unresponsive */
    char today[16] = {0};
    pulse_get_local_date_str(today, sizeof(today));
    pthread_mutex_lock(&s_pulse_mutex);
    pulse_app_state_t *st = pulse_get_app_state("com.app.old6", today);
    CHECK(st != NULL, "get state for com.app.old6");
    st->unresponsive = 1;
    st->unresponsive_until = time(NULL) + 3600;
    st->no_drop_pulses = 2;
    pthread_mutex_unlock(&s_pulse_mutex);

    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.app.old6 on target=400 n=10 daymax=5 delay_s=20 wake=1\n");
    CHECK(pulse_load_config() == 0, "reload wake=0->1");
    pthread_mutex_lock(&s_pulse_mutex);
    st = pulse_get_app_state("com.app.old6", today);
    CHECK(st && st->unresponsive == 0 && st->no_drop_pulses == 0,
          "wake 0->1 change clears unresponsive and no_drop_pulses");
    st->unresponsive = 1;
    st->unresponsive_until = time(NULL) + 3600;
    pthread_mutex_unlock(&s_pulse_mutex);

    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.app.old6 on target=400 n=10 daymax=5 delay_s=20 wake=0\n");
    CHECK(pulse_load_config() == 0, "reload wake=1->0");
    pthread_mutex_lock(&s_pulse_mutex);
    st = pulse_get_app_state("com.app.old6", today);
    CHECK(st && st->unresponsive == 0, "wake 1->0 change clears unresponsive");
    pthread_mutex_unlock(&s_pulse_mutex);

    printf("[2] pulse.txt 6/7-token wake & delay_s parsing + deadline OK\n");
}

/* Pure small-CLOCK_MONOTONIC window helpers (v0.11.1) */
static void jp_test_pick_reval_window(time_t real_mono, int *out_delay_s, time_t *out_bg_start) {
    if (real_mono > 200) {
        *out_delay_s = 120;
        *out_bg_start = real_mono - 125;
    } else if (real_mono > 15) {
        *out_delay_s = 10;
        *out_bg_start = real_mono - 12;
    } else {
        *out_delay_s = 0;
        *out_bg_start = (real_mono > 1) ? (real_mono - 1) : 1;
    }
}

static time_t jp_test_safe_bg_start(time_t real_mono, time_t pref_elapsed) {
    if (real_mono > pref_elapsed) return real_mono - pref_elapsed;
    return (real_mono > 1) ? (real_mono - 1) : 1;
}

/* [3] pulse_next_wait_ms, pulse_check_candidate & pulse_revalidate_conditions */
static void test_3_candidate_revalidate_wait(void) {
    reset_env();
    const char *wx_dir = "/var/containers/Bundle/Application/WX11/WeChat.app";
    const char *wx_bin = "/var/containers/Bundle/Application/WX11/WeChat.app/WeChat";
    seed_bid_cache(wx_dir, "com.tencent.xin");

    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=10 wake=0\n");
    CHECK(pulse_load_config() == 0, "load wake=0 rule");

    char today[16] = {0};
    pulse_get_local_date_str(today, sizeof(today));
    time_t mono = 100000;
    mock_set_proc(534, 75, 0x7U, wx_bin, 487, 1000, 1, 9001);

    pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
    pulse_set_tracked_pid(st, 534);
    st->in_bg = 1;
    st->bg_start_mono = mono - 12;
    st->last_fg_seen_mono = mono - 12;
    st->first_bg_seen_mono = mono - 12;

    uint64_t fp = 0;
    int skip_ctrl = 0;
    /* wake=0 on 0x7 (S=1) must skip & set suspended_this_bg=1 */
    CHECK(pulse_check_candidate(&g_pulse_rules[0], st, 534, 75, wx_bin, mono, &fp, &skip_ctrl) == 0,
          "wake=0 skips S=1 (0x7)");
    CHECK(st->suspended_this_bg == 1, "wake=0 sets suspended_this_bg=1");

    /* Switch to wake=1 delay_s=120 */
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=120 wake=1\n");
    CHECK(pulse_load_config() == 0, "load wake=1 delay_s=120 rule");
    st->suspended_this_bg = 0;
    st->bg_start_mono = mono - 125;
    st->last_fg_seen_mono = mono - 125;
    st->first_bg_seen_mono = mono - 125;

    /* 0x7 thawed suspended -> passes candidate & revalidate under NORMAL(1) and WARN(2) */
    g_mock_pressure_level = 1;
    g_mock_pressure_rc = 0;
    CHECK(pulse_check_candidate(&g_pulse_rules[0], st, 534, 75, wx_bin, mono, &fp, &skip_ctrl) == 1,
          "wake=1 allows 0x7 in candidate");
    /* Use real mono for revalidate since it calls clock_gettime(CLOCK_MONOTONIC).
     * Fresh CI runners may have CLOCK_MONOTONIC < 125s (short uptime), which
     * would make bg_start_mono <= 0 and hit the not-tracked sentinel; shrink
     * the delay/elapsed pair so bg_start stays positive on any uptime. */
    time_t real_mono = mono_now();
    int reval_delay_s = 120;
    time_t reval_bg_start = 0;
    jp_test_pick_reval_window(real_mono, &reval_delay_s, &reval_bg_start);
    if (reval_delay_s != 120) {
        char cfg_line[128];
        snprintf(cfg_line, sizeof(cfg_line),
                 "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=%d wake=1\n",
                 reval_delay_s);
        write_file_str(PULSE_CONFIG_PATH, cfg_line);
        CHECK(pulse_load_config() == 0, "load wake=1 small-mono delay rule");
    }
    st->bg_start_mono = reval_bg_start;
    st->last_fg_seen_mono = reval_bg_start;
    st->first_bg_seen_mono = reval_bg_start;
    CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 1,
          "wake=1 revalidate allows 0x7 under pressure=1");

    g_mock_pressure_level = 2;
    CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 1,
          "wake=1 revalidate allows 0x7 under pressure=2 (WARN)");

    /* pressure=4 (CRITICAL) -> rejected */
    g_mock_pressure_level = 4;
    CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 0,
          "wake=1 revalidate rejects pressure=4 (CRITICAL)");
    CHECK(st->suspended_this_bg == 0, "pressure_crit does not latch suspended_this_bg");

    /* sysctlbyname error -> fail-closed rejected */
    g_mock_pressure_rc = -1;
    g_mock_pressure_errno = EIO;
    CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 0,
          "wake=1 revalidate fail-closed on sysctl error");
    g_mock_pressure_rc = 0;
    g_mock_pressure_level = 1;

    /* 0x3 truly frozen -> hard rejected in both candidate & revalidate */
    mock_set_proc(534, 75, 0x3U, wx_bin, 487, 1000, 1, 9001);
    CHECK(pulse_check_candidate(&g_pulse_rules[0], st, 534, 75, wx_bin, real_mono, &fp, &skip_ctrl) == 0,
          "wake=1 candidate hard-rejects 0x3 truly frozen");
    CHECK(st->suspended_this_bg == 1, "wake=1 sets suspended_this_bg=1 on 0x3");
    st->suspended_this_bg = 0;
    CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 0,
          "wake=1 revalidate hard-rejects 0x3 truly frozen");
    CHECK(st->suspended_this_bg == 1, "wake=1 revalidate sets suspended_this_bg=1 on 0x3");

    /* pulse_next_wait_ms: wake=1 delay_s=120 does NOT shrink to 5s during wait period.
     * Restore the delay_s=120 rule first (small-mono path above may have
     * swapped in delay_s=10); next_wait uses the fake mono clock, so the
     * 120s delay is safe regardless of real uptime. */
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=120 wake=1\n");
    CHECK(pulse_load_config() == 0, "reload wake=1 delay_s=120 for next_wait");
    st->suspended_this_bg = 0;
    g_appmon_active = 0; /* even without APPMON, wake=1 sleeps smoothly without 5s spam */
    st->bg_start_mono = mono - 20;
    st->last_fg_seen_mono = mono - 20;
    st->first_bg_seen_mono = mono - 20;
    int open = 0, reason = 0;
    int w_far = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 1 && w_far == 60000, "wake=1 delay_s=120 rem=100s stays at default 60000ms (no 5s spam)");

    st->bg_start_mono = mono - 105;
    st->last_fg_seen_mono = mono - 105;
    st->first_bg_seen_mono = mono - 105;
    int w_near = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 1 && w_near == 15000, "wake=1 delay_s=120 rem=15s wakes precisely at 15000ms");

    /* Invariant check across range [0..160s] */
    for (int el = 0; el <= 160; el += 7) {
        st->bg_start_mono = mono - el;
        st->last_fg_seen_mono = mono - el;
        st->first_bg_seen_mono = mono - el;
        int w = pulse_next_wait_ms(mono, 60, &open, &reason);
        CHECK(w >= 1 && w <= 60000, "pulse_next_wait_ms always in [1, default_secs*1000]");
    }
    /* Past deadline (120+30=150) -> gate closed */
    st->bg_start_mono = mono - 151;
    st->last_fg_seen_mono = mono - 151;
    st->first_bg_seen_mono = mono - 151;
    int w_past = pulse_next_wait_ms(mono, 60, &open, &reason);
    CHECK(open == 0 && w_past == 60000, "past wake deadline (150s) closes gate");

    /* [3b] Exhaustive small-CLOCK_MONOTONIC helper invariants & live fallback branch checks */
    {
        const time_t samples[] = { 1, 2, 5, 10, 12, 15, 16, 61, 62, 63, 124, 125, 200, 201, 50000 };
        size_t ns = sizeof(samples) / sizeof(samples[0]);
        for (size_t i = 0; i < ns; i++) {
            time_t m = samples[i];
            int ds = -1;
            time_t bg = 0;
            jp_test_pick_reval_window(m, &ds, &bg);
            CHECK(bg >= 1 && (m - bg) >= ds && (m - bg) < (ds + 30),
                  "3b jp_test_pick_reval_window invariant holds for all small/large uptime");
            time_t sbg = jp_test_safe_bg_start(m, 62);
            CHECK(sbg >= 1 && (m - sbg) >= 0 && (m - sbg) < 90,
                  "3b jp_test_safe_bg_start invariant holds for all small/large uptime");
        }

        /* Live branch verification: delay_s=0 fallback config end-to-end */
        write_file_str(PULSE_CONFIG_PATH,
            "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=0 wake=1\n");
        CHECK(pulse_load_config() == 0, "3b load delay_s=0 wake=1 fallback rule");
        time_t rm0 = mono_now();
        time_t bg0 = (rm0 > 1) ? (rm0 - 1) : 1;
        st->suspended_this_bg = 0;
        st->bg_start_mono = bg0;
        st->last_fg_seen_mono = bg0;
        st->first_bg_seen_mono = bg0;
        g_mock_pressure_level = 1;
        g_mock_pressure_rc = 0;
        mock_set_proc(534, 75, 0x7U, wx_bin, 487, 1000, 1, 9001);
        CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 1,
              "3b delay_s=0 live revalidate allows 0x7");
        mock_set_proc(534, 75, 0x3U, wx_bin, 487, 1000, 1, 9001);
        CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 0 &&
              st->suspended_this_bg == 1,
              "3b delay_s=0 live revalidate rejects 0x3 and latches suspended_this_bg");
        st->suspended_this_bg = 0;
        CHECK(pulse_check_candidate(&g_pulse_rules[0], st, 534, 75, wx_bin, rm0, &fp, &skip_ctrl) == 0 &&
              st->suspended_this_bg == 1,
              "3b delay_s=0 live candidate rejects 0x3 and latches suspended_this_bg");

        /* Live branch verification: delay_s=10 small-offset fallback config */
        write_file_str(PULSE_CONFIG_PATH,
            "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=10 wake=1\n");
        CHECK(pulse_load_config() == 0, "3b load delay_s=10 wake=1 fallback rule");
        time_t rm10 = mono_now();
        if (rm10 > 15) {
            time_t bg10 = rm10 - 12;
            st->suspended_this_bg = 0;
            st->bg_start_mono = bg10;
            st->last_fg_seen_mono = bg10;
            st->first_bg_seen_mono = bg10;
            mock_set_proc(534, 75, 0x7U, wx_bin, 487, 1000, 1, 9001);
            CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 1,
                  "3b delay_s=10 live revalidate allows 0x7");
            mock_set_proc(534, 75, 0x3U, wx_bin, 487, 1000, 1, 9001);
            CHECK(pulse_revalidate_conditions(534, "com.tencent.xin", &fp) == 0 &&
                  st->suspended_this_bg == 1,
                  "3b delay_s=10 live revalidate rejects 0x3 and latches suspended_this_bg");
        }
        /* Parameterized candidate check for delay_s=10 with small mono=16 (bg=4) */
        st->suspended_this_bg = 0;
        st->bg_start_mono = 4;
        st->last_fg_seen_mono = 4;
        st->first_bg_seen_mono = 4;
        mock_set_proc(534, 75, 0x7U, wx_bin, 487, 1000, 1, 9001);
        CHECK(pulse_check_candidate(&g_pulse_rules[0], st, 534, 75, wx_bin, 16, &fp, &skip_ctrl) == 1,
              "3b delay_s=10 candidate allows 0x7 at small mono=16");
        mock_set_proc(534, 75, 0x3U, wx_bin, 487, 1000, 1, 9001);
        CHECK(pulse_check_candidate(&g_pulse_rules[0], st, 534, 75, wx_bin, 16, &fp, &skip_ctrl) == 0 &&
              st->suspended_this_bg == 1,
              "3b delay_s=10 candidate rejects 0x3 at small mono=16");

        /* Restore delay_s=120 rule cleanly */
        write_file_str(PULSE_CONFIG_PATH,
            "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=120 wake=1\n");
        CHECK(pulse_load_config() == 0, "3b restore delay_s=120 rule");
        st->suspended_this_bg = 0;
    }

    printf("[3] pulse_next_wait_ms & candidate/revalidate gates OK\n");
}

/* [4] pulse_wake_nofreeze <-> bgkill_nofreeze bidirectional cooperation + PID reuse + cleanups */
static void test_4_nofreeze_cooperation(void) {
    reset_env();
    const char *wx_dir = "/var/containers/Bundle/Application/WX44/WeChat.app";
    const char *wx_bin = "/var/containers/Bundle/Application/WX44/WeChat.app/WeChat";
    const char *other_dir = "/var/containers/Bundle/Application/OT44/Other.app";
    const char *other_bin = "/var/containers/Bundle/Application/OT44/Other.app/Other";
    seed_bid_cache(wx_dir, "com.tencent.xin");
    seed_bid_cache(other_dir, "com.other.app");

    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=60 wake=1\n");
    CHECK(pulse_load_config() == 0, "load wake=1 delay_s=60 rule");

    mock_set_proc(7001, 30, 0x1U, wx_bin, 500, 2000, 1, 77001);
    memorystatus_priority_entry_t list[1];
    memset(list, 0, sizeof(list));
    list[0].pid = 7001;
    list[0].priority = 30;
    list[0].state = 0x1U;

    /* 4.1 Standalone pulse(wake=1, delay_s=60) applies flags=0 during wait */
    s_round_epoch++;
    pulse_round(list, 1);
    CHECK(mock_count_freeze_calls(7001, 0) == 1, "4.1 standalone wake=1 applies cmd 18 flags=0");
    CHECK(g_npulse_wake_nofreeze == 1, "4.1 pulse_wake_nofreeze tracks 1 slot");

    /* 4.2 FG transition restores flags=1 */
    list[0].priority = BAND_FOREGROUND;
    list[0].state = 0x0U;
    mock_set_proc(7001, BAND_FOREGROUND, 0x0U, wx_bin, 500, 2000, 1, 77001);
    s_round_epoch++;
    pulse_round(list, 1);
    CHECK(mock_count_freeze_calls(7001, 1) == 1, "4.2 FG restores flags=1");
    CHECK(g_npulse_wake_nofreeze == 0, "4.2 slot cleared after FG restore");

    /* 4.3 Back to BG -> re-applies flags=0; wake=1->0 config change restores flags=1 */
    mock_clear_freeze_calls();
    list[0].priority = 30;
    list[0].state = 0x1U;
    mock_set_proc(7001, 30, 0x1U, wx_bin, 500, 2000, 1, 77001);
    s_round_epoch++;
    pulse_round(list, 1);
    CHECK(mock_count_freeze_calls(7001, 0) == 1, "4.3 re-applies flags=0 in BG");

    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=20 wake=0\n");
    CHECK(pulse_load_config() == 0, "4.3 reload wake=1->0");
    CHECK(mock_count_freeze_calls(7001, 1) == 1, "4.3 wake=1->0 restores flags=1");

    /* 4.4 PID reuse safety: system process or different app -> refuse flags=1 */
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=60 wake=1\n");
    CHECK(pulse_load_config() == 0, "4.4 re-enable wake=1");
    mock_clear_freeze_calls();
    pulse_wake_nofreeze_apply("com.tencent.xin", 7001, 30, 0x1U, 1, mono_now());
    CHECK(mock_count_freeze_calls(7001, 0) == 1, "4.4 applied flags=0");

    /* Reuse PID 7001 as system daemon */
    mock_set_proc(7001, 30, 0x0U, "/usr/libexec/SpringBoard", 100, 3000, 2, 99999);
    pulse_wake_nofreeze_restore_all("shutdown");
    CHECK(mock_count_freeze_calls(7001, 1) == 0, "4.4 refuses flags=1 on system process PID reuse");

    /* Reuse PID 7002 as different App */
    mock_clear_freeze_calls();
    mock_set_proc(7002, 30, 0x1U, wx_bin, 500, 2000, 1, 77002);
    pulse_wake_nofreeze_apply("com.tencent.xin", 7002, 30, 0x1U, 1, mono_now());
    mock_set_proc(7002, 30, 0x1U, other_bin, 200, 2000, 1, 77002);
    pulse_wake_nofreeze_restore_all("shutdown");
    CHECK(mock_count_freeze_calls(7002, 1) == 0, "4.4 refuses flags=1 when path belongs to different App");

    /* 4.5 TTL reap (>660s) restores flags=1 */
    mock_clear_freeze_calls();
    mock_set_proc(7003, 30, 0x1U, wx_bin, 500, 2000, 1, 77003);
    time_t t0 = 50000;
    pulse_wake_nofreeze_apply("com.tencent.xin", 7003, 30, 0x1U, 1, t0);
    pulse_wake_nofreeze_reap_expired(t0 + PULSE_WAKE_NOFREEZE_TTL_SEC - 1);
    CHECK(mock_count_freeze_calls(7003, 1) == 0, "4.5 before TTL does not reap");
    pulse_wake_nofreeze_reap_expired(t0 + PULSE_WAKE_NOFREEZE_TTL_SEC);
    CHECK(mock_count_freeze_calls(7003, 1) == 1, "4.5 at TTL >=660s reaps and restores flags=1");

    /* 4.6 Bidirectional cooperation order ①: both hold -> pulse off first (skip) -> bgkill off (restore) */
    mock_clear_freeze_calls();
    mock_set_proc(7004, 30, 0x1U, wx_bin, 500, 2000, 1, 77004);
    write_file_str(BGKILL_CONFIG_PATH, "master=1\nbid:com.tencent.xin on min=30 max=5 nofreeze=1\n");
    bgkill_load_config();
    bgkill_nofreeze_apply("com.tencent.xin", 7004, 30, 0x1U, 1, mono_now());
    pulse_wake_nofreeze_apply("com.tencent.xin", 7004, 30, 0x1U, 1, mono_now());
    CHECK(g_nbgkill_nofreeze == 1 && g_npulse_wake_nofreeze == 1, "4.6 both hold (com.tencent.xin, 7004)");

    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=20 wake=0\n");
    pulse_load_config();
    CHECK(mock_count_freeze_calls(7004, 1) == 0,
          "4.6 order1: pulse wake=0 skips flags=1 while bgkill holds");
    CHECK(g_npulse_wake_nofreeze == 0 && g_nbgkill_nofreeze == 1,
          "4.6 order1: only pulse slot removed");

    write_file_str(BGKILL_CONFIG_PATH, "master=1\nbid:com.tencent.xin on min=30 max=5 nofreeze=0\n");
    bgkill_load_config();
    CHECK(mock_count_freeze_calls(7004, 1) == 1,
          "4.6 order1: bgkill nofreeze=0 restores flags=1 once pulse released");

    /* 4.7 Bidirectional cooperation order ②: both hold -> bgkill off first (skip) -> pulse off (restore) */
    mock_clear_freeze_calls();
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    write_file_str(BGKILL_CONFIG_PATH, "master=1\nbid:com.tencent.xin on min=30 max=5 nofreeze=1\n");
    bgkill_load_config();
    bgkill_nofreeze_apply("com.tencent.xin", 7004, 30, 0x1U, 1, mono_now());
    pulse_wake_nofreeze_apply("com.tencent.xin", 7004, 30, 0x1U, 1, mono_now());

    write_file_str(BGKILL_CONFIG_PATH, "master=1\nbid:com.tencent.xin on min=30 max=5 nofreeze=0\n");
    bgkill_load_config();
    CHECK(mock_count_freeze_calls(7004, 1) == 0,
          "4.7 order2: bgkill nofreeze=0 skips flags=1 while pulse holds");
    CHECK(g_nbgkill_nofreeze == 0 && g_npulse_wake_nofreeze == 1,
          "4.7 order2: only bgkill slot removed");

    pulse_wake_nofreeze_restore_bid_pid("com.tencent.xin", 7004, "pulse_done");
    CHECK(mock_count_freeze_calls(7004, 1) == 1,
          "4.7 order2: pulse finish restores flags=1 once bgkill released");

    printf("[4] pulse_wake_nofreeze <-> bgkill_nofreeze cooperation & safety OK\n");
}

/* 4.8 (P2-1): High-frequency concurrent bgkill vs pulse apply/restore logic consistency */
typedef struct {
    const char *bid;
    pid_t pid;
    int rounds;
    int end_hold;
    int is_pulse;
} nf_race_arg_t;

static void *nf_race_worker(void *arg) {
    nf_race_arg_t *a = (nf_race_arg_t *)arg;
    for (int i = 0; i < a->rounds; i++) {
        if (a->is_pulse) {
            pulse_wake_nofreeze_apply(a->bid, a->pid, 30, 0x1U, 1, 10000 + i * 40);
            if ((i & 1) == 0) sched_yield();
            pulse_wake_nofreeze_restore_bid_pid(a->bid, a->pid, "race_p");
        } else {
            bgkill_nofreeze_apply(a->bid, a->pid, 30, 0x1U, 1, 10000 + i * 40);
            if ((i & 1) == 1) sched_yield();
            bgkill_nofreeze_restore_bid(a->bid, "race_b");
        }
    }
    if (a->end_hold) {
        if (a->is_pulse) {
            pulse_wake_nofreeze_apply(a->bid, a->pid, 30, 0x1U, 1, 50000);
        } else {
            bgkill_nofreeze_apply(a->bid, a->pid, 30, 0x1U, 1, 50000);
        }
    }
    return NULL;
}

static void test_4_r1_regressions(void) {
    const char *wx_dir = "/var/containers/Bundle/Application/WXR1/WeChat.app";
    const char *wx_bin = "/var/containers/Bundle/Application/WXR1/WeChat.app/WeChat";

    /* 4.8 (P2-1): 4 phases x 60 concurrent rounds (240 total >= 200), testing all 4 end-hold states */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    mock_set_proc(7010, 30, 0x1U, wx_bin, 500, 2000, 1, 77010);
    const int phase_holds[4][2] = { {1, 1}, {1, 0}, {0, 1}, {0, 0} };
    for (int ph = 0; ph < 4; ph++) {
        nf_race_arg_t arg_b = { .bid = "com.tencent.xin", .pid = 7010, .rounds = 60, .end_hold = phase_holds[ph][0], .is_pulse = 0 };
        nf_race_arg_t arg_p = { .bid = "com.tencent.xin", .pid = 7010, .rounds = 60, .end_hold = phase_holds[ph][1], .is_pulse = 1 };
        pthread_t th_b, th_p;
        CHECK(pthread_create(&th_b, NULL, nf_race_worker, &arg_b) == 0, "4.8 spawn bgkill thread");
        CHECK(pthread_create(&th_p, NULL, nf_race_worker, &arg_p) == 0, "4.8 spawn pulse thread");
        pthread_join(th_b, NULL);
        pthread_join(th_p, NULL);

        pthread_mutex_lock(&s_nofreeze_mutex);
        int bgk_h = bgkill_nofreeze_holds_bid_pid_locked("com.tencent.xin", 7010);
        int pls_h = pulse_wake_nofreeze_holds_bid_pid_locked("com.tencent.xin", 7010);
        pthread_mutex_unlock(&s_nofreeze_mutex);
        int kf = mock_get_pid_freezable(7010);
        CHECK(bgk_h == phase_holds[ph][0] && pls_h == phase_holds[ph][1],
              "4.8 phase sync point holds match expected");
        CHECK((kf == 0) == (bgk_h || pls_h),
              "4.8 kernel freezable==0 iff (bgkill_holds || pulse_holds)");
    }

    /* 4.9 (P2-2): Full table zero cmd 18 flags=0 leak for both pulse_wake_nofreeze and bgkill_nofreeze */
    static char full_dirs[34][96];
    static char full_bins[34][128];
    static char full_bids[34][48];

    reset_env();
    for (int i = 0; i <= PULSE_MAX_RULES; i++) {
        snprintf(full_dirs[i], sizeof(full_dirs[i]), "/var/containers/Bundle/Application/FP%02d/App%02d.app", i, i);
        snprintf(full_bins[i], sizeof(full_bins[i]), "/var/containers/Bundle/Application/FP%02d/App%02d.app/App%02d", i, i, i);
        snprintf(full_bids[i], sizeof(full_bids[i]), "com.full.p%02d", i);
        seed_bid_cache(full_dirs[i], full_bids[i]);
        mock_set_proc(8000 + i, 30, 0x1U, full_bins[i], 450, 2000, 1, 88000ULL + (uint64_t)i);
    }
    for (int i = 0; i < PULSE_MAX_RULES; i++) {
        pulse_wake_nofreeze_apply(full_bids[i], 8000 + i, 30, 0x1U, 1, 30000);
    }
    CHECK(g_npulse_wake_nofreeze == PULSE_MAX_RULES, "4.9 pulse_wake_nofreeze table filled to PULSE_MAX_RULES");
    {
        int before0 = mock_get_freeze_flags0_total();
        pulse_wake_nofreeze_apply(full_bids[PULSE_MAX_RULES], 8000 + PULSE_MAX_RULES, 30, 0x1U, 1, 30000);
        int after0 = mock_get_freeze_flags0_total();
        CHECK(after0 - before0 == 0, "4.9 pulse 33rd bid full table issues 0 cmd 18 flags=0");
        CHECK(mock_get_pid_freezable(8000 + PULSE_MAX_RULES) == 1, "4.9 pulse 33rd bid remains freezable=1");
    }

    reset_env();
    for (int i = 0; i <= BGKILL_MAX_RULES; i++) {
        snprintf(full_dirs[i], sizeof(full_dirs[i]), "/var/containers/Bundle/Application/FB%02d/App%02d.app", i, i);
        snprintf(full_bins[i], sizeof(full_bins[i]), "/var/containers/Bundle/Application/FB%02d/App%02d.app/App%02d", i, i, i);
        snprintf(full_bids[i], sizeof(full_bids[i]), "com.full.b%02d", i);
        seed_bid_cache(full_dirs[i], full_bids[i]);
        mock_set_proc(8100 + i, 30, 0x1U, full_bins[i], 450, 2000, 1, 89000ULL + (uint64_t)i);
    }
    for (int i = 0; i < BGKILL_MAX_RULES; i++) {
        bgkill_nofreeze_apply(full_bids[i], 8100 + i, 30, 0x1U, 1, 30000);
    }
    CHECK(g_nbgkill_nofreeze == BGKILL_MAX_RULES, "4.9 bgkill_nofreeze table filled to BGKILL_MAX_RULES");
    {
        int before0 = mock_get_freeze_flags0_total();
        bgkill_nofreeze_apply(full_bids[BGKILL_MAX_RULES], 8100 + BGKILL_MAX_RULES, 30, 0x1U, 1, 30000);
        int after0 = mock_get_freeze_flags0_total();
        CHECK(after0 - before0 == 0, "4.9 bgkill 33rd bid full table issues 0 cmd 18 flags=0");
        CHECK(mock_get_pid_freezable(8100 + BGKILL_MAX_RULES) == 1, "4.9 bgkill 33rd bid remains freezable=1");
    }

    /* 4.10 (P2-2): pulse_wake_nofreeze_apply transient fail -> 30s cooldown retry without JP_WARN spam */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    mock_set_proc(7020, 30, 0x1U, wx_bin, 500, 2000, 1, 77020);
    g_mock_freeze_rc = -1;
    g_mock_freeze_errno = EPERM;
    time_t t0 = 50000;
    pulse_wake_nofreeze_apply("com.tencent.xin", 7020, 30, 0x1U, 1, t0);
    CHECK(mock_count_freeze_calls(7020, 0) == 1, "4.10 initial fail issues 1 syscall");
    CHECK(test_logs_count_substr("wake_nofreeze_fail") == 1, "4.10 initial fail logs 1 JP_WARN");
    CHECK(g_npulse_wake_nofreeze == 1 && g_pulse_wake_nofreeze[0].nf_applied == 0,
          "4.10 initial fail records nf_applied=0");

    pulse_wake_nofreeze_apply("com.tencent.xin", 7020, 30, 0x1U, 1, t0 + 10);
    CHECK(mock_count_freeze_calls(7020, 0) == 1, "4.10 +10s inside 30s cooldown skips syscall");
    CHECK(test_logs_count_substr("wake_nofreeze_fail") == 1, "4.10 +10s still 1 JP_WARN");

    pulse_wake_nofreeze_apply("com.tencent.xin", 7020, 30, 0x1U, 1, t0 + 30);
    CHECK(mock_count_freeze_calls(7020, 0) == 2, "4.10 +30s retries syscall after cooldown");
    CHECK(test_logs_count_substr("wake_nofreeze_fail") == 1, "4.10 +30s retry fail does not spam JP_WARN");

    g_mock_freeze_rc = 0;
    g_mock_freeze_errno = 0;
    pulse_wake_nofreeze_apply("com.tencent.xin", 7020, 30, 0x1U, 1, t0 + 60);
    CHECK(mock_count_freeze_calls(7020, 0) == 3, "4.10 +60s retries syscall after 2nd cooldown");
    CHECK(g_npulse_wake_nofreeze == 1 && g_pulse_wake_nofreeze[0].nf_applied == 1 &&
          g_pulse_wake_nofreeze[0].nf_fail_logged == 0,
          "4.10 +60s retry succeeds -> nf_applied=1, nf_fail_logged=0");
    CHECK(mock_get_pid_freezable(7020) == 0, "4.10 +60s retry sets kernel freezable=0");
    CHECK(test_logs_count_substr("wake_nofreeze pid=7020 bid=com.tencent.xin rc=0") == 1,
          "4.10 +60s retry logs rc=0");

    /* 4.11 (P2-4): bgkill middle-slot deletion & reconcile_cfg array-shift safety */
    reset_env();
    const char *dir_a = "/var/containers/Bundle/Application/BKA/AppA.app";
    const char *bin_a = "/var/containers/Bundle/Application/BKA/AppA.app/AppA";
    const char *dir_b = "/var/containers/Bundle/Application/BKB/AppB.app";
    const char *bin_b = "/var/containers/Bundle/Application/BKB/AppB.app/AppB";
    const char *dir_c = "/var/containers/Bundle/Application/BKC/AppC.app";
    const char *bin_c = "/var/containers/Bundle/Application/BKC/AppC.app/AppC";
    seed_bid_cache(dir_a, "com.app.a");
    seed_bid_cache(dir_b, "com.app.b");
    seed_bid_cache(dir_c, "com.app.c");
    mock_set_proc(7031, 30, 0x1U, bin_a, 300, 2000, 1, 77031);
    mock_set_proc(7032, 30, 0x1U, bin_b, 300, 2000, 1, 77032);
    mock_set_proc(7033, 30, 0x1U, bin_c, 300, 2000, 1, 77033);
    write_file_str(BGKILL_CONFIG_PATH,
        "master=1\n"
        "bid:com.app.a on min=30 max=5 nofreeze=1\n"
        "bid:com.app.b on min=30 max=5 nofreeze=1\n"
        "bid:com.app.c on min=30 max=5 nofreeze=1\n");
    bgkill_load_config();
    bgkill_nofreeze_apply("com.app.a", 7031, 30, 0x1U, 1, 60000);
    bgkill_nofreeze_apply("com.app.b", 7032, 30, 0x1U, 1, 60000);
    bgkill_nofreeze_apply("com.app.c", 7033, 30, 0x1U, 1, 60000);
    CHECK(g_nbgkill_nofreeze == 3, "4.11 3 bgkill slots populated");

    /* Delete middle slot directly via restore_bid */
    bgkill_nofreeze_restore_bid("com.app.b", "mid_del");
    CHECK(g_nbgkill_nofreeze == 2, "4.11 middle slot removed -> 2 remain");
    CHECK(mock_count_freeze_calls(7032, 1) == 1 && mock_get_pid_freezable(7032) == 1,
          "4.11 only middle slot 7032 restored");
    CHECK(mock_count_freeze_calls(7031, 1) == 0 && mock_count_freeze_calls(7033, 1) == 0 &&
          mock_get_pid_freezable(7031) == 0 && mock_get_pid_freezable(7033) == 0,
          "4.11 outer slots 7031 & 7033 untouched");

    /* Re-apply middle slot then disable only middle slot via reconcile_cfg */
    mock_clear_freeze_calls();
    bgkill_nofreeze_apply("com.app.b", 7032, 30, 0x1U, 1, 60100);
    CHECK(g_nbgkill_nofreeze == 3 && mock_get_pid_freezable(7032) == 0, "4.11 re-applied middle slot");
    write_file_str(BGKILL_CONFIG_PATH,
        "master=1\n"
        "bid:com.app.a on min=30 max=5 nofreeze=1\n"
        "bid:com.app.b on min=30 max=5 nofreeze=0\n"
        "bid:com.app.c on min=30 max=5 nofreeze=1\n");
    bgkill_load_config();
    CHECK(g_nbgkill_nofreeze == 2, "4.11 reconcile_cfg keeps 2 slots");
    CHECK(mock_count_freeze_calls(7032, 1) == 1 && mock_get_pid_freezable(7032) == 1,
          "4.11 reconcile_cfg restores only disabled com.app.b");
    CHECK(mock_count_freeze_calls(7031, 1) == 0 && mock_count_freeze_calls(7033, 1) == 0 &&
          mock_get_pid_freezable(7031) == 0 && mock_get_pid_freezable(7033) == 0,
          "4.11 reconcile_cfg preserves com.app.a & com.app.c");
    bgkill_nofreeze_restore_all("shutdown");
    CHECK(g_nbgkill_nofreeze == 0 && mock_get_pid_freezable(7031) == 1 && mock_get_pid_freezable(7033) == 1,
          "4.11 restore_all cleanly drains remaining slots");

    printf("[4b] r1 regressions 4.8-4.11 OK\n");
}

/* Helper to seed a trusted 0600 pulse.state owned by geteuid() for non-root Linux white-box runs */
static void seed_pulse_state_file(const char *bid, pid_t pid) {
    proc_identity_t ident;
    if (pulse_get_proc_identity(pid, &ident) != 0) return;
    unlink(PULSE_STATE_PATH);
    int fd = open(PULSE_STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    fchmod(fd, 0600);
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return; }
    fprintf(f, "pid=%d\n", (int)ident.pid);
    fprintf(f, "bid=%s\n", bid);
    fprintf(f, "start_sec=%llu\n", (unsigned long long)ident.start_sec);
    fprintf(f, "start_usec=%llu\n", (unsigned long long)ident.start_usec);
    fprintf(f, "uniqueid=%llu\n", (unsigned long long)ident.uniqueid);
    fprintf(f, "path=%s\n", ident.path);
    fprintf(f, "orig_active=2048\n");
    fprintf(f, "orig_active_attr=%u\n", (unsigned)MEMORYSTATUS_MEMLIMIT_ATTR_FATAL);
    fprintf(f, "orig_inactive=2048\n");
    fprintf(f, "orig_inactive_attr=%u\n", (unsigned)MEMORYSTATUS_MEMLIMIT_ATTR_FATAL);
    fprintf(f, "suspect=0\n");
    fprintf(f, "fmt_magic=%u\n", (unsigned)PULSE_STATE_FMT_MAGIC);
    fprintf(f, "self_written=1\n");
    fclose(f);
}

/* Helper to launch and join a pulse_worker_thread directly */
static void run_worker_once(const char *bid, pid_t pid, uint64_t fp_mb) {
    seed_pulse_state_file(bid, pid);
    pulse_queue_entry_t *arg = (pulse_queue_entry_t *)calloc(1, sizeof(pulse_queue_entry_t));
    rst_str_copy(arg->bid, sizeof(arg->bid), bid);
    arg->pid = pid;
    arg->fp_mb = fp_mb;
    arg->enqueued_mono = mono_now();
    arg->bg_lag = 0;
    arg->bg_lag_max = 0;
    arg->locked = 0;

    atomic_store_explicit(&g_pulse_current_pid, pid, memory_order_release);
    atomic_store_explicit(&g_pulse_in_progress, 1, memory_order_release);
    atomic_store_explicit(&g_pulse_thread_running, 1, memory_order_release);
    pthread_t th;
    int rc = pthread_create(&th, NULL, pulse_worker_thread, arg);
    CHECK(rc == 0, "pthread_create pulse_worker_thread");
    if (rc == 0) {
        pthread_join(th, NULL);
    } else {
        free(arg);
    }
}

/* Dynamic callbacks for [5] */
static void cb_drop_to_398(mock_proc_t *mp, int call_idx) {
    if (call_idx >= 3) mp->fp_bytes = 398ULL * 1024ULL * 1024ULL;
}
static void cb_drop_to_420_flat(mock_proc_t *mp, int call_idx) {
    if (call_idx >= 3) mp->fp_bytes = 420ULL * 1024ULL * 1024ULL;
}
static void cb_switch_to_fg(mock_proc_t *mp, int call_idx) {
    if (call_idx >= 3) {
        mp->priority = BAND_FOREGROUND;
        mp->state = 0x0U;
    }
}
static void cb_active_fast_target(mock_proc_t *mp, int call_idx) {
    if (call_idx >= 3) mp->fp_bytes = 350ULL * 1024ULL * 1024ULL;
}
static int g_mock_gradual_ticks_seen = 0;
static void cb_gradual_drop(mock_proc_t *mp, int call_idx) {
    /* Only count reads inside the wake loop (after cpu_start read #1 and before post-loop cpu_end read #2) */
    if (call_idx >= 3 && g_mock_cpu_read_total == 1) {
        int tick = call_idx - 2;
        g_mock_gradual_ticks_seen = tick;
        uint64_t drop = (tick <= 6) ? (uint64_t)tick : 6ULL;
        mp->fp_bytes = (487ULL - drop) * 1024ULL * 1024ULL;
    }
}
static void cb_trigger_pid_reused(mock_proc_t *mp, int call_idx) {
    if (call_idx == 3) {
        mp->uniqueid = 999999ULL;
    }
}
static void cb_trigger_gone(mock_proc_t *mp, int call_idx) {
    if (call_idx == 3) {
        mp->bsdinfo_ok = 0;
        mp->pidpath_ok = 0;
    }
}
static void cb_trigger_overridden_suspended(mock_proc_t *mp, int call_idx) {
    if (call_idx == 3) {
        mp->fp_bytes = 435ULL * 1024ULL * 1024ULL;
        g_mock_memlimit_props.memlimit_inactive = 1500;
        mp->state = JP_MEMSTAT_SUSPENDED;
    }
}

/* TSan stress thread */
typedef struct {
    const char *bid;
    pid_t pid;
    _Atomic int stop;
} tsan_main_arg_t;

static void *tsan_main_churn_thread(void *arg) {
    tsan_main_arg_t *a = (tsan_main_arg_t *)arg;
    for (int i = 0; i < 40 && !atomic_load(&a->stop); i++) {
        bgkill_nofreeze_apply(a->bid, a->pid, 75, 0x7U, 1, mono_now());
        if (i % 2 == 0) {
            write_file_str(PULSE_CONFIG_PATH,
                "bid:com.tencent.xin on target=400 n=0 daymax=20 delay_s=60 wake=1\n");
        } else {
            write_file_str(PULSE_CONFIG_PATH,
                "bid:com.tencent.xin on target=400 n=0 daymax=25 delay_s=60 wake=1\n");
        }
        pulse_load_config();
        bgkill_nofreeze_restore_bid(a->bid, "churn");
        usleep(500);
    }
    return NULL;
}

/* [5] pulse_worker_thread full wake-pulse white-box suite */
static void test_5_worker_wake_pulse(void) {
    const char *wx_dir = "/var/containers/Bundle/Application/WX55/WeChat.app";
    const char *wx_bin = "/var/containers/Bundle/Application/WX55/WeChat.app/WeChat";
    char today[16] = {0};

    /* 5a-1: Normal wake -> TARGET_REACHED (fp=487 -> 398 <= 400) */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(534, 75, 0x7U, wx_bin, 487, 1000, 1, 53401);
    pulse_wake_nofreeze_apply("com.tencent.xin", 534, 75, 0x7U, 1, mono_now());
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 534);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_drop_to_398;
    run_worker_once("com.tencent.xin", 534, 487);
    CHECK(g_mock_rbs_acquire_calls == 1, "5a-1 acquire called once");
    CHECK(g_mock_rbs_invalidate_calls == 1, "5a-1 invalidate called once");
    CHECK(g_mock_memlimit_last_armed == 573, "5a-1 armed L=ceil(487/0.85)=573");
    CHECK(g_mock_memlimit_set_nonfatal_ok == 1, "5a-1 armed non-fatal memlimit");
    CHECK(g_mock_memlimit_props.memlimit_inactive == 2048, "5a-1 restored original memlimit");
    CHECK(mock_count_freeze_calls(534, 1) == 1, "5a-1 restored freezable=1");
    CHECK(test_logs_count_substr("end=TARGET_REACHED") == 1 &&
          test_logs_count_substr("fp_end=398 wake=1 wake_ms=") == 1,
          "5a-1 summary logs TARGET_REACHED and fp_end=398 wake=1 wake_ms=");

    /* 5a-2: Normal wake -> WAKE_STABLE (fp=487 -> 420 flat 2s, target=350) */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(535, 75, 0x7U, wx_bin, 487, 1000, 1, 53501);
    pulse_wake_nofreeze_apply("com.tencent.xin", 535, 75, 0x7U, 1, mono_now());
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 535);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_drop_to_420_flat;
    run_worker_once("com.tencent.xin", 535, 487);
    CHECK(g_mock_rbs_acquire_calls == 1 && g_mock_rbs_invalidate_calls == 1,
          "5a-2 acquire=1 invalidate=1");
    CHECK(g_mock_memlimit_props.memlimit_inactive == 2048, "5a-2 restored original memlimit");
    CHECK(mock_count_freeze_calls(535, 1) == 1, "5a-2 restored freezable=1");
    CHECK(test_logs_count_substr("end=WAKE_STABLE") == 1 &&
          test_logs_count_substr("fp_end=420 wake=1 wake_ms=") == 1,
          "5a-2 summary logs WAKE_STABLE and fp_end=420 wake=1 wake_ms=");

    /* 5a-3 (P2-3): 1 MB / 500 ms gradual drop (487 -> 486..481 over 6 ticks, then flat 2.0s at 481) */
    reset_env();
    g_mock_gradual_ticks_seen = 0;
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(542, 75, 0x7U, wx_bin, 487, 1000, 1, 54201);
    pulse_wake_nofreeze_apply("com.tencent.xin", 542, 75, 0x7U, 1, mono_now());
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 542);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_gradual_drop;
    run_worker_once("com.tencent.xin", 542, 487);
    CHECK(g_mock_gradual_ticks_seen == 10,
          "5a-3 gradual 1MB/500ms drop does not early-exit at 2.5-3.0s; exits after 2.0s flat at tick 10");
    CHECK(test_logs_count_substr("end=WAKE_STABLE") == 1 &&
          test_logs_count_substr("fp_end=481 wake=1 wake_ms=") == 1,
          "5a-3 exits with WAKE_STABLE and fp_end=481 after true 2.0s flat at 481MB");
    CHECK(g_mock_rbs_acquire_calls == 1 && g_mock_rbs_invalidate_calls == 1,
          "5a-3 acquire=1 invalidate=1");

    /* 5b: Foreground race -> ABORT_FG, does NOT consume day_count, last_pulse_mono, global count, total or no_drop */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(536, 75, 0x7U, wx_bin, 487, 1000, 1, 53601);
    pulse_wake_nofreeze_apply("com.tencent.xin", 536, 75, 0x7U, 1, mono_now());
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 536);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_switch_to_fg;
    run_worker_once("com.tencent.xin", 536, 487);
    CHECK(g_mock_rbs_acquire_calls == 1 && g_mock_rbs_invalidate_calls == 1,
          "5b acquire=1 invalidate=1 on ABORT_FG");
    CHECK(g_mock_memlimit_props.memlimit_inactive == 2048, "5b memlimit restored on ABORT_FG");
    CHECK(mock_count_freeze_calls(536, 1) == 1, "5b freezable=1 restored on ABORT_FG");
    CHECK(test_logs_count_substr("end=ABORT_FG") == 1 &&
          test_logs_count_substr("fp_end=487 wake=1 wake_ms=") == 1,
          "5b logged end=ABORT_FG and fp_end=487 wake=1 wake_ms=");
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        CHECK(st->total_pulses == 0 && st->no_drop_pulses == 0 &&
              st->day_count == 0 && st->last_pulse_mono == 0 &&
              g_pulse_global_today_count == 0,
              "5b ABORT_FG does not consume day_count, last_pulse_mono, global count, total_pulses or no_drop_pulses");
    }

    /* 5c: acquire fails -> graceful degradation, zero memlimit writes, PULSE_WAKE_FAIL */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(537, 75, 0x7U, wx_bin, 487, 1000, 1, 53701);
    pulse_wake_nofreeze_apply("com.tencent.xin", 537, 75, 0x7U, 1, mono_now());
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 537);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_rbs_acquire_fail = 1;
    run_worker_once("com.tencent.xin", 537, 487);
    CHECK(g_mock_rbs_acquire_calls == 1 && g_mock_rbs_invalidate_calls == 0,
          "5c acquire=1 failed, invalidate=0");
    CHECK(g_mock_memlimit_set_calls == 0, "5c zero memlimit writes on acquire fail");
    CHECK(test_logs_count_substr("PULSE_WAKE_FAIL") == 1, "5c logged PULSE_WAKE_FAIL");
    CHECK(mock_count_freeze_calls(537, 1) == 1, "5c restored freezable=1");
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        CHECK(st->day_count == 0 && st->no_drop_pulses == 0,
              "5c day_count and no_drop unchanged on acquire fail");
    }

    /* 5d: unsuspend timeout -> PULSE_WAKE_TIMEOUT, zero memlimit writes, invalidate=1 */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(538, 75, 0x7U, wx_bin, 487, 1000, 1, 53801);
    pulse_wake_nofreeze_apply("com.tencent.xin", 538, 75, 0x7U, 1, mono_now());
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 538);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_rbs_unsuspend_on_acquire = 0; /* stays 0x7 */
    run_worker_once("com.tencent.xin", 538, 487);
    CHECK(g_mock_rbs_acquire_calls == 1 && g_mock_rbs_invalidate_calls == 1,
          "5d acquire=1 and invalidate=1 on unsuspend timeout");
    CHECK(g_mock_memlimit_set_calls == 0, "5d zero memlimit writes on timeout");
    CHECK(test_logs_count_substr("PULSE_WAKE_TIMEOUT") == 1, "5d logged PULSE_WAKE_TIMEOUT");
    CHECK(mock_count_freeze_calls(538, 1) == 1, "5d restored freezable=1");

    /* 5e: Stubborn app (2x no-drop) -> 6s early exit & sets unresponsive=1 */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    pulse_get_local_date_str(today, sizeof(today));
    for (int round = 0; round < 2; round++) {
        mock_set_proc(539, 75, 0x7U, wx_bin, 487, 1000, 1, 53901);
        g_mock_fp_step_cb = NULL; /* fp stays flat at 487 */
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 539);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
        run_worker_once("com.tencent.xin", 539, 487);
    }
    CHECK(test_logs_count_substr("end=WINDOW_END") == 2 &&
          test_logs_count_substr("fp_end=487 wake=1 wake_ms=") == 2,
          "5e stubborn WINDOW_END logs fp_end=487 wake=1 wake_ms= on both rounds");
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        CHECK(st->total_pulses == 2 && st->no_drop_pulses == 2 && st->unresponsive == 1 &&
              st->unresponsive_until > time(NULL),
              "5e 2x no-drop wake triggers unresponsive daily circuit breaker");
    }

    /* 5f: wake=1 on active S=0 process -> pulses directly, acquire=0 invalidate=0 */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(540, 30, 0x0U, wx_bin, 487, 1000, 1, 54001);
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 540);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_active_fast_target;
    run_worker_once("com.tencent.xin", 540, 487);
    CHECK(g_mock_rbs_acquire_calls == 0 && g_mock_rbs_invalidate_calls == 0,
          "5f S=0 active process skips RBS acquire/invalidate");
    CHECK(test_logs_count_substr("window=60s") == 1 &&
          test_logs_count_substr("ovr_rf=0 fp_end=350") == 1 &&
          test_logs_count_substr("wake=1 wake_ms=") == 0,
          "5f S=0 active process uses standard 60s format with ovr_rf=0 fp_end=350 and no wake=1 suffix");

    /* 5g: TSan concurrency stress (main thread churns bgkill_nofreeze + pulse_load_config while worker wakes/releases) */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=400 n=0 daymax=20 delay_s=60 wake=1\n");
    pulse_load_config();
    tsan_main_arg_t carg = { .bid = "com.tencent.xin", .pid = 541, .stop = 0 };
    mock_set_proc(541, 75, 0x7U, wx_bin, 487, 1000, 1, 54101);
    pthread_t churn_th;
    CHECK(pthread_create(&churn_th, NULL, tsan_main_churn_thread, &carg) == 0,
          "5g start TSan churn thread");
    for (int iter = 0; iter < 5; iter++) {
        mock_set_proc(541, 75, 0x7U, wx_bin, 487, 1000, 1, 54101);
        pulse_wake_nofreeze_apply("com.tencent.xin", 541, 75, 0x7U, 1, mono_now());
        pthread_mutex_lock(&s_pulse_mutex);
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        if (st) {
            pulse_set_tracked_pid(st, 541);
            st->in_bg = 1;
            st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
        }
        pthread_mutex_unlock(&s_pulse_mutex);
        g_mock_fp_step_cb = cb_drop_to_398;
        run_worker_once("com.tencent.xin", 541, 487);
    }
    atomic_store(&carg.stop, 1);
    pthread_join(churn_th, NULL);
    CHECK(g_mock_rbs_acquire_calls == 5 && g_mock_rbs_invalidate_calls == 5,
          "5g TSan stress completed 5 wake/invalidate cycles cleanly");

    /* 5h (P3-3): PID_REUSED / GONE immediately invalidates RBS assertion inside loop before cpu_end read */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(543, 75, 0x7U, wx_bin, 487, 1000, 1, 54301);
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 543);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_trigger_pid_reused;
    run_worker_once("com.tencent.xin", 543, 487);
    CHECK(test_logs_count_substr("end=PID_REUSED") == 1 &&
          test_logs_count_substr("fp_end=487 wake=1 wake_ms=") == 1,
          "5h-1 logged end=PID_REUSED and fp_end=487 wake=1 wake_ms=");
    CHECK(g_mock_rbs_invalidate_calls == 1, "5h-1 invalidate called exactly once on PID_REUSED");
    CHECK(g_mock_rbs_invalidate_seq > 0 && g_mock_cpu_read_last_seq > g_mock_rbs_invalidate_seq &&
          g_mock_cpu_read_calls_after_inv == 1,
          "5h-1 PID_REUSED invalidates RBS assertion before closing cpu_end read");

    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(544, 75, 0x7U, wx_bin, 487, 1000, 1, 54401);
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 544);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_trigger_gone;
    run_worker_once("com.tencent.xin", 544, 487);
    CHECK(test_logs_count_substr("end=GONE") == 1 &&
          test_logs_count_substr("fp_end=487 wake=1 wake_ms=") == 1,
          "5h-2 logged end=GONE and fp_end=487 wake=1 wake_ms=");
    CHECK(g_mock_rbs_invalidate_calls == 1, "5h-2 invalidate called exactly once on GONE");
    CHECK(g_mock_rbs_invalidate_seq > 0 && g_mock_cpu_read_last_seq > g_mock_rbs_invalidate_seq &&
          g_mock_cpu_read_calls_after_inv == 1,
          "5h-2 GONE invalidates RBS assertion before closing cpu_end read");

    /* 5i-1 (v0.11.1): OVERRIDDEN takes fp_ovr as fp_end */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(545, 75, 0x7U, wx_bin, 487, 1000, 1, 54501);
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 545);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_trigger_overridden_suspended;
    run_worker_once("com.tencent.xin", 545, 487);
    CHECK(test_logs_count_substr("end=OVERRIDDEN") == 1 &&
          test_logs_count_substr("fp_ovr=435") == 1 &&
          test_logs_count_substr("fp_end=435 wake=1 wake_ms=") == 1,
          "5i-1 OVERRIDDEN logs fp_ovr=435 and fp_end=435 wake=1 wake_ms=");

    /* 5i-2 (v0.11.1): DIAG_BASIC emits DIAG event=PULSE v=2 with fp_end and single day=/hh= */
    reset_env();
    atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
    diag_reset_day();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(546, 75, 0x7U, wx_bin, 487, 1000, 1, 54601);
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 546);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    g_mock_fp_step_cb = cb_drop_to_420_flat;
    run_worker_once("com.tencent.xin", 546, 487);
    CHECK(test_logs_count_substr("DIAG event=PULSE v=2") == 1 &&
          test_logs_count_substr("end=WAKE_STABLE") == 1 &&
          test_logs_count_substr("fp_end=420 wake=1 wake_ms=") == 1 &&
          test_logs_count_token_in_line("DIAG event=PULSE v=2", "day=") == 1 &&
          test_logs_count_token_in_line("DIAG event=PULSE v=2", "hh=") == 1,
          "5i-2 DIAG_BASIC logs DIAG event=PULSE v=2 with fp_end=420 and single day=/hh=");
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    diag_reset_day();

    /* 5i-3 (v0.11.1): GONE before tick-1 footprint sample logs fp_end=NA */
    reset_env();
    seed_bid_cache(wx_dir, "com.tencent.xin");
    write_file_str(PULSE_CONFIG_PATH,
        "bid:com.tencent.xin on target=350 n=0 daymax=10 delay_s=60 wake=1\n");
    pulse_load_config();
    mock_set_proc(547, 75, 0x7U, wx_bin, 487, 1000, 1, 54701);
    pulse_get_local_date_str(today, sizeof(today));
    {
        pulse_app_state_t *st = pulse_get_app_state("com.tencent.xin", today);
        pulse_set_tracked_pid(st, 547);
        st->in_bg = 1;
        st->bg_start_mono = jp_test_safe_bg_start(mono_now(), 62);
    }
    pthread_mutex_lock(&s_mock_mutex);
    g_mock_kill_after_cpu_start_pid = 547;
    pthread_mutex_unlock(&s_mock_mutex);
    run_worker_once("com.tencent.xin", 547, 487);
    CHECK(test_logs_count_substr("end=GONE") == 1 &&
          test_logs_count_substr("fp_end=NA wake=1 wake_ms=") == 1 &&
          g_mock_rbs_invalidate_calls == 1,
          "5i-3 pre-tick-1 GONE logs fp_end=NA wake=1 wake_ms= and invalidates RBS once");

    printf("[5] pulse_worker_thread wake-pulse 5a-5i OK\n");
}

/* [6] Source, plist, check-release.sh & App ObjC mechanical static assertions */
static void test_6_static_anchors(void) {
    char *rbs_h  = read_repo_file("src/jp_rbs_wake.h");
    char *plist  = read_repo_file("src/entitlements-daemon.plist");
    char *chksh  = read_repo_file("scripts/check-release.sh");
    char *mh     = read_repo_file("src/app/JPModels.h");
    char *mm     = read_repo_file("src/app/JPModels.m");
    char *rph    = read_repo_file("src/app/JPRestartPulseTabVC.h");
    char *rpm    = read_repo_file("src/app/JPRestartPulseTabVC.m");
    char *wf     = read_repo_file(".github/workflows/build-jetpilot.yml");

    CHECK(rbs_h && plist && chksh && mh && mm && rph && rpm && wf, "read all authorized source files");
    if (rbs_h) {
        CHECK(strstr(rbs_h, "com.apple.frontboard") != NULL, "jp_rbs_wake.h has com.apple.frontboard");
        CHECK(strstr(rbs_h, "Bootstrap-Background") != NULL, "jp_rbs_wake.h has Bootstrap-Background");
        CHECK(strstr(rbs_h, "invalidateSyncWithError:") != NULL, "jp_rbs_wake.h has invalidateSyncWithError:");
        CHECK(strstr(rbs_h, "dlopen(") != NULL, "jp_rbs_wake.h uses dlopen(");
        CHECK(strstr(rbs_h, "RBSDurationAttribute") == NULL, "jp_rbs_wake.h forbids RBSDurationAttribute");
        CHECK(strstr(rbs_h, "terminateAfterInterval") == NULL, "jp_rbs_wake.h forbids terminateAfterInterval");
        CHECK(strstr(rbs_h, "pid_resume") == NULL, "jp_rbs_wake.h forbids pid_resume");
        CHECK(strstr(rbs_h, "pid_suspend") == NULL, "jp_rbs_wake.h forbids pid_suspend");
    }
    if (plist) {
        CHECK(strstr(plist, "com.apple.runningboard.assertions.frontboard") != NULL,
              "entitlements-daemon.plist has com.apple.runningboard.assertions.frontboard");
        CHECK(strstr(plist, "com.apple.runningboard.primitiveattribute") == NULL,
              "entitlements-daemon.plist forbids primitiveattribute");
        CHECK(strstr(plist, "get-task-allow") == NULL,
              "entitlements-daemon.plist forbids get-task-allow");
    }
    if (chksh) {
        CHECK(strstr(chksh, "\"com.apple.runningboard.assertions.frontboard\"") != NULL,
              "check-release.sh requires com.apple.runningboard.assertions.frontboard");
        CHECK(strstr(chksh, "src/*.h") != NULL &&
              strstr(chksh, "src/entitlements-*.plist") != NULL &&
              strstr(chksh, "src/app/Info.plist") != NULL,
              "check-release.sh stale check covers src/*.h, entitlements-*.plist, Info.plist");
        CHECK(strstr(chksh, "unexpected extra key(s)") != NULL &&
              strstr(chksh, "app_allowed") != NULL,
              "check-release.sh enforces exact entitlement key sets for daemon and app");
    }
    if (mh && mm && rph && rpm) {
        CHECK(strstr(mh, "kPulseMaxDelaySWake") != NULL && strstr(mh, "BOOL wake;") != NULL,
              "JPModels.h declares kPulseMaxDelaySWake & BOOL wake");
        CHECK(strstr(mm, "kPulseMaxDelaySWake = 600") != NULL && strstr(mm, "wake=1") != NULL,
              "JPModels.m defines kPulseMaxDelaySWake & serializes wake=1");
        CHECK(strstr(rph, "BOOL currentWake;") != NULL &&
              strstr(rph, "NSInteger savedNormalDelay;") != NULL &&
              strstr(rph, "NSInteger savedWakeDelay;") != NULL,
              "JPRestartPulseTabVC.h declares currentWake, savedNormalDelay, savedWakeDelay");
        const char *pe = strstr(rpm, "- (void)promptEditDelay");
        const char *da = pe ? strstr(pe, "dispatch_async(dispatch_get_main_queue()") : NULL;
        const char *pc = da ? strstr(da, "[weakSelf promptCustomWakeDelay];") : NULL;
        CHECK(strstr(rpm, "延时唤醒（RBS）") != NULL &&
              strstr(rpm, "wakeSwitchToggled:") != NULL &&
              strstr(rpm, "· 延时唤醒") != NULL &&
              strstr(rpm, "savedNormalDelay") != NULL &&
              strstr(rpm, "savedWakeDelay") != NULL &&
              pc != NULL && (pc - da) < 120,
              "JPRestartPulseTabVC.m implements wake UI, reversible delay save & async custom delay sheet");
    }

    if (wf) {
        CHECK(strstr(wf, "runs-on: macos-26-intel") != NULL,
              "workflow keeps runs-on: macos-26-intel");
        CHECK(strstr(wf, "brew install ldid") == NULL,
              "workflow removes brew install ldid");
        CHECK(strstr(wf, "ProcursusTeam/ldid/releases/download/v2.1.5-procursus8/ldid_macosx_x86_64") != NULL,
              "workflow pins official ProcursusTeam ldid v2.1.5-procursus8 x86_64 release");
        CHECK(strstr(wf, "d15baf446b7908b202210f3d852e8ba794c6fba4d7f83fe55f9db89b2a2ff9f6") != NULL,
              "workflow pins exact ldid SHA-256 digest");
        CHECK(strstr(wf, "shasum -a 256 -c -") != NULL &&
              strstr(wf, "timeout-minutes: 3") != NULL &&
              strstr(wf, "actions/cache@v4") != NULL,
              "workflow enforces shasum verification, timeout-minutes: 3 and actions/cache@v4");
    }

    free(rbs_h); free(plist); free(chksh); free(mh); free(mm); free(rph); free(rpm); free(wf);
    printf("[6] Source, plist, release-script, workflow & App UI static assertions OK\n");
}

int main(void) {
    test_1_truly_frozen_matrix();
    test_2_pulse_cfg_parsing();
    test_3_candidate_revalidate_wait();
    test_4_nofreeze_cooperation();
    test_4_r1_regressions();
    test_5_worker_wake_pulse();
    test_6_static_anchors();
    if (g_fail > 0) {
        fprintf(stderr, "TOTAL FAILURES: %d\n", g_fail);
        return 1;
    }
    printf("ALL v0.11.0 WAKE-PULSE TESTS OK\n");
    return 0;
}
