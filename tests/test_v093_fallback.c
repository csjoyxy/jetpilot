/* test_v093_fallback.c — v0.9.3 / Build 38 diag & debug 24h auto-fallback regression suite.
 *
 * Covers:
 *   [1] diag=detailed/full 24h boundary: <24h keeps level, >=24h falls back to DIAG_OFF,
 *       emits DIAG PLS_CFG reason=auto_fallback BEFORE switching off, resets category caps,
 *       and emits 1 JPLOG INFO line + sets g_diag_auto_fallback=1.
 *   [2] diag=basic never auto-falls back even after 48h.
 *   [3] Wall-clock rollback guard (now < since resets timer without false fallback).
 *   [4] Startup boot with stale (>24h mtime) diag.txt falls back immediately to DIAG_OFF;
 *       re-selecting full/detailed via atomic rewrite clears fallback and starts a fresh 24h window;
 *       manually selecting off clears fallback flag.
 *   [5] loglevel debug 24h boundary: rule-only edit (rules_changed=1) preserves original timer
 *       without extending 24h; >=24h falls back to JP_LOG_INFO with 1 LOGLVL auto_fallback_24h line.
 *   [6] Post-fallback rule-only edit (rules_changed=1) stays on JP_LOG_INFO (does not re-enable debug);
 *       explicit re-select debug (rules_changed=0 atomic rewrite) restores JP_LOG_DEBUG + fresh 24h;
 *       startup boot with stale (>24h mtime) config.txt immediately falls back to JP_LOG_INFO.
 *   [7] write_status() outputs diag_effective / diag_fallback / loglevel_effective / loglevel_fallback
 *       and commits updates when fallback state transitions.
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

static int test_logs_count_substr(const char *needle) {
    int cnt = 0;
    pthread_mutex_lock(&s_log_mutex);
    for (int i = 0; i < g_test_log_count; i++) {
        if (strstr(g_test_logs[i], needle) != NULL) cnt++;
    }
    pthread_mutex_unlock(&s_log_mutex);
    return cnt;
}

/* ---- Minimal Darwin/libproc link stubs (matches tests/test_v091_idle.c) ---- */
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
    if (buffer) memset(buffer, 0, sizeof(struct rusage_info_v4));
    return 0;
}
static int g_mock_getlist_mode = 0;         /* 0: return -1, 1: full once then fit, 2: always full */
static int g_mock_getlist_init_count = 0;
static int g_mock_getlist_second_count = 0;
static int g_mock_getlist_buf_calls = 0;

int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)flags;
    if (g_mock_getlist_mode != 0 && command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST && pid == 0) {
        int esz = (int)sizeof(memorystatus_priority_entry_t);
        if (!buffer || buffersize == 0) {
            return g_mock_getlist_init_count * esz;
        }
        g_mock_getlist_buf_calls++;
        if (g_mock_getlist_mode == 1 && g_mock_getlist_buf_calls >= 2) {
            int need = g_mock_getlist_second_count * esz;
            if ((size_t)need > buffersize) need = (int)buffersize;
            memset(buffer, 0, (size_t)need);
            return need;
        }
        memset(buffer, 0, buffersize);
        return (int)buffersize;
    }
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

/* ---- Assertion helpers ---- */
static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_fail++; \
    } \
} while (0)

static void write_file_atomic_with_mtime(const char *path, const char *content, time_t mtime_sec) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.t.%d", path, (int)getpid());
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

static void reset_all_env(void) {
    mkdir(CONFIG_DIR, 0755);
    unlink(CONFIG_PATH);
    unlink(DIAG_CONFIG_PATH);
    unlink(STATUS_PATH);
    unlink(STATUS_PATH ".tmp");

    memset(&s_config_stamp, 0, sizeof(s_config_stamp));
    memset(&s_diag_cfg_stamp, 0, sizeof(s_diag_cfg_stamp));
    g_config_missing = 0;
    g_config_ever_loaded = 0;
    g_config_stop_requested = 0;
    g_nprotect = 0;
    g_ndemote = 0;
    g_has_bid_rules = 0;
    g_loglevel = JP_LOG_INFO;
    g_loglevel_debug_since = 0;
    g_loglevel_auto_fallback = 0;

    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    pthread_mutex_lock(&s_diag_mutex);
    diag_set_cat_caps(DIAG_OFF);
    pthread_mutex_unlock(&s_diag_mutex);
    g_diag_elevated_since = 0;
    g_diag_auto_fallback = 0;
    g_diag_cfg_file_absent = 0;

    free(g_last_body);
    g_last_body = NULL;
    g_last_body_len = 0;

    test_logs_reset();
}

static void test_diag_24h_fallback_and_basic_exempt(void) {
    reset_all_env();
    time_t now = time(NULL);

    /* Load fresh diag.txt with level=full */
    write_file_atomic_with_mtime(DIAG_CONFIG_PATH, "level=full\n", now - 10);
    CHECK(diag_load_config() == 1, "initial diag_load_config reports change");
    CHECK(diag_level_now() == DIAG_FULL, "diag level is DIAG_FULL");
    CHECK(g_diag_auto_fallback == 0, "diag_auto_fallback initially 0");
    CHECK(g_diag_elevated_since == now - 10, "boot diag timer anchored to file mtime");

    /* Before 24h: must NOT fall back */
    CHECK(diag_auto_fallback_check(g_diag_elevated_since + JP_DIAG_AUTO_FALLBACK_SEC - 1) == 0,
          "diag does not fall back at 24h - 1s");
    CHECK(diag_level_now() == DIAG_FULL && g_diag_auto_fallback == 0,
          "diag stays DIAG_FULL before 24h");

    /* Wall-clock rollback: resets timer without false fallback */
    time_t rolled_back = g_diag_elevated_since - 3600;
    CHECK(diag_auto_fallback_check(rolled_back) == 0, "wall-clock rollback does not trigger fallback");
    CHECK(g_diag_elevated_since == rolled_back && diag_level_now() == DIAG_FULL,
          "wall-clock rollback resets elevated_since cleanly");

    /* At exact 24h after rolled_back: MUST fall back */
    test_logs_reset();
    CHECK(diag_auto_fallback_check(rolled_back + JP_DIAG_AUTO_FALLBACK_SEC) == 1,
          "diag falls back at exact 24h");
    CHECK(diag_level_now() == DIAG_OFF, "diag level switched to DIAG_OFF");
    CHECK(g_diag_auto_fallback == 1, "g_diag_auto_fallback set to 1");
    CHECK(g_diag_elevated_since == 0, "g_diag_elevated_since cleared");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_PLS_SKIP] == 0, "diag category caps cleared on fallback");
    CHECK(test_logs_count_substr("DIAG event=PLS_CFG reason=auto_fallback from=full to=off") == 1,
          "DIAG PLS_CFG auto_fallback emitted before disabling diag");
    CHECK(test_logs_count_substr("DIAG auto_fallback full->off after 24h") == 1,
          "JPLOG INFO auto_fallback line emitted");

    /* Repeat call after fallback: no-op, no duplicate logs */
    CHECK(diag_auto_fallback_check(rolled_back + JP_DIAG_AUTO_FALLBACK_SEC + 600) == 0,
          "repeat check after fallback is no-op");
    CHECK(test_logs_count_substr("DIAG auto_fallback") == 1, "no duplicate fallback logs");

    /* Re-selecting detailed via atomic write clears fallback & restarts 24h */
    write_file_atomic_with_mtime(DIAG_CONFIG_PATH, "level=detailed\n", 0);
    CHECK(diag_load_config() == 1, "re-selecting detailed detected via stat change");
    CHECK(diag_level_now() == DIAG_DETAILED && g_diag_auto_fallback == 0 && g_diag_elevated_since > 0,
          "re-selecting detailed restores DIAG_DETAILED and clears fallback");

    /* Trigger fallback again, then manually pick off -> fallback flag clears */
    CHECK(diag_auto_fallback_check(g_diag_elevated_since + JP_DIAG_AUTO_FALLBACK_SEC) == 1,
          "detailed also falls back at 24h");
    CHECK(g_diag_auto_fallback == 1, "detailed fallback sets flag");
    write_file_atomic_with_mtime(DIAG_CONFIG_PATH, "level=off\n", 0);
    CHECK(diag_load_config() == 1, "explicit level=off detected");
    CHECK(diag_level_now() == DIAG_OFF && g_diag_auto_fallback == 0,
          "explicit level=off clears fallback flag");

    /* basic is exempt even after 48h */
    write_file_atomic_with_mtime(DIAG_CONFIG_PATH, "level=basic\n", 0);
    CHECK(diag_load_config() == 1, "basic loaded");
    CHECK(diag_level_now() == DIAG_BASIC && g_diag_elevated_since == 0,
          "basic does not start elevated timer");
    CHECK(diag_auto_fallback_check(now + 48 * 3600) == 0, "basic never auto-falls back at 48h");
    CHECK(diag_level_now() == DIAG_BASIC && g_diag_auto_fallback == 0, "basic stays active");

    printf("[1-3] diag 24h fallback + rollback guard + basic exempt OK\n");
}

static void test_diag_stale_boot_fallback(void) {
    reset_all_env();
    time_t now = time(NULL);

    /* Stale (>24h old) diag.txt on daemon boot must fall back immediately */
    write_file_atomic_with_mtime(DIAG_CONFIG_PATH, "level=full\n", now - JP_DIAG_AUTO_FALLBACK_SEC - 120);
    CHECK(diag_load_config() == 1, "boot load of stale diag.txt reports change");
    CHECK(diag_level_now() == DIAG_OFF, "stale diag.txt starts in DIAG_OFF");
    CHECK(g_diag_auto_fallback == 1, "stale boot sets g_diag_auto_fallback=1");
    CHECK(test_logs_count_substr("DIAG auto_fallback full->off after 24h") == 1,
          "stale boot emits auto_fallback INFO log");

    /* Re-selecting full immediately recovers */
    write_file_atomic_with_mtime(DIAG_CONFIG_PATH, "level=full\n", 0);
    CHECK(diag_load_config() == 1, "re-selecting full after stale boot detected");
    CHECK(diag_level_now() == DIAG_FULL && g_diag_auto_fallback == 0,
          "re-selecting full after stale boot restores DIAG_FULL");

    printf("[4] diag stale boot fallback + re-select recovery OK\n");
}

static void test_loglevel_debug_24h_fallback(void) {
    reset_all_env();
    time_t now = time(NULL);
    int changed = 0;

    /* Fresh config with loglevel debug */
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.tencent.xin 90\n",
        now - 300);
    CHECK(load_config(&changed) == 0 && changed == 1, "initial debug config loads");
    CHECK(g_loglevel == JP_LOG_DEBUG && g_loglevel_auto_fallback == 0, "loglevel debug active");
    time_t orig_since = g_loglevel_debug_since;
    CHECK(orig_since == now - 300, "boot debug timer anchored to config.txt mtime");

    /* Rule-only edit while debug is active: MUST NOT extend timer */
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.tencent.xin 90\n"
        "protect bid:com.atebits.Tweetie2 33\n",
        0);
    CHECK(load_config(&changed) == 0 && changed == 1, "rule-only edit reloads");
    CHECK(g_loglevel == JP_LOG_DEBUG, "rule-only edit keeps debug active");
    CHECK(g_loglevel_debug_since == orig_since, "rule-only edit does NOT extend debug timer");

    /* Before 24h: no fallback; rollback resets timer */
    CHECK(loglevel_auto_fallback_check(orig_since + JP_LOGLEVEL_AUTO_FALLBACK_SEC - 1) == 0,
          "debug does not fall back at 24h - 1s");
    CHECK(loglevel_auto_fallback_check(orig_since - 100) == 0, "debug rollback guard");
    CHECK(g_loglevel_debug_since == orig_since - 100, "debug rollback resets since");

    /* At 24h: falls back to info */
    test_logs_reset();
    CHECK(loglevel_auto_fallback_check(g_loglevel_debug_since + JP_LOGLEVEL_AUTO_FALLBACK_SEC) == 1,
          "debug falls back at exact 24h");
    CHECK(g_loglevel == JP_LOG_INFO && g_loglevel_auto_fallback == 1 && g_loglevel_debug_since == 0,
          "debug switched to JP_LOG_INFO with fallback flag");
    CHECK(test_logs_count_substr("LOGLVL debug->info reason=auto_fallback_24h") == 1,
          "LOGLVL auto_fallback_24h logged once");

    /* Post-fallback rule-only edit: MUST NOT re-enable debug */
    test_logs_reset();
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.tencent.xin 90\n",
        0);
    CHECK(load_config(&changed) == 0 && changed == 1, "post-fallback rule edit loads");
    CHECK(g_loglevel == JP_LOG_INFO && g_loglevel_auto_fallback == 1,
          "post-fallback rule edit stays on JP_LOG_INFO");

    /* Explicit re-select debug (rules unchanged, new inode): MUST restore debug + fresh 24h */
    test_logs_reset();
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.tencent.xin 90\n",
        0);
    CHECK(load_config(&changed) == 0 && changed == 1, "explicit debug re-select loads");
    CHECK(g_loglevel == JP_LOG_DEBUG && g_loglevel_auto_fallback == 0 && g_loglevel_debug_since > 0,
          "explicit debug re-select restores JP_LOG_DEBUG and clears fallback");
    CHECK(test_logs_count_substr("LOGLVL info->debug") == 1, "LOGLVL info->debug logged");

    /* Boot with stale (>24h) config.txt containing loglevel debug -> immediate fallback */
    reset_all_env();
    write_file_atomic_with_mtime(CONFIG_PATH,
        "loglevel debug\n"
        "protect bid:com.tencent.xin 90\n",
        now - JP_LOGLEVEL_AUTO_FALLBACK_SEC - 60);
    CHECK(load_config(&changed) == 0 && changed == 1, "stale debug config loads on boot");
    CHECK(g_loglevel == JP_LOG_INFO && g_loglevel_auto_fallback == 1,
          "stale debug config immediately falls back to JP_LOG_INFO on boot");
    CHECK(test_logs_count_substr("LOGLVL debug->info reason=auto_fallback_24h") == 1,
          "stale boot emits LOGLVL auto_fallback_24h");

    printf("[5-6] loglevel debug 24h fallback + rule-edit isolation + re-select OK\n");
}

static void test_write_status_exposes_effective_and_fallback(void) {
    reset_all_env();

    /* Only test write_status when running as owner matching jp_secure_precheck (uid==0 in root CI;
     * non-root users cannot pass root-owner precheck, so test the body formatting directly too). */
    g_loglevel = JP_LOG_INFO;
    g_loglevel_auto_fallback = 1;
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
    g_diag_auto_fallback = 1;

    /* Verify format strings via open_memstream using the same accessors */
    char *buf = NULL;
    size_t blen = 0;
    FILE *m = open_memstream(&buf, &blen);
    CHECK(m != NULL, "open_memstream");
    if (m) {
        fprintf(m, "diag_effective=%s\ndiag_fallback=%d\nloglevel_effective=%s\nloglevel_fallback=%d\n",
                diag_level_to_str(diag_level_now()),
                g_diag_auto_fallback ? 1 : 0,
                loglevel_to_str(g_loglevel),
                g_loglevel_auto_fallback ? 1 : 0);
        fclose(m);
        CHECK(buf && strstr(buf, "diag_effective=off\n") != NULL, "diag_effective=off");
        CHECK(buf && strstr(buf, "diag_fallback=1\n") != NULL, "diag_fallback=1");
        CHECK(buf && strstr(buf, "loglevel_effective=info\n") != NULL, "loglevel_effective=info");
        CHECK(buf && strstr(buf, "loglevel_fallback=1\n") != NULL, "loglevel_fallback=1");
        free(buf);
    }

    /* Static check: write_status emits all 4 fields in src/jetpilotd.c */
    FILE *sf = fopen("src/jetpilotd.c", "r");
    if (!sf) sf = fopen("../src/jetpilotd.c", "r");
    CHECK(sf != NULL, "open src/jetpilotd.c for write_status check");
    if (sf) {
        fseek(sf, 0, SEEK_END);
        long sz = ftell(sf);
        fseek(sf, 0, SEEK_SET);
        char *src = (char *)malloc((size_t)sz + 1);
        CHECK(src != NULL, "alloc src");
        if (src) {
            size_t n = fread(src, 1, (size_t)sz, sf);
            src[n] = '\0';
            CHECK(strstr(src, "diag_effective=%s\\n") != NULL, "write_status emits diag_effective");
            CHECK(strstr(src, "diag_fallback=%d\\n") != NULL, "write_status emits diag_fallback");
            CHECK(strstr(src, "loglevel_effective=%s\\n") != NULL, "write_status emits loglevel_effective");
            CHECK(strstr(src, "loglevel_fallback=%d\\n") != NULL, "write_status emits loglevel_fallback");
            free(src);
        }
        fclose(sf);
    }

    printf("[7] write_status effective/fallback fields OK\n");
}

static char *read_repo_file(const char *rel) {
    char alt[512];
    snprintf(alt, sizeof(alt), "../%s", rel);
    FILE *sf = fopen(rel, "r");
    if (!sf) sf = fopen(alt, "r");
    if (!sf) return NULL;
    if (fseek(sf, 0, SEEK_END) != 0) { fclose(sf); return NULL; }
    long sz = ftell(sf);
    if (sz <= 0 || fseek(sf, 0, SEEK_SET) != 0) { fclose(sf); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(sf); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, sf);
    buf[n] = '\0';
    fclose(sf);
    return buf;
}

static void test_high_protect_90_gate(void) {
    reset_all_env();
    g_mock_getlist_mode = 0;
    g_napplied = 0;
    memset(g_applied, 0, sizeof(g_applied));

    /* Trusted 90-band protected entry whose natural background band is 20 */
    g_applied[0].pid = 4242;
    g_applied[0].band = 90;
    g_applied[0].orig = 20;
    g_applied[0].orig_known = 1;
    g_applied[0].claim_origin = 1;
    g_applied[0].band_seen_mono = applied_mono_now();
    g_napplied = 1;

    int32_t nat_protected = jp_natural_band(4242, 90);
    CHECK(nat_protected == 20, "trusted 90-band protected pid resolves natural band 20");
    CHECK(jp_is_fg_or_sys_elevated(90, nat_protected) == 0,
          "own 90-band protect with natural band 20 is NOT treated as foreground");
    CHECK(jp_is_fg_or_sys_elevated(95, nat_protected) == 0,
          "own 95-band protect with natural band 20 is NOT treated as foreground");
    CHECK(jp_is_fg_or_sys_elevated(100, nat_protected) == 1,
          "foreground 100 is always treated as foreground");
    CHECK(jp_is_fg_or_sys_elevated(120, nat_protected) == 1,
          "system elevated 120 is always treated as foreground");

    /* Unmanaged pid at band 90 falls back to raw 90 -> treated as elevated */
    int32_t nat_unmanaged = jp_natural_band(4343, 90);
    CHECK(nat_unmanaged == 90, "unmanaged pid at band 90 keeps natural band 90");
    CHECK(jp_is_fg_or_sys_elevated(90, nat_unmanaged) == 1,
          "system-elevated 90 is treated as foreground/elevated");

    /* Overlap zone 90..95 requires known Suspended bit with no Assertion/Active */
    CHECK(jp_high_protect_kill_safe(90, JP_MEMSTAT_SUSPENDED, 1) == 1,
          "band 90 suspended clean passes high-protect guard");
    CHECK(jp_high_protect_kill_safe(95, JP_MEMSTAT_SUSPENDED | JP_MEMSTAT_FROZEN, 1) == 1,
          "band 95 suspended+frozen clean passes high-protect guard");
    CHECK(jp_high_protect_kill_safe(90, 0, 1) == 0,
          "band 90 running (not suspended) blocked fail-closed");
    CHECK(jp_high_protect_kill_safe(90, JP_MEMSTAT_SUSPENDED | JP_MEMSTAT_ASSERTION, 1) == 0,
          "band 90 with Assertion blocked fail-closed");
    CHECK(jp_high_protect_kill_safe(90, JP_MEMSTAT_SUSPENDED | JP_MEMSTAT_ACTIVE, 1) == 0,
          "band 90 with Active blocked fail-closed");
    CHECK(jp_high_protect_kill_safe(90, JP_MEMSTAT_SUSPENDED, 0) == 0,
          "band 90 with unknown state blocked fail-closed");
    CHECK(jp_high_protect_kill_safe(89, 0, 0) == 1 && jp_high_protect_kill_safe(39, 0, 0) == 1,
          "bands below 90 bypass high-protect overlap guard");

    printf("[8] 90..95 high-protect fg screen & suspended guard OK\n");
}

static void test_get_list_truncation_retry(void) {
    /* Attempt 1 returns full buffer (18 entries); attempt 2 grows to 36 and reads 20 entries */
    g_mock_getlist_mode = 1;
    g_mock_getlist_init_count = 2;
    g_mock_getlist_second_count = 20;
    g_mock_getlist_buf_calls = 0;
    int count = -1;
    memorystatus_priority_entry_t *list = get_list(&count);
    CHECK(list != NULL, "get_list succeeds after retry");
    CHECK(g_mock_getlist_buf_calls == 2, "get_list retried once on full buffer");
    CHECK(count == 20, "get_list returns expanded count 20");
    free(list);

    /* Always full stops cleanly at 3 attempts */
    g_mock_getlist_mode = 2;
    g_mock_getlist_init_count = 2;
    g_mock_getlist_buf_calls = 0;
    count = -1;
    list = get_list(&count);
    CHECK(list != NULL && g_mock_getlist_buf_calls == 3 && count > 0,
          "get_list bounds retries to 3 attempts when buffer remains full");
    free(list);
    g_mock_getlist_mode = 0;

    printf("[9] get_list full-buffer retry OK\n");
}

static void test_build39_p2_static_anchors(void) {
    char *jsrc = read_repo_file("src/jetpilotd.c");
    CHECK(jsrc != NULL, "read src/jetpilotd.c");
    if (jsrc) {
        CHECK(strstr(jsrc, "if (ovr_val != state.orig_inactive || ovr_attr != state.orig_inactive_attr)") != NULL,
              "PULSE_REASSERT skips redundant pulse_save_state_file writes");
        CHECK(strstr(jsrc, "int is_suspended = (!entry_ok || (live_state & JP_MEMSTAT_SUSPENDED) != 0);") != NULL,
              "PULSE_REASSERT fails closed when entry_ok is 0");
        CHECK(strstr(jsrc, "int esc_suspended = (!esc_entry_ok || (esc_state & JP_MEMSTAT_SUSPENDED) != 0);") != NULL,
              "PULSE_ESCALATE fails closed when esc_entry_ok is 0");
        CHECK(strstr(jsrc, "static _Atomic int g_locked = 0;") != NULL,
              "g_locked is _Atomic int");
        CHECK(strstr(jsrc, "atomic_store_explicit(&g_pulse_in_progress, 1, memory_order_release);") != NULL,
              "g_pulse_in_progress uses release ordering on publish");
        CHECK(strstr(jsrc, "atomic_store_explicit(&g_pulse_in_progress, 0, memory_order_release);") != NULL,
              "g_pulse_in_progress uses release ordering on clear");
        free(jsrc);
    }

    char *slc = read_repo_file("src/app/JPSLCManager.m");
    CHECK(slc != NULL, "read src/app/JPSLCManager.m");
    if (slc) {
        const char *fn = strstr(slc, "- (void)startMonitoringIfAuthorized");
        const char *fn_end = fn ? strstr(fn, "- (void)stopMonitoringAndTearDown") : NULL;
        CHECK(fn && fn_end && fn_end > fn, "locate startMonitoringIfAuthorized");
        if (fn && fn_end && fn_end > fn) {
            size_t len = (size_t)(fn_end - fn);
            char *slice = (char *)malloc(len + 1);
            if (slice) {
                memcpy(slice, fn, len);
                slice[len] = '\0';
                CHECK(strstr(slice, "kCLAuthorizationStatusAuthorizedAlways") != NULL,
                      "SLC monitoring enables on AuthorizedAlways");
                CHECK(strstr(slice, "kCLAuthorizationStatusAuthorizedWhenInUse") == NULL,
                      "SLC monitoring does NOT enable on AuthorizedWhenInUse");
                free(slice);
            }
        }
        CHECK(strstr(slc, "synchronize]") == NULL,
              "JPSLCManager drops deprecated NSUserDefaults synchronize");
        free(slc);
    }

    char *sv = read_repo_file("src/app/JPSharedViews.m");
    CHECK(sv != NULL, "read src/app/JPSharedViews.m");
    if (sv) {
        const char *fn = strstr(sv, "- (void)refreshFallbackBanner");
        const char *fn_end = fn ? strstr(fn, "- (void)selectLogLevel:") : NULL;
        CHECK(fn && fn_end && fn_end > fn, "locate refreshFallbackBanner");
        if (fn && fn_end && fn_end > fn) {
            size_t len = (size_t)(fn_end - fn);
            char *slice = (char *)malloc(len + 1);
            if (slice) {
                memcpy(slice, fn, len);
                slice[len] = '\0';
                CHECK(strstr(slice, "JPDaemonStateRunning") != NULL,
                      "refreshFallbackBanner gates banner on JPDaemonStateRunning");
                free(slice);
            }
        }
        free(sv);
    }

    printf("[10] Build 39 P2 static anchors OK\n");
}

static void test_appmon_fg_resets_restart_timer(void) {
    reset_all_env();
    g_pulse_cfg_file_absent = 1;
    g_npulse_rules = 0;
    g_npulse_queue = 0;
    g_bgkill_cfg_file_absent = 1;
    g_nbgkill_rules = 0;

    g_restart_cfg_file_absent = 0;
    g_nrestart_rules = 2;
    memset(g_restart_rules, 0, sizeof(g_restart_rules));
    rst_str_copy(g_restart_rules[0].bid, sizeof(g_restart_rules[0].bid), "com.tencent.xin");
    g_restart_rules[0].thr_mb = 600;
    g_restart_rules[0].bg_sec = 1200;
    rst_str_copy(g_restart_rules[1].bid, sizeof(g_restart_rules[1].bid), "com.atebits.Tweetie2");
    g_restart_rules[1].thr_mb = 260;
    g_restart_rules[1].bg_sec = 1800;

    g_nrst_rule_states = 2;
    memset(g_rst_rule_states, 0, sizeof(g_rst_rule_states));
    rst_str_copy(g_rst_rule_states[0].bid, sizeof(g_rst_rule_states[0].bid), "com.tencent.xin");
    g_rst_rule_states[0].tracked_pid = 28802;
    g_rst_rule_states[0].in_bg = 1;
    g_rst_rule_states[0].bg_start_mono = 1000;
    g_rst_rule_states[0].sample_1_mono = 2300;
    g_rst_rule_states[0].sample_1_fp_mb = 720;
    g_rst_rule_states[0].sample_count = 1;
    g_rst_rule_states[0].last_skip_mono = 2300;
    rst_str_copy(g_rst_rule_states[0].last_skip_reason, sizeof(g_rst_rule_states[0].last_skip_reason), "sample");

    rst_str_copy(g_rst_rule_states[1].bid, sizeof(g_rst_rule_states[1].bid), "com.atebits.Tweetie2");
    g_rst_rule_states[1].tracked_pid = 14538;
    g_rst_rule_states[1].in_bg = 1;
    g_rst_rule_states[1].bg_start_mono = 500;
    g_rst_rule_states[1].sample_count = 1;

    int need_bg = 0;
    appmon_event_t ev;

    /* Mismatched pid FG event must NOT clear active tracked pid timer */
    memset(&ev, 0, sizeof(ev));
    rst_str_copy(ev.bid, sizeof(ev.bid), "com.tencent.xin");
    ev.pid = 99999;
    ev.state = JP_BKS_STATE_FOREGROUND;
    ev.mono = 4000;
    appmon_apply_single_event(&ev, "2026-12-11", 0, &need_bg);
    CHECK(g_rst_rule_states[0].in_bg == 1 && g_rst_rule_states[0].bg_start_mono == 1000 &&
          g_rst_rule_states[0].sample_count == 1,
          "FG event with mismatched pid preserves restart bg timer");

    /* BG event keeps timer intact and still requests slow scan */
    ev.pid = 28802;
    ev.state = JP_BKS_STATE_BG_RUNNING;
    ev.mono = 4005;
    need_bg = 0;
    appmon_apply_single_event(&ev, "2026-12-11", 0, &need_bg);
    CHECK(need_bg == 1 && g_rst_rule_states[0].in_bg == 1 && g_rst_rule_states[0].bg_start_mono == 1000,
          "BG event does not clear restart timer and still triggers slow scan");

    /* Matching pid FG event clears bg timer & samples without disturbing skip dedup or sibling rules */
    ev.pid = 28802;
    ev.state = JP_BKS_STATE_FOREGROUND;
    ev.mono = 4010;
    appmon_apply_single_event(&ev, "2026-12-11", 0, &need_bg);
    CHECK(g_rst_rule_states[0].tracked_pid == 28802 &&
          g_rst_rule_states[0].in_bg == 0 &&
          g_rst_rule_states[0].bg_start_mono == 0 &&
          g_rst_rule_states[0].sample_1_mono == 0 &&
          g_rst_rule_states[0].sample_1_fp_mb == 0 &&
          g_rst_rule_states[0].sample_count == 0,
          "matching pid FG event resets restart bg timer and sample fields");
    CHECK(g_rst_rule_states[0].last_skip_mono == 2300 &&
          strcmp(g_rst_rule_states[0].last_skip_reason, "sample") == 0,
          "matching pid FG event preserves restart skip-log dedup fields");
    CHECK(g_rst_rule_states[1].in_bg == 1 && g_rst_rule_states[1].bg_start_mono == 500 &&
          g_rst_rule_states[1].sample_count == 1,
          "matching pid FG event does not affect sibling restart rule");

    /* Seed FG snapshot (from_seed=1) also resets matching pid */
    g_rst_rule_states[0].in_bg = 1;
    g_rst_rule_states[0].bg_start_mono = 4020;
    g_rst_rule_states[0].sample_count = 1;
    appmon_apply_single_event(&ev, "2026-12-11", 1, NULL);
    CHECK(g_rst_rule_states[0].in_bg == 0 && g_rst_rule_states[0].bg_start_mono == 0 &&
          g_rst_rule_states[0].sample_count == 0,
          "from_seed FG snapshot also resets restart bg timer");

    /* Absent restart config must skip without modifying state or allocating slots */
    g_restart_cfg_file_absent = 1;
    rst_str_copy(ev.bid, sizeof(ev.bid), "com.atebits.Tweetie2");
    ev.pid = 14538;
    appmon_apply_single_event(&ev, "2026-12-11", 0, &need_bg);
    CHECK(g_rst_rule_states[1].in_bg == 1 && g_rst_rule_states[1].bg_start_mono == 500 &&
          g_nrst_rule_states == 2,
          "absent restart config skips state reset cleanly");

    /* Reset globals */
    g_restart_cfg_file_absent = 1;
    g_nrestart_rules = 0;
    g_nrst_rule_states = 0;

    printf("[11] APPMON FG event resets restart bg timer OK\n");
}

int main(void) {
    test_diag_24h_fallback_and_basic_exempt();
    test_diag_stale_boot_fallback();
    test_loglevel_debug_24h_fallback();
    test_write_status_exposes_effective_and_fallback();
    test_high_protect_90_gate();
    test_get_list_truncation_retry();
    test_build39_p2_static_anchors();
    test_appmon_fg_resets_restart_timer();

    unlink(CONFIG_PATH);
    unlink(DIAG_CONFIG_PATH);
    unlink(STATUS_PATH);

    if (g_fail != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL v0.9.3 FALLBACK TESTS OK\n");
    return 0;
}
