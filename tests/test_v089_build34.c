/* test_v089_build34.c — v0.8.9 Build 34 实机日志 6 项修复白盒回归测试。
 *
 * 覆盖：
 *   [1] pulse_get_cur_priority() O(1) 单 PID 定向查询（非 pid==0 全表拉取）、
 *       ESRCH 直接返回、非 ESRCH 错误安全回退 get_list()；
 *   [2] calc_pulse_limit_stage2() ceil(fp/0.90) 边界与 <95% 高水位护栏不变量；
 *   [3] pulse_next_wait_ms() 在 unresponsive 有效期内、global_hit、
 *       以及 cooldown/daymax 且无对照组配额时关闭 5s 快轮门控（保留对照组采样通路）；
 *   [4] appmon_is_slow_bgkill_only() 对纯慢速 bgkill(min>0) 跳过突发全表慢扫描
 *       并直接更新 bst->in_bg / bg_start_mono / bg_rounds，对 min==0/pulse/restart/空规则兜底扫；
 *   [5] restart_load_config() 可选 assert=0|1 解析、非法行拒绝、restart_rule_cfg_equal()
 *       差异检测，及 allow_assert 在 band=40/75(0x46) 放行而 >=90(BAND_PROTECT_DEFAULT) 严守不碰前台；
 *   [6] pulse_worker_thread 逻辑模型（二次 OVERRIDDEN 最新 fp_ovr 真实降幅、早退 TARGET_REACHED、
 *       last_fp 回落不退化至 fp0、<5s 短窗系统打断豁免 no_drop_pulses）与源码静态锚点
 *       （覆盖 src/jetpilotd.c 与 src/app/main.m）。
 *
 * Build（仓库根）:
 *   mkdir -p /tmp/jp_test_bin
 *   gcc -O1 -g -std=gnu11 -D_GNU_SOURCE -Wall -Wextra \
 *       -DCONFIG_DIR='"/tmp/jp_build34_t"' -Itests -Isrc \
 *       tests/test_v089_build34.c -o /tmp/jp_test_bin/v089b34 -lpthread
 *   /tmp/jp_test_bin/v089b34
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define main jp_daemon_main
#include "jetpilotd.c"
#undef main

/* ---- Controllable Darwin / memorystatus mock ---- */
static int g_mock_single_mode = 0; /* 0=ok, 1=ESRCH, 2=ENOTSUP, 3=wrong_pid */
static int32_t g_mock_single_prio = 40;
static uint32_t g_mock_single_state = 0;
static int g_mock_single_calls = 0;
static int g_mock_full_table_calls = 0;
static memorystatus_priority_entry_t g_mock_list[16];
static int g_mock_list_count = 0;

int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
    (void)pid;
    if (buffer && buffersize > 0) ((char *)buffer)[0] = '\0';
    return 0;
}
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize) {
    (void)pid; (void)flavor; (void)arg; (void)buffer; (void)buffersize; return 0;
}
int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer) {
    (void)pid; (void)flavor; (void)buffer; return 0;
}
int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)flags;
    if (command == MEMORYSTATUS_CMD_GET_PRIORITY_LIST) {
        if (pid > 0 && buffer && buffersize == sizeof(memorystatus_priority_entry_t)) {
            g_mock_single_calls++;
            if (g_mock_single_mode == 1) {
                errno = ESRCH;
                return -1;
            }
            if (g_mock_single_mode == 2) {
                errno = ENOTSUP;
                return -1;
            }
            memorystatus_priority_entry_t *e = (memorystatus_priority_entry_t *)buffer;
            memset(e, 0, sizeof(*e));
            e->pid = (g_mock_single_mode == 3) ? (pid + 999) : pid;
            e->priority = g_mock_single_prio;
            e->state = g_mock_single_state;
            return (int)sizeof(*e);
        }
        int need = g_mock_list_count * (int)sizeof(memorystatus_priority_entry_t);
        if (pid == 0 && (!buffer || buffersize == 0)) {
            return need;
        }
        if (pid == 0 && buffer && (int)buffersize >= need) {
            g_mock_full_table_calls++;
            if (need > 0) memcpy(buffer, g_mock_list, (size_t)need);
            return need;
        }
        errno = EINVAL;
        return -1;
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
    (void)name; (void)oldp; (void)oldlenp; (void)newp; (void)newlen; return 0;
}
uint32_t notify_register_file_descriptor(const char *name, int *notify_fd,
                                         int flags, int *notify_token) {
    (void)name; (void)notify_fd; (void)flags; (void)notify_token; return 1;
}
uint32_t notify_get_state(int token, uint64_t *state) {
    (void)token; if (state) *state = 0; return 1;
}
const CFAllocatorRef kCFAllocatorDefault = 0;
const CFBooleanRef kCFBooleanTrue = 0;
const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks = {0, 0, 0, 0};
const CFDictionaryKeyCallBacks kCFTypeDictionaryValueCallBacks = {0, 0, 0, 0};
CFURLRef CFURLCreateFromFileSystemRepresentation(CFAllocatorRef alloc,
        const UInt8 *path, CFIndex pathLen, bool isDirectory) {
    (void)alloc; (void)path; (void)pathLen; (void)isDirectory; return 0;
}
CFBundleRef CFBundleCreate(CFAllocatorRef alloc, CFURLRef url) {
    (void)alloc; (void)url; return 0;
}
CFStringRef CFBundleGetIdentifier(CFBundleRef bundle) { (void)bundle; return 0; }
bool CFStringGetCString(CFStringRef str, char *buffer, CFIndex bufferSize, unsigned encoding) {
    (void)str; (void)buffer; (void)bufferSize; (void)encoding; return 0;
}
CFStringRef CFStringCreateWithCString(CFAllocatorRef alloc, const char *cStr, unsigned encoding) {
    (void)alloc; (void)cStr; (void)encoding; return 0;
}
void CFRelease(const void *cf) { (void)cf; }

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", (msg), __LINE__); g_fail++; } \
} while (0)

static char *read_text_file(const char *env_name, const char *p1, const char *p2) {
    const char *cands[3];
    cands[0] = env_name ? getenv(env_name) : NULL;
    cands[1] = p1;
    cands[2] = p2;
    for (int i = 0; i < 3; i++) {
        if (!cands[i] || !cands[i][0]) continue;
        FILE *f = fopen(cands[i], "r");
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

/* [1] O(1) pulse_get_cur_priority */
static void test_pulse_get_cur_priority_o1(void) {
    g_mock_single_calls = 0;
    g_mock_full_table_calls = 0;
    g_mock_single_mode = 0;
    g_mock_single_prio = 40;
    g_mock_single_state = 0x46;

    int32_t band = -1;
    int rc = pulse_get_cur_priority(1001, &band);
    CHECK(rc == 0 && band == 40, "O(1) single-pid priority succeeds");
    CHECK(g_mock_single_calls == 1 && g_mock_full_table_calls == 0,
          "O(1) path skips full-table get_list()");

    /* ESRCH returns immediately without full-table scan */
    g_mock_single_mode = 1;
    band = -1;
    rc = pulse_get_cur_priority(1002, &band);
    CHECK(rc == ESRCH, "ESRCH returns ESRCH directly");
    CHECK(g_mock_single_calls == 2 && g_mock_full_table_calls == 0,
          "ESRCH does not fall back to get_list()");

    /* Non-ESRCH (ENOTSUP) safely falls back to get_list() */
    g_mock_single_mode = 2;
    memset(g_mock_list, 0, sizeof(g_mock_list));
    g_mock_list[0].pid = 1003;
    g_mock_list[0].priority = 75;
    g_mock_list_count = 1;
    band = -1;
    rc = pulse_get_cur_priority(1003, &band);
    CHECK(rc == 0 && band == 75, "non-ESRCH falls back to get_list() and finds pid");
    CHECK(g_mock_full_table_calls == 1, "fallback called get_list() once");

    /* Wrong pid -> EPROTO -> falls back to get_list() cleanly */
    g_mock_single_mode = 3;
    band = -1;
    rc = pulse_get_cur_priority(1004, &band);
    CHECK(rc == ESRCH && g_mock_full_table_calls == 2,
          "mismatched single-pid falls back to get_list() and returns ESRCH when missing");
    printf("[1] pulse_get_cur_priority O(1) + ESRCH + fallback OK\n");
}

/* [2] calc_pulse_limit_stage2 */
static void test_calc_pulse_limit_stage2(void) {
    CHECK(calc_pulse_limit_stage2(0) == 0, "stage2(0) == 0");
    CHECK(calc_pulse_limit_stage2(90) == 100, "stage2(90) == 100");
    CHECK(calc_pulse_limit_stage2(91) == 102, "stage2(91) == 102");
    CHECK(calc_pulse_limit_stage2(100) == 112, "stage2(100) == 112");
    CHECK(calc_pulse_limit_stage2(485) == 539, "stage2(485) == 539");
    CHECK(calc_pulse_limit_stage2(600) == 667, "stage2(600) == 667");

    uint64_t samples[] = {100, 200, 350, 485, 600, 900, 1200};
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        uint64_t fp = samples[i];
        uint64_t l1 = calc_pulse_limit(fp);
        uint64_t l2 = calc_pulse_limit_stage2(fp);
        uint64_t guard = calc_hard_guard_limit(fp);
        CHECK(l2 >= guard && l2 <= l1, "stage2 stays between hard_guard and stage1 L");
        CHECK(fp * 100 < (uint64_t)PULSE_GUARD_PCT * l2,
              "stage2 strictly respects <95% highwater guard");
    }
    printf("[2] calc_pulse_limit_stage2 safety bounds OK\n");
}

/* [3] pulse_next_wait_ms fast gate closing */
static void reset_pulse_gate_fixture(time_t now_mono) {
    g_pulse_cfg_file_absent = 0;
    g_npulse_rules = 1;
    memset(&g_pulse_rules[0], 0, sizeof(g_pulse_rules[0]));
    rst_str_copy(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.twitter.ios");
    g_pulse_rules[0].enabled = 1;
    g_pulse_rules[0].target_mb = 350;
    g_pulse_rules[0].n_min = 15;
    g_pulse_rules[0].daymax = 6;
    g_pulse_rules[0].delay_s = 10;

    g_npulse_app_states = 1;
    memset(&g_pulse_app_states[0], 0, sizeof(g_pulse_app_states[0]));
    pulse_app_state_t *st = &g_pulse_app_states[0];
    rst_str_copy(st->bid, sizeof(st->bid), "com.twitter.ios");
    st->tracked_pid = 2222;
    st->in_bg = 1;
    st->bg_start_mono = now_mono - 2;
    st->last_fg_seen_mono = now_mono - 2;
    st->first_bg_seen_mono = now_mono - 2;
    pulse_get_local_date_str(st->day_date, sizeof(st->day_date));
    pulse_get_local_date_str(g_pulse_global_today_date, sizeof(g_pulse_global_today_date));
    g_pulse_global_today_count = 0;
    g_pulse_ctrl_global_today_count = 0;
    atomic_store_explicit(&g_diag_level, DIAG_OFF, memory_order_release);
}

static void test_pulse_next_wait_ms_gate(void) {
    time_t mono = 10000;
    time_t wall = time(NULL);
    int open = 0, wms = 0;

    /* Normal active bg opens gate <= 5000ms */
    reset_pulse_gate_fixture(mono);
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 1 && wms <= 5000, "eligible bg opens fast gate");

    /* Unresponsive within active until window closes gate */
    reset_pulse_gate_fixture(mono);
    g_pulse_app_states[0].unresponsive = 1;
    g_pulse_app_states[0].unresponsive_until = wall + 3600;
    g_pulse_app_states[0].appmon_bg_pending_mono = mono;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 0 && wms == 60000 && g_pulse_app_states[0].appmon_bg_pending_mono == 0,
          "active unresponsive closes fast gate and clears pending");

    /* Expired unresponsive reopens gate */
    reset_pulse_gate_fixture(mono);
    g_pulse_app_states[0].unresponsive = 1;
    g_pulse_app_states[0].unresponsive_until = wall - 5;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 1 && wms <= 5000, "expired unresponsive reopens fast gate");

    /* Cooldown hit under DIAG_OFF closes gate; WITH ctrl slots under DIAG_BASIC keeps gate open */
    reset_pulse_gate_fixture(mono);
    g_pulse_app_states[0].last_pulse_mono = mono - 60; /* < 15*60 even +25s */
    g_pulse_app_states[0].ctrl_day_count = 0;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 0 && wms == 60000, "cooldown hit under DIAG_OFF closes gate even with unused ctrl quota");
    atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 1 && wms <= 5000, "cooldown hit with ctrl quota under DIAG_BASIC keeps gate open");

    /* Cooldown hit WITHOUT per-app ctrl slots closes gate (under DIAG_BASIC) */
    reset_pulse_gate_fixture(mono);
    atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
    g_pulse_app_states[0].last_pulse_mono = mono - 60;
    g_pulse_app_states[0].ctrl_day_count = PULSE_CTRL_APP_DAYMAX;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 0 && wms == 60000, "cooldown hit with exhausted app ctrl quota closes gate");

    /* Daymax hit WITHOUT global ctrl slots closes gate (under DIAG_BASIC) */
    reset_pulse_gate_fixture(mono);
    atomic_store_explicit(&g_diag_level, DIAG_BASIC, memory_order_release);
    g_pulse_app_states[0].day_count = 6;
    g_pulse_ctrl_global_today_count = PULSE_CTRL_GLOBAL_DAYMAX;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 0 && wms == 60000, "daymax hit with exhausted global ctrl quota closes gate");

    /* Global cap hit always closes gate */
    reset_pulse_gate_fixture(mono);
    g_pulse_global_today_count = PULSE_GLOBAL_DAYMAX;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 0 && wms == 60000, "global cap hit closes gate");

    /* Cross-day stale yesterday caps must NOT close new day gate before slow scan reset */
    reset_pulse_gate_fixture(mono);
    rst_str_copy(g_pulse_app_states[0].day_date, sizeof(g_pulse_app_states[0].day_date), "2000-01-01");
    rst_str_copy(g_pulse_global_today_date, sizeof(g_pulse_global_today_date), "2000-01-01");
    g_pulse_app_states[0].day_count = 6;
    g_pulse_app_states[0].ctrl_day_count = PULSE_CTRL_APP_DAYMAX;
    g_pulse_app_states[0].restore_tripped_today = 1;
    g_pulse_global_today_count = PULSE_GLOBAL_DAYMAX;
    g_pulse_ctrl_global_today_count = PULSE_CTRL_GLOBAL_DAYMAX;
    wms = pulse_next_wait_ms(mono, 60, &open, NULL);
    CHECK(open == 1 && wms <= 5000, "cross-day stale caps keep new-day fast gate open");

    printf("[3] pulse_next_wait_ms gate closing OK\n");
}

/* [4] appmon_is_slow_bgkill_only & appmon_apply_single_event */
static void test_appmon_slow_bgkill_only(void) {
    g_bgkill_cfg_file_absent = 0;
    g_bgkill_master = 1;
    g_nbgkill_rules = 0;
    g_nbgkill_rule_states = 0;
    g_pulse_cfg_file_absent = 1;
    g_npulse_rules = 0;
    g_restart_cfg_file_absent = 1;
    g_nrestart_rules = 0;
    g_nprotect = 0;
    g_ndemote = 0;

    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 0,
          "empty bgkill rules returns 0");

    /* Configure pure slow bgkill (min=30) */
    g_nbgkill_rules = 2;
    memset(g_bgkill_rules, 0, sizeof(g_bgkill_rules));
    rst_str_copy(g_bgkill_rules[0].bid, sizeof(g_bgkill_rules[0].bid), "com.lili.jetbrowser");
    g_bgkill_rules[0].enabled = 1;
    g_bgkill_rules[0].min = 30;
    g_bgkill_rules[0].max = 5;

    rst_str_copy(g_bgkill_rules[1].bid, sizeof(g_bgkill_rules[1].bid), "com.fast.bgk");
    g_bgkill_rules[1].enabled = 1;
    g_bgkill_rules[1].min = 0;
    g_bgkill_rules[1].max = 5;

    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 1,
          "pure slow bgkill (min>0) returns 1");
    CHECK(appmon_is_slow_bgkill_only("com.fast.bgk") == 0,
          "instant bgkill (min==0) returns 0");

    /* Disabled pulse rule does not block slow-bgkill optimization */
    g_pulse_cfg_file_absent = 0;
    g_npulse_rules = 1;
    memset(&g_pulse_rules[0], 0, sizeof(g_pulse_rules[0]));
    rst_str_copy(g_pulse_rules[0].bid, sizeof(g_pulse_rules[0].bid), "com.lili.jetbrowser");
    g_pulse_rules[0].enabled = 0;
    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 1,
          "disabled pulse rule still treats app as slow bgkill only");

    /* Enabled pulse rule disqualifies slow-bgkill-only skip */
    g_pulse_rules[0].enabled = 1;
    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 0,
          "enabled pulse rule triggers normal bg scan");
    g_pulse_rules[0].enabled = 0;

    /* Restart rule disqualifies slow-bgkill-only skip */
    g_restart_cfg_file_absent = 0;
    g_nrestart_rules = 1;
    memset(&g_restart_rules[0], 0, sizeof(g_restart_rules[0]));
    rst_str_copy(g_restart_rules[0].bid, sizeof(g_restart_rules[0].bid), "com.lili.jetbrowser");
    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 0,
          "restart rule triggers normal bg scan");
    g_nrestart_rules = 0;
    g_restart_cfg_file_absent = 1;

    /* Protect / demote bid rules disqualify slow-bgkill-only skip */
    g_nprotect = 1;
    memset(&g_protect[0], 0, sizeof(g_protect[0]));
    g_protect[0].is_bid = 1;
    rst_str_copy(g_protect[0].frag, sizeof(g_protect[0].frag), "bid:com.lili.jetbrowser");
    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 0,
          "bgkill + protect same bid triggers normal bg scan");
    g_nprotect = 0;

    g_ndemote = 1;
    memset(&g_demote[0], 0, sizeof(g_demote[0]));
    g_demote[0].is_bid = 1;
    rst_str_copy(g_demote[0].frag, sizeof(g_demote[0].frag), "bid:com.lili.jetbrowser");
    CHECK(appmon_is_slow_bgkill_only("com.lili.jetbrowser") == 0,
          "bgkill + demote same bid triggers normal bg scan");
    g_ndemote = 0;

    /* Runtime appmon_apply_single_event verification */
    appmon_event_t fg_ev = {.mono = 4900, .pid = 3001, .state = JP_BKS_STATE_FOREGROUND};
    rst_str_copy(fg_ev.bid, sizeof(fg_ev.bid), "com.lili.jetbrowser");
    int need_bg = 0;
    appmon_apply_single_event(&fg_ev, "2026-12-04", 0, &need_bg);
    bgkill_rule_state_t *bst = bgkill_get_rule_state("com.lili.jetbrowser");
    CHECK(bst && bst->tracked_pid == 3001 && bst->in_bg == 0 && need_bg == 0,
          "FG event latches tracked_pid for slow bgkill");

    appmon_event_t bg_ev = {.mono = 5000, .pid = 3001, .state = JP_BKS_STATE_BG_RUNNING};
    rst_str_copy(bg_ev.bid, sizeof(bg_ev.bid), "com.lili.jetbrowser");
    need_bg = 0;
    appmon_apply_single_event(&bg_ev, "2026-12-04", 0, &need_bg);
    CHECK(need_bg == 0, "pure slow-bgkill BG event skips forced full-table slow scan");
    CHECK(bst->in_bg == 1 && bst->bg_start_mono == 5000 && bst->bg_rounds == 1,
          "pure slow-bgkill BG event directly starts bg timer");

    appmon_event_t unk_ev = {.mono = 5001, .pid = 3002, .state = JP_BKS_STATE_BG_RUNNING};
    rst_str_copy(unk_ev.bid, sizeof(unk_ev.bid), "com.other.app");
    need_bg = 0;
    appmon_apply_single_event(&unk_ev, "2026-12-04", 0, &need_bg);
    CHECK(need_bg == 1, "non-slow-bgkill BG event still requests slow scan");

    printf("[4] appmon_is_slow_bgkill_only + APPMON direct bg timing OK\n");
}

/* [5] restart_load_config optional assert=0|1 + allow_assert kill gate */
static void test_restart_assert_config_and_gate(void) {
    mkdir(CONFIG_DIR, 0755);
    g_loglevel = JP_LOG_OFF;
    g_memp_memcap = 4096;
    g_restart_cfg_first_load = 1;
    memset(&s_restart_cfg_stamp, 0, sizeof(s_restart_cfg_stamp));

    FILE *f = fopen(RESTART_CONFIG_PATH, "w");
    CHECK(f != NULL, "create test restart.txt");
    if (!f) return;
    fprintf(f,
        "# test rules\n"
        "bid:com.example.legacy thr=500 bg=600 max=3 relaunch=1\n"
        "bid:com.xiaomi.miwatch.pro thr=150 bg=300 max=5 relaunch=0 assert=1\n"
        "bid:com.example.zero thr=400 bg=600 max=2 relaunch=1 assert=0\n"
        "bid:com.bad.val thr=400 bg=600 max=2 relaunch=1 assert=2\n"
        "bid:com.bad.dup thr=400 bg=600 max=2 relaunch=1 assert=1 assert=0\n"
        "bid:com.bad.key thr=400 bg=600 max=2 relaunch=1 extra=1\n"
        "bid:com.bad.extra thr=400 bg=600 max=2 relaunch=1 assert=1 foo=0\n");
    fclose(f);

    int rc = restart_load_config();
    CHECK(rc == 0, "restart_load_config returns 0");
    CHECK(g_nrestart_rules == 3, "parsed 3 valid rules");
    CHECK(g_restart_cfg_bad_count == 4, "rejected 4 invalid lines");
    CHECK(strcmp(g_restart_rules[0].bid, "com.example.legacy") == 0 &&
          g_restart_rules[0].allow_assert == 0,
          "5-token legacy rule defaults allow_assert=0");
    CHECK(strcmp(g_restart_rules[1].bid, "com.xiaomi.miwatch.pro") == 0 &&
          g_restart_rules[1].allow_assert == 1 &&
          g_restart_rules[1].relaunch == 0,
          "6-token assert=1 parsed properly");
    CHECK(strcmp(g_restart_rules[2].bid, "com.example.zero") == 0 &&
          g_restart_rules[2].allow_assert == 0,
          "6-token assert=0 parsed properly");

    restart_rule_t a = g_restart_rules[1];
    restart_rule_t b = g_restart_rules[1];
    CHECK(restart_rule_cfg_equal(&a, &b) == 1, "identical restart rules compare equal");
    b.allow_assert = 0;
    CHECK(restart_rule_cfg_equal(&a, &b) == 0, "allow_assert diff detected by restart_rule_cfg_equal");

    /* Kill-gate equivalence matching restart_round(): */
    int legacy_band40 = jp_kill_allowed_with_state(40, 0, 1, "com.example.legacy", 4001) ||
                        (g_restart_rules[0].allow_assert && 40 >= BAND_IDLE && 40 < BAND_PROTECT_DEFAULT);
    int legacy_frozen_assert = jp_kill_allowed_with_state(75, 0x46, 1, "com.example.legacy", 4001) ||
                               (g_restart_rules[0].allow_assert && 75 >= BAND_IDLE && 75 < BAND_PROTECT_DEFAULT);
    int miwatch_band40 = jp_kill_allowed_with_state(40, 0, 1, "com.xiaomi.miwatch.pro", 4002) ||
                         (g_restart_rules[1].allow_assert && 40 >= BAND_IDLE && 40 < BAND_PROTECT_DEFAULT);
    int miwatch_frozen_assert = jp_kill_allowed_with_state(75, 0x46, 1, "com.xiaomi.miwatch.pro", 4002) ||
                                (g_restart_rules[1].allow_assert && 75 >= BAND_IDLE && 75 < BAND_PROTECT_DEFAULT);
    int miwatch_fg = jp_kill_allowed_with_state(BAND_FOREGROUND, 0, 1, "com.xiaomi.miwatch.pro", 4002) ||
                     (g_restart_rules[1].allow_assert && BAND_FOREGROUND >= BAND_IDLE && BAND_FOREGROUND < BAND_PROTECT_DEFAULT);
    int miwatch_neg_sentinel = (g_restart_rules[1].allow_assert && (-1) >= BAND_IDLE && (-1) < BAND_PROTECT_DEFAULT);

    CHECK(legacy_band40 == 0 && legacy_frozen_assert == 0,
          "default rules remain fail-closed at band=40 and band=75 state=0x46");
    CHECK(miwatch_band40 == 1 && miwatch_frozen_assert == 1,
          "opted-in assert=1 rule passes band=40 and band=75 state=0x46");
    CHECK(miwatch_fg == 0, "assert=1 never touches foreground (>= BAND_PROTECT_DEFAULT)");
    CHECK(miwatch_neg_sentinel == 0, "assert=1 stays fail-closed on negative sentinel band=-1");

    unlink(RESTART_CONFIG_PATH);
    printf("[5] restart assert=0|1 config parsing & gating OK\n");
}

/* [6] fp_final / TARGET_REACHED / <5s exemption model + source anchors */
static void test_worker_model_and_source_anchors(void) {
    /* Model 6a: Binance secondary OVERRIDDEN (fp0=485, dropped to fp_ovr=394) */
    {
        uint64_t fp0 = 485, target = 350, fp_ovr = 394, last_fp = 394;
        int ovr_t = 7, short_sys_ovr = (ovr_t > 0 && ovr_t < PULSE_MIN_EFFECTIVE_SEC);
        uint64_t fp_final = fp_ovr; /* fresh from secondary override */
        (void)last_fp;
        CHECK(!short_sys_ovr, "7s window is not short_sys_ovr");
        CHECK(pulse_no_drop_judge(fp0, fp_final, target) == PD_VALID_DROP,
              "secondary OVERRIDDEN using latest fp_ovr (485->394) yields PD_VALID_DROP");
    }
    /* Model 6b: Early TARGET_REACHED stopped before t=15 uses last_fp instead of fp0 */
    {
        uint64_t fp0 = 500, target = 400, last_fp = 390;
        int has_fp15 = 0, has_fp30 = 0, has_fp60 = 0;
        uint64_t fp_final = has_fp60 ? 0 : (has_fp30 ? 0 : (has_fp15 ? 0 : last_fp));
        CHECK(fp_final == 390, "early TARGET_REACHED without fp15 uses last_fp");
        CHECK(pulse_no_drop_judge(fp0, fp_final, target) == PD_VALID_DROP,
              "early TARGET_REACHED 500->390 does not falsely trigger PD_NO_DROP");
    }
    /* Model 6c: <5s OVERRIDDEN window exempts PD_NO_DROP while preserving PD_VALID_DROP reset */
    {
        int ovr_t = 2;
        int fg_ovr = 0;
        int short_sys_ovr = (ovr_t > 0 && ovr_t < PULSE_MIN_EFFECTIVE_SEC);
        int no_drop_pulses = 1;
        CHECK(short_sys_ovr == 1, "ovr_t=2 < 5 triggers short_sys_ovr");
        if (!fg_ovr) {
            pulse_drop_judge_t j_nodrop = pulse_no_drop_judge(500, 500, 350);
            if (j_nodrop == PD_NO_DROP && !short_sys_ovr) no_drop_pulses++;
            else if (j_nodrop == PD_VALID_DROP) no_drop_pulses = 0;
        }
        CHECK(no_drop_pulses == 1, "<5s system override does not increment no_drop_pulses");

        if (!fg_ovr) {
            pulse_drop_judge_t j_drop = pulse_no_drop_judge(500, 440, 350);
            if (j_drop == PD_NO_DROP && !short_sys_ovr) no_drop_pulses++;
            else if (j_drop == PD_VALID_DROP) no_drop_pulses = 0;
        }
        CHECK(no_drop_pulses == 0, "<5s real drop still resets no_drop_pulses to 0");
    }

    /* Static source anchors: src/jetpilotd.c */
    char *jsrc = read_text_file("JP_SOURCE", "src/jetpilotd.c", "../src/jetpilotd.c");
    CHECK(jsrc != NULL, "read src/jetpilotd.c");
    if (jsrc) {
        CHECK(strstr(jsrc, "#define PULSE_REASSERT_MAX_COUNT 3") != NULL,
              "jetpilotd.c defines PULSE_REASSERT_MAX_COUNT 3");
        CHECK(strstr(jsrc, "#define PULSE_ESCALATE_SEC       5") != NULL,
              "jetpilotd.c defines PULSE_ESCALATE_SEC 5");
        CHECK(strstr(jsrc, "#define PULSE_MIN_EFFECTIVE_SEC  5") != NULL,
              "jetpilotd.c defines PULSE_MIN_EFFECTIVE_SEC 5");

        const char *wb = NULL, *we = NULL;
        CHECK(fn_slice(jsrc, "static void *pulse_worker_thread(", &wb, &we),
              "locate pulse_worker_thread");
        CHECK(range_has(wb, we, "reassert_count < PULSE_REASSERT_MAX_COUNT"),
              "worker uses PULSE_REASSERT_MAX_COUNT");
        CHECK(range_has(wb, we, "!is_suspended"),
              "worker skips reassert when JP_MEMSTAT_SUSPENDED");
        CHECK(range_has(wb, we, "diag_reassert_ok = 0;"),
              "worker resets diag_reassert_ok on each override");
        CHECK(range_has(wb, we, "have_rule && rule_snap.enabled &&"),
              "worker requires active rule before reasserting");
        CHECK(range_has(wb, we, "jp_is_candidate(band)"),
              "worker allows protected background bands (90..95) on PULSE_REASSERT via jp_is_candidate");
        CHECK(range_has(wb, we, "jp_is_candidate(esc_band)"),
              "worker allows protected background bands (90..95) on PULSE_ESCALATE via jp_is_candidate");
        CHECK(range_has(wb, we, "jp_is_foreground(cur_prio)"),
              "worker post-restore sampling stops on both 100 and 120 via jp_is_foreground");
        CHECK(jp_is_candidate(-1) == 0 && jp_is_candidate(0) == 1 &&
              jp_is_candidate(90) == 1 && jp_is_candidate(95) == 1 &&
              jp_is_candidate(100) == 0 && jp_is_candidate(120) == 0,
              "jp_is_candidate covers [0, 95] and excludes foreground >=100");
        CHECK(jp_is_foreground(95) == 0 && jp_is_foreground(100) == 1 &&
              jp_is_foreground(120) == 1,
              "jp_is_foreground covers >=100 including BAND_SYSTEM_ELEVATED");
        CHECK(range_has(wb, we, "escalate_attempts < 3 && loop_props_ok && !reasserted_this_sec"),
              "worker guards stage2 escalation with attempts/props/reassert check");
        CHECK(range_has(wb, we, "calc_pulse_limit_stage2("),
              "worker invokes calc_pulse_limit_stage2");
        CHECK(range_has(wb, we, "PULSE_ESCALATE app=%s"),
              "worker logs PULSE_ESCALATE");
        CHECK(range_has(wb, we, "has_fp15 ? fp15 : last_fp"),
              "worker fp_final falls back to last_fp");
        CHECK(range_has(wb, we, "if (judge == PD_NO_DROP && !short_sys_ovr)"),
              "worker exempts short_sys_ovr on PD_NO_DROP while keeping PD_VALID_DROP clear");
        {
            const char *esc_beg = strstr(wb, "proc_identity_t esc_ident;");
            const char *p_set = esc_beg ? strstr(esc_beg, "pulse_set_memlimit_props(pid, &esc_props)") : NULL;
            const char *p_rb = esc_beg ? strstr(esc_beg, "rb2.memlimit_inactive == (int32_t)L2") : NULL;
            const char *p_esc = esc_beg ? strstr(esc_beg, "escalated = 1;") : NULL;
            const char *p_log = esc_beg ? strstr(esc_beg, "PULSE_ESCALATE app=%s") : NULL;
            CHECK(esc_beg && p_set && p_rb && p_esc && p_log &&
                  !range_has(esc_beg, p_set, "escalated = 1;") &&
                  p_set < p_rb && p_rb < p_esc && p_esc < p_log && p_log < we,
                  "worker sets escalated = 1 only after Stage-2 write + readback verification");
        }

        const char *nb = NULL, *ne = NULL;
        CHECK(fn_slice(jsrc, "static int pulse_next_wait_ms(", &nb, &ne),
              "locate pulse_next_wait_ms");
        CHECK(range_has(nb, ne, "st->unresponsive && wall_now < st->unresponsive_until"),
              "pulse_next_wait_ms checks unresponsive_until");
        CHECK(range_has(nb, ne, "ctrl_slots_avail"),
              "pulse_next_wait_ms checks ctrl_slots_avail");
        CHECK(range_has(nb, ne, "app_same_day") &&
              range_has(nb, ne, "global_same_day") &&
              range_has(nb, ne, "eff_restore_tripped"),
              "pulse_next_wait_ms evaluates cross-day caps safely");

        const char *rb = NULL, *re = NULL;
        CHECK(fn_slice(jsrc, "static void restart_round(", &rb, &re),
              "locate restart_round");
        CHECK(range_has(rb, re, "rule->allow_assert && sys_band >= BAND_IDLE && sys_band < BAND_PROTECT_DEFAULT"),
              "restart_round honors [BAND_IDLE, BAND_PROTECT_DEFAULT) for allow_assert main check");
        CHECK(range_has(rb, re, "rule->allow_assert && rechk_nat >= BAND_IDLE && rechk_nat < BAND_PROTECT_DEFAULT"),
              "restart_round honors [BAND_IDLE, BAND_PROTECT_DEFAULT) for allow_assert recheck");
        CHECK(range_has(rb, re, "strcmp(skip_reason, \"band\") == 0 && fp_mb <= (uint64_t)rule->thr_mb"),
              "restart_round suppresses below-thr skip=band spam");
        free(jsrc);
    }

    /* Static source anchors: split App sources (or single file via JP_APP_SOURCE) */
    const char *app_override = getenv("JP_APP_SOURCE");
    if (app_override && app_override[0]) {
        char *msrc = read_text_file("JP_APP_SOURCE", NULL, NULL);
        CHECK(msrc != NULL, "read JP_APP_SOURCE");
        if (msrc) {
            CHECK(strstr(msrc, "assert=1") != NULL, "App source parses/serializes assert=1");
            CHECK(strstr(msrc, "allowAssert") != NULL, "App source has allowAssert property");
            CHECK(strstr(msrc, "允许后台断言态重启") != NULL,
                  "App source renders switch label 允许后台断言态重启");
            CHECK(strstr(msrc, "· 含后台断言") != NULL,
                  "App source renders card subtitle · 含后台断言");
            CHECK(strstr(msrc, "allowAssertSwitchToggled:") != NULL,
                  "App source implements allowAssertSwitchToggled:");
            free(msrc);
        }
    } else {
        char *models_src = read_text_file(NULL, "src/app/JPModels.m", "../src/app/JPModels.m");
        CHECK(models_src != NULL, "read src/app/JPModels.m");
        if (models_src) {
            CHECK(strstr(models_src, "assert=1") != NULL,
                  "JPModels.m parses/serializes assert=1");
            CHECK(strstr(models_src, "allowAssert") != NULL,
                  "JPModels.m handles allowAssert property");
            free(models_src);
        }
        char *rp_src = read_text_file(NULL, "src/app/JPRestartPulseTabVC.m", "../src/app/JPRestartPulseTabVC.m");
        CHECK(rp_src != NULL, "read src/app/JPRestartPulseTabVC.m");
        if (rp_src) {
            CHECK(strstr(rp_src, "allowAssert") != NULL,
                  "JPRestartPulseTabVC.m uses allowAssert property");
            CHECK(strstr(rp_src, "允许后台断言态重启") != NULL,
                  "JPRestartPulseTabVC.m renders switch label 允许后台断言态重启");
            CHECK(strstr(rp_src, "· 含后台断言") != NULL,
                  "JPRestartPulseTabVC.m renders card subtitle · 含后台断言");
            CHECK(strstr(rp_src, "allowAssertSwitchToggled:") != NULL,
                  "JPRestartPulseTabVC.m implements allowAssertSwitchToggled:");
            free(rp_src);
        }
    }

    printf("[6] worker model & source anchors OK\n");
}

int main(void) {
    test_pulse_get_cur_priority_o1();
    test_calc_pulse_limit_stage2();
    test_pulse_next_wait_ms_gate();
    test_appmon_slow_bgkill_only();
    test_restart_assert_config_and_gate();
    test_worker_model_and_source_anchors();

    if (g_fail != 0) {
        printf("FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL v0.8.9 BUILD 34 TESTS OK\n");
    return 0;
}
