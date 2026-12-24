/* test_v089_diag_channels.c — V9-DEV-R2 diag 通道增强回归（白盒：直接挂源码）。
 *
 * 覆盖（任务 t_b1858deb 验收标准 + R3 §4.2/§2.3）：
 *   [0] diag.txt 配置生效且类别上限随档位设置（回归锚点：diag_set_cat_caps
 *       曾只有定义、无任何调用点，全局上限恒 0 → 所有 DIAG 事件被当超限丢弃）；
 *   [1] 分路预算：500× PLS_SKIP 只占本类 300/日，其余类别零丢弃；
 *       diag_budget 只累计非 JETSAM 类别丢弃；
 *   [2] JETSAM 独立 40/日：100× JETSAM_STATE → 40 通过 + 60 独立丢弃，
 *       不吃 diag_budget；cat_jetsam_dropped 与 diag_jetsam_drop 同源可见；
 *   [3] PLS_SKIP 按 (bid,bg_session,reason) 去重：200 轮同因只发 1 行且重复
 *       不计 diag_latch；终态 gone 触发 PLS_FINAL（首态+终态），重复终态被
 *       f: 键吸收；PLS_FINAL 预算与 PLS_SKIP 同类不互相挤爆；
 *   [4] APPMON 只在 (bid,pid) 状态变更打行（8/4/2 每次转换记一次）；业务处理
 *       （appmon_apply_single_event / appmon_drain_events_ex）无条件执行——
 *       首次退后台置 need_bg=1（Tier 2 慢扫），同状态/已后台事件置 need_fast=1
 *       （Tier 1 快路径，契约见 8a23ca8 / test_v094_build43.c），日志去重零判定副作用
 *       （回归锚点：曾把整只 apply 短路在日志闸内）；
 *   [5] R3 统一尾部：每条 DIAG 行恰一个 day=YYYY-MM-DD hh=HH 后缀
 *       （回归锚点：20+ 处格式串补 day=%s hh=%s 却漏传实参 → -Wformat/UB）；
 *   [6] 跨日重置：diag_reset_day 清类别计数并按当前等级重设上限（非 0）；
 *   [7] diag.txt 非法值安全回落 off、恢复合法值即回 detailed（R3 §5.3/§8.2-C3）；
 *   [8] F1(V9-AUD4 P2)：PLS_OVERRIDE 发射点必须走专属类别 DIAGLOG_PLS_OVERRIDE——
 *       运行时 305× PLS_OVERRIDE 只压本类 300/日（dropped=5）、OTHER 桶零污染；
 *       源码静态断言：唯一 PLS_OVERRIDE 发射点的调用宏必须是 DIAGLOG_PLS_OVERRIDE(
 *       （回归锚点：:5690 曾漏接 plain DIAGLOG → cat_plsovr_dropped 恒 0、误计入 OTHER）；
 *   [9] F2(V9-AUD4 P3)：DIAG_CAT_OTHER 桶丢弃可见——310× plain DIAGLOG（OTHER 路）
 *       超 300/日 → cat_other_dropped=10 且计入 diag_budget；diag_stats_emit 的
 *       DIAG_STATS 行必须含全部 7 个 cat_*_dropped 字段，cat_other_dropped 与
 *       g_diag_cat_dropped[DIAG_CAT_OTHER] 同值（回归锚点：DIAG_STATS 曾缺该字段）。
 *
 * Build（仓库根；-DCONFIG_DIR 覆盖运行目录，daemon 侧为 #ifndef 守卫）:
 *   mkdir -p /tmp/jp_test_bin
 *   gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE \
 *       -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_diag_t"' -Itests -Isrc \
 *       tests/test_v089_diag_channels.c -o /tmp/jp_test_bin/v089_diag_asan -lpthread
 *   UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" /tmp/jp_test_bin/v089_diag_asan
 *   # 启用 JP_TEST_LOG_SINK 桩免 sudo 运行 → ALL v0.8.9 DIAG CHANNELS TESTS OK
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* 重命名 daemon main，让本文件提供测试入口；启用 JP_TEST_LOG_SINK 免 root 运行。 */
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

static void jp_test_log_sink(const char *line) {
    if (!line) return;
    FILE *f = fopen(LOG_PATH, "a");
    if (!f) return;
    fprintf(f, "%s\n", line);
    fclose(f);
}

/* ---- Darwin API 链接桩：仅满足白盒整源码编译的符号解析 ----
 * stub 头（tests/jp_apple_compat.h、CoreFoundation/、mach/、notify.h、sys/）
 * 只含声明，供 -fsyntax-only 语法门禁使用；本文件补最小 no-op 定义以便链接。
 * 本测试全部走 diag/appmon 纯观测路径，不会触发这些桩的任何调用。 */
int proc_pidpath(int pid, void *buffer, uint32_t buffersize) {
    (void)pid; (void)buffer; (void)buffersize; return 0;
}
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize) {
    (void)pid; (void)flavor; (void)arg; (void)buffer; (void)buffersize; return 0;
}
int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer) {
    (void)pid; (void)flavor; (void)buffer; return 0;
}
int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                         void *buffer, size_t buffersize) {
    (void)command; (void)pid; (void)flags; (void)buffer; (void)buffersize; return 0;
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

/* 统计 daemon.log 中含 needle 的行数（读不到文件返回 -1）。 */
static long log_count(const char *needle) {
    FILE *f = fopen(LOG_PATH, "r");
    if (!f) return -1;
    char buf[1024];
    long n = 0;
    while (fgets(buf, sizeof(buf), f)) {
        if (strstr(buf, needle)) n++;
    }
    fclose(f);
    return n;
}

/* 统计一行内 needle 出现次数。 */
static int line_count(const char *line, const char *needle) {
    int n = 0;
    const char *p = line;
    size_t nl = strlen(needle);
    while ((p = strstr(p, needle)) != NULL) { n++; p += nl; }
    return n;
}

static void write_diag_txt(const char *level) {
    FILE *f = fopen(DIAG_CONFIG_PATH, "w");
    if (!f) { printf("FAIL: cannot write %s\n", DIAG_CONFIG_PATH); exit(2); }
    fprintf(f, "level=%s\n", level);
    fclose(f);
    chmod(DIAG_CONFIG_PATH, 0644);
}

/* ---- V9-DEV-R2-FIX1 (F1/F2) 工具 ---- */

/* 读 src/jetpilotd.c 全文（JP_SOURCE 优先；读不到返回 NULL，调用方必须 FAIL，
 * 不允许静默通过——与 tests/README「源码断言读不到即 FAIL」一致）。 */
static char *read_source(void) {
    const char *cands[3];
    cands[0] = getenv("JP_SOURCE");
    cands[1] = "src/jetpilotd.c";
    cands[2] = "../src/jetpilotd.c";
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

/* daemon.log 中最后一条 event=DIAG_STATS 行（写入静态缓冲；找不到返回 NULL）。 */
static const char *stats_last_row(void) {
    static char row[2048];
    FILE *f = fopen(LOG_PATH, "r");
    if (!f) return NULL;
    char buf[2048];
    int found = 0;
    while (fgets(buf, sizeof(buf), f)) {
        if (strstr(buf, "event=DIAG_STATS")) {
            snprintf(row, sizeof(row), "%s", buf);
            found = 1;
        }
    }
    fclose(f);
    return found ? row : NULL;
}

/* 从 DIAG_STATS 行解析 <field>= 的无符号值；缺失返回 -1。 */
static long stats_get_field(const char *row, const char *field) {
    char pat[64];
    snprintf(pat, sizeof(pat), " %s=", field);
    const char *p = strstr(row, pat);
    if (!p) return -1;
    p += strlen(pat);
    return strtol(p, NULL, 10);
}

int main(void) {
    printf("=== v0.8.9 diag channels (V9-DEV-R2) ===\n");

    mkdir(CONFIG_DIR, 0755);
    unlink(LOG_PATH);
    unlink(LOG_OLD_PATH);
    unlink(DIAG_CONFIG_PATH);

    /* [0] diag.txt 生效 + 类别上限随档位设置 */
    write_diag_txt("detailed");
    diag_load_config();
    CHECK(diag_level_now() == DIAG_DETAILED, "diag.txt level=detailed applied");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_PLS_SKIP] == 300, "PLS_SKIP cap=300 at detailed");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_APPMON] == 300, "APPMON cap=300 at detailed");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_JETSAM] == (unsigned long)DIAG_JETSAM_DAY_CAP,
          "JETSAM cap fixed 40/day");
    CHECK(g_diag_cat_byte_cap[DIAG_CAT_PLS_SKIP] == DIAG_BYTE_CAP, "PLS byte cap=180KB");
    CHECK(g_diag_cat_byte_cap[DIAG_CAT_JETSAM] == (unsigned long)DIAG_JETSAM_DAY_CAP * 512UL,
          "JETSAM byte cap self-bounded (40x512B)");
    printf("[0] diag.txt config + per-category caps OK\n");

    /* [3] 先做去重（预算未饱和）：200 轮同 (bid,bg_session,reason) 只 1 行 */
    int latch0 = diag_latch_now();
    for (int i = 0; i < 200; i++) {
        diag_skip_note("dedup.bid", 7, DSK_DELAY_NOT_MET, i, 5, 90);
    }
    CHECK(log_count("event=PLS_SKIP bid=dedup.bid") == 1,
          "200x delay_not_met -> exactly 1 PLS_SKIP row");
    CHECK(diag_latch_now() == latch0, "repeat suppression does not inflate diag_latch");
    /* 终态 gone → PLS_FINAL（首态+终态）；重复终态被 f: 键吸收，第三次静默 */
    diag_skip_note("dedup.bid", 7, DSK_GONE, 201, 300, 90);
    diag_skip_note("dedup.bid", 7, DSK_GONE, 202, 300, 90);
    diag_skip_note("dedup.bid", 7, DSK_GONE, 203, 300, 90);
    CHECK(log_count("event=PLS_FINAL bid=dedup.bid") == 1, "PLS_FINAL kept exactly once");
    CHECK(log_count("event=PLS_SKIP bid=dedup.bid") == 2,
          "final-reason echo bounded (delay_not_met + gone), PLS_FINAL retained");
    CHECK(diag_latch_now() == latch0, "repeat suppression never inflates diag_latch");
    /* 本段已耗 PLS_SKIP 类别 3 个事件（skip×2 + final×1） */
    CHECK(g_diag_cat_events[DIAG_CAT_PLS_SKIP] == 3, "PLS_SKIP cat consumed 3");
    printf("[3] PLS_SKIP (bid,bg_session) dedup + PLS_FINAL retained OK\n");

    /* [1] 500× PLS_SKIP 直发（键各异，绕过去重）→ 类别预算 300，不外溢 */
    for (int i = 0; i < 500; i++) {
        char bid[32];
        snprintf(bid, sizeof(bid), "stress.bid%03d", i);
        DIAGLOG_PLS_SKIP(DIAG_DETAILED,
                "DIAG event=PLS_SKIP bid=%s reason=delay_not_met bg_session=%d round=%d elapsed=0 band=1 dedup_key=%s diag_dropped=%d diag_latch=%d diag_budget=%d",
                bid, 1, i, bid, 0, 0, 0);
    }
    CHECK(g_diag_cat_events[DIAG_CAT_PLS_SKIP] == 300, "PLS_SKIP events capped at 300");
    CHECK(g_diag_cat_dropped[DIAG_CAT_PLS_SKIP] == 203, "PLS_SKIP dropped == 500+3-300");
    CHECK(diag_budget_now() == 203, "diag_budget == non-JETSAM category drops only");
    CHECK(g_diag_cat_dropped[DIAG_CAT_CFGCIRCUIT] == 0, "CFG/CIRCUIT budget untouched");
    CHECK(g_diag_cat_dropped[DIAG_CAT_APPMON] == 0, "APPMON budget untouched");
    CHECK(g_diag_cat_dropped[DIAG_CAT_OTHER] == 0, "OTHER budget untouched");
    printf("[1] per-category budget: 500x PLS_SKIP capped, no cross-category crowding OK\n");

    /* [2] 100× JETSAM → 独立 40/日，diag_budget 不被污染 */
    for (int i = 0; i < 100; i++) {
        DIAGLOG_JETSAM(
                "DIAG event=JETSAM_STATE bid=%s pid=%d band=%d state=%s state_raw=0x%x dedup_key=%s diag_dropped=%d diag_latch=%d diag_budget=%d",
                "jetsam.bid", (int)getpid(), 1, "Running", 0x00, "jetsam.bid", 0, 0, 0);
    }
    CHECK(g_diag_jetsam_events == DIAG_JETSAM_DAY_CAP, "JETSAM events capped at 40");
    CHECK(diag_jetsam_dropped_now() == 100 - DIAG_JETSAM_DAY_CAP, "jetsam over-cap counted independently");
    CHECK(g_diag_cat_dropped[DIAG_CAT_JETSAM] == 100 - DIAG_JETSAM_DAY_CAP,
          "cat_jetsam_dropped mirrors g_diag_jetsam_dropped");
    CHECK(diag_budget_now() == 203, "diag_budget excludes JETSAM drops");
    CHECK(diag_dropped_now() == diag_latch_now() + 203 + (100 - DIAG_JETSAM_DAY_CAP),
          "diag_dropped = latch + non-jetsam budget + jetsam drops");
    printf("[2] JETSAM independent 40/day + separated diag_jetsam_drop OK\n");

    /* [4] APPMON 只状态变更打行；业务处理无条件执行（8a23ca8 分级路由契约） */
    appmon_event_t ev;
    memset(&ev, 0, sizeof(ev));
    rst_str_copy(ev.bid, sizeof(ev.bid), "appmon.bid");
    ev.pid = 4242;
    ev.mono = time(NULL);
    int need_bg = 0;
    ev.state = JP_BKS_STATE_BG_RUNNING;
    for (int i = 0; i < 50; i++) {
        need_bg = 0;
        s_appmon_last_need_fast = 0;
        appmon_apply_single_event(&ev, "2026-12-02", 0, &need_bg);
        /* 业务执行证据：首次退后台走 Tier 2（need_bg=1, need_fast=0）；
         * 第 2–50 次同状态重复 BG 走 Tier 1（need_bg=0, need_fast=1）。
         * 若旧缺陷将 apply 短路在日志去重闸内，两者皆为 0，此处必 FAIL。 */
        if (i == 0) {
            CHECK(need_bg == 1 && s_appmon_last_need_fast == 0,
                  "first BG event triggers Tier 2 slow scan (need_bg=1, need_fast=0)");
        } else {
            CHECK(need_bg == 0 && s_appmon_last_need_fast == 1,
                  "repeat BG event routes to Tier 1 fast path (need_bg=0, need_fast=1)");
        }
    }
    CHECK(log_count("event=APPMON bid=appmon.bid") == 1,
          "50x same-state APPMON -> exactly 1 row");
    ev.state = JP_BKS_STATE_BG_SUSPENDED;
    need_bg = 0;
    s_appmon_last_need_fast = 0;
    appmon_apply_single_event(&ev, "2026-12-02", 0, &need_bg);
    CHECK(need_bg == 0 && s_appmon_last_need_fast == 1,
          "BG_RUNNING->BG_SUSPENDED routes to Tier 1 (need_bg=0, need_fast=1)");
    need_bg = 0;
    s_appmon_last_need_fast = 0;
    appmon_apply_single_event(&ev, "2026-12-02", 0, &need_bg);
    CHECK(need_bg == 0 && s_appmon_last_need_fast == 1,
          "repeat BG_SUSPENDED routes to Tier 1 (need_bg=0, need_fast=1)");
    CHECK(log_count("event=APPMON bid=appmon.bid") == 2, "state change -> 1 more row");
    ev.state = JP_BKS_STATE_FOREGROUND;
    need_bg = 0;
    s_appmon_last_need_fast = 0;
    appmon_apply_single_event(&ev, "2026-12-02", 0, &need_bg);
    CHECK(need_bg == 0 && s_appmon_last_need_fast == 0,
          "BG_SUSPENDED->FOREGROUND is Tier 0 (need_bg=0, need_fast=0)");
    ev.state = JP_BKS_STATE_BG_RUNNING;
    need_bg = 0;
    s_appmon_last_need_fast = 0;
    appmon_apply_single_event(&ev, "2026-12-02", 0, &need_bg);
    CHECK(need_bg == 1 && s_appmon_last_need_fast == 0,
          "FOREGROUND->BG_RUNNING re-triggers Tier 2 slow scan (need_bg=1, need_fast=0)");
    CHECK(log_count("event=APPMON bid=appmon.bid") == 4,
          "8/4/2 transitions each logged once (fg->bg again included)");

    /* [4b] drain 全链路：同状态重复事件不打行，但业务 Tier 1 快路径仍必须推进
     * （直接写入 appmon 环绕过 ObjC 生产端；这是「日志去重零判定副作用」
     *  在真实投递路径上的证据——旧缺陷把 apply 短路在日志闸内，此处必 FAIL）。 */
    {
        time_t now_mono = time(NULL);
        pthread_mutex_lock(&s_appmon_mutex);
        g_appmon_active = 1;
        s_appmon_head = 0;
        s_appmon_count = 0;
        rst_str_copy(s_appmon_ring[0].bid, sizeof(s_appmon_ring[0].bid), "drain.bid");
        s_appmon_ring[0].pid = 5150;
        s_appmon_ring[0].state = JP_BKS_STATE_BG_RUNNING;
        s_appmon_ring[0].mono = now_mono;
        s_appmon_count = 1;
        pthread_mutex_unlock(&s_appmon_mutex);

        int drain_bg = 0, drain_fast = 0;
        CHECK(appmon_drain_events_ex(&drain_bg, &drain_fast) == 1 &&
              drain_bg == 1 && drain_fast == 0,
              "drain: first BG event applies and requests Tier 2 bg-scan");
        CHECK(log_count("event=APPMON bid=drain.bid") == 1, "drain: row logged");

        /* 同一状态重复事件再次入队（仅刷新 mono） */
        pthread_mutex_lock(&s_appmon_mutex);
        s_appmon_head = 0;
        s_appmon_count = 1;
        s_appmon_ring[0].mono = now_mono + 1;
        pthread_mutex_unlock(&s_appmon_mutex);

        drain_bg = 0;
        drain_fast = 0;
        CHECK(appmon_drain_events_ex(&drain_bg, &drain_fast) == 1,
              "drain: repeat event dequeued");
        CHECK(drain_bg == 0 && drain_fast == 1,
              "repeat BG event still advances Tier 1 fast path (dedup has no judgment side effect)");
        CHECK(log_count("event=APPMON bid=drain.bid") == 1, "drain: no extra row on repeat");
    }
    printf("[4] APPMON state-change-only rows, business unconditional OK\n");

    /* [5] R3 统一尾部：每条 DIAG 行恰一个 day=/hh= */
    {
        FILE *f = fopen(LOG_PATH, "r");
        CHECK(f != NULL, "daemon.log readable");
        if (f) {
            char buf[1024];
            long diag_lines = 0, bad_lines = 0;
            while (fgets(buf, sizeof(buf), f)) {
                if (!strstr(buf, "DIAG event=")) continue;
                diag_lines++;
                int nd = line_count(buf, " day=");
                int nh = line_count(buf, " hh=");
                if (nd != 1 || nh != 1 || !strstr(buf, " day=2")) bad_lines++;
            }
            fclose(f);
            CHECK(diag_lines >= 300, "diag lines present");
            CHECK(bad_lines == 0, "every DIAG row has exactly one day=/hh= tail");
        }
    }
    printf("[5] unified day=/hh= tail on every DIAG row OK\n");

    /* [6] 跨日重置：类别计数清零 + 上限按当前等级重设（非 0） */
    diag_reset_day();
    CHECK(g_diag_cat_events[DIAG_CAT_PLS_SKIP] == 0, "cat events reset");
    CHECK(g_diag_cat_bytes[DIAG_CAT_PLS_SKIP] == 0, "cat bytes reset");
    CHECK(g_diag_cat_dropped[DIAG_CAT_PLS_SKIP] == 0, "cat dropped reset");
    CHECK(g_diag_jetsam_events == 0, "jetsam events reset");
    CHECK(diag_budget_now() == 0 && diag_jetsam_dropped_now() == 0, "drops reset");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_PLS_SKIP] == 300, "caps re-applied after reset (not 0)");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_JETSAM] == (unsigned long)DIAG_JETSAM_DAY_CAP,
          "jetsam cap re-applied after reset");
    printf("[6] day rollover reset (counters + caps) OK\n");

    /* [7] diag.txt 非法值回落 off，恢复合法值即回 detailed */
    write_diag_txt("bogus");
    diag_load_config();
    CHECK(diag_level_now() == DIAG_OFF, "invalid level falls back to off");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_PLS_SKIP] == 0, "caps follow off");
    write_diag_txt("detailed");
    diag_load_config();
    CHECK(diag_level_now() == DIAG_DETAILED, "valid level re-applied");
    CHECK(g_diag_cat_event_cap[DIAG_CAT_PLS_SKIP] == 300, "caps re-set on every level change");
    printf("[7] diag.txt invalid->off fallback + restore OK\n");

    /* [8] F1(V9-AUD4 P2)：PLS_OVERRIDE 必须走专属类别 DIAG_CAT_PLS_OVERRIDE，
     * 不得落入 OTHER（回归锚点：:5690 发射点曾漏接 plain DIAGLOG →
     * cat_plsovr_dropped 恒 0、事件误计入 OTHER 桶共享预算）。 */
    {
        int budget_before = diag_budget_now();
        int other_dropped_before = g_diag_cat_dropped[DIAG_CAT_OTHER];
        int plsovr_events_before = g_diag_cat_events[DIAG_CAT_PLS_OVERRIDE];
        int plsovr_dropped_before = g_diag_cat_dropped[DIAG_CAT_PLS_OVERRIDE];
        for (int i = 0; i < 305; i++) {
            char bid[32];
            snprintf(bid, sizeof(bid), "ovr.bid%03d", i);
            DIAGLOG_PLS_OVERRIDE(DIAG_DETAILED,
                    "DIAG event=PLS_OVERRIDE bid=%s t=%d inactive=1/0x0 fp=%llu band=1 reassert=0 dedup_key=%s|-|override diag_dropped=%d diag_latch=%d diag_budget=%d",
                    bid, i, (unsigned long long)i, bid,
                    diag_dropped_now(), diag_latch_now(), diag_budget_now());
        }
        CHECK(g_diag_cat_events[DIAG_CAT_PLS_OVERRIDE] == plsovr_events_before + 300,
              "PLS_OVERRIDE events capped at own 300/day (detailed)");
        CHECK(g_diag_cat_dropped[DIAG_CAT_PLS_OVERRIDE] == plsovr_dropped_before + 5,
              "PLS_OVERRIDE over-cap drops land in dedicated bucket (cat_plsovr_dropped)");
        CHECK(g_diag_cat_dropped[DIAG_CAT_OTHER] == other_dropped_before,
              "PLS_OVERRIDE never counted into OTHER bucket");
        CHECK(diag_budget_now() == budget_before + 5,
              "diag_budget reflects plsovr drops (non-JETSAM bucket)");
    }
    /* F1 回归锚点（源码静态断言）：唯一 PLS_OVERRIDE 发射点的调用宏必须是
     * DIAGLOG_PLS_OVERRIDE(（修复前 DIAGLOG_PLS_OVERRIDE 零调用点、发射点
     * 仍是 plain DIAGLOG(），宏漏接即 FAIL，防止后续回退。 */
    {
        char *src = read_source();
        CHECK(src != NULL, "source readable for F1 static assertion (JP_SOURCE/src/../src)");
        if (src) {
            int fmt_count = 0;
            const char *p = src;
            while ((p = strstr(p, "DIAG event=PLS_OVERRIDE")) != NULL) { fmt_count++; p++; }
            CHECK(fmt_count == 1, "exactly one PLS_OVERRIDE emit site");
            /* 宏接通：DIAGLOG_PLS_OVERRIDE( 出现次数 ≥2（1 处 #define + ≥1 处调用；
             * 修复前仅 1 处 = 只有定义、零调用）。 */
            int macro_tokens = 0;
            p = src;
            while ((p = strstr(p, "DIAGLOG_PLS_OVERRIDE(")) != NULL) { macro_tokens++; p++; }
            CHECK(macro_tokens >= 2, "DIAGLOG_PLS_OVERRIDE wired (>=1 call site, not macro-only)");
            /* 发射点前最近的 DIAGLOG 调用行必须是专属宏，且不得是 plain DIAGLOG(。 */
            const char *fmt = strstr(src, "DIAG event=PLS_OVERRIDE");
            if (fmt) {
                const char *ls = src, *call_line = NULL;
                for (const char *q = src; q < fmt; q++) {
                    if (*q == '\n') {
                        size_t len = (size_t)(q - ls);
                        if (len > 0 && len < 256) {
                            char lbuf[256];
                            memcpy(lbuf, ls, len); lbuf[len] = '\0';
                            const char *s = lbuf;
                            while (*s == ' ' || *s == '\t') s++;
                            /* 仅认可执行调用行：含 DIAGLOG 与 '('，排除注释/#define 行 */
                            if (strstr(s, "DIAGLOG") && strchr(s, '(') &&
                                *s != '*' && *s != '/' && *s != '#') {
                                call_line = ls;
                            }
                        }
                        ls = q + 1;
                    }
                }
                CHECK(call_line != NULL, "nearest DIAGLOG call line found above emit site");
                if (call_line) {
                    size_t len = strnlen(call_line, 255);
                    if (len < 256) {
                        char lbuf[256];
                        memcpy(lbuf, call_line, len); lbuf[len] = '\0';
                        CHECK(strstr(lbuf, "DIAGLOG_PLS_OVERRIDE(") != NULL,
                              "PLS_OVERRIDE emit site uses DIAGLOG_PLS_OVERRIDE (F1 regression guard)");
                        CHECK(strstr(lbuf, "DIAGLOG(") == NULL,
                              "PLS_OVERRIDE emit site not regressed to plain DIAGLOG (F1)");
                    }
                }
            }
            free(src);
        }
    }
    printf("[8] PLS_OVERRIDE dedicated category + source regression assertion OK\n");

    /* [9] F2(V9-AUD4 P3)：OTHER 桶（plain DIAGLOG 路：PULSE v=2 / PLS_OVERRIDE /
     * PLS_STAGE / PLS_SAMPLE）超限丢弃必须可见——DIAG_STATS 需含
     * cat_other_dropped 字段且与 g_diag_cat_dropped[DIAG_CAT_OTHER] 同值
     * （回归锚点：DIAG_STATS 曾缺该字段，OTHER 真实桶丢弃不可见）。 */
    {
        int budget_before = diag_budget_now();
        int other_dropped_before = g_diag_cat_dropped[DIAG_CAT_OTHER];
        int other_events_before = g_diag_cat_events[DIAG_CAT_OTHER];
        for (int i = 0; i < 310; i++) {
            char bid[32];
            snprintf(bid, sizeof(bid), "other.bid%03d", i);
            DIAGLOG(DIAG_DETAILED,
                    "DIAG event=PLS_SAMPLE bid=%s t1=NA t15=NA t30=NA t60=NA cpu_ms=NA dedup_key=%s|-|sample diag_dropped=%d diag_latch=%d diag_budget=%d",
                    bid, bid, diag_dropped_now(), diag_latch_now(), diag_budget_now());
        }
        CHECK(g_diag_cat_events[DIAG_CAT_OTHER] == other_events_before + 300,
              "OTHER events capped at own 300/day (detailed)");
        CHECK(g_diag_cat_dropped[DIAG_CAT_OTHER] == other_dropped_before + 10,
              "OTHER over-cap drops counted in g_diag_cat_dropped[DIAG_CAT_OTHER]");
        CHECK(diag_budget_now() == budget_before + 10,
              "diag_budget includes OTHER drops (non-JETSAM bucket)");
        diag_stats_emit();
        const char *row = stats_last_row();
        CHECK(row != NULL, "DIAG_STATS row present in daemon.log");
        if (row) {
            CHECK(stats_get_field(row, "cat_other_dropped") ==
                  (long)g_diag_cat_dropped[DIAG_CAT_OTHER],
                  "DIAG_STATS cat_other_dropped == g_diag_cat_dropped[OTHER] (F2)");
            static const char *cat_fields[7] = {
                "cat_plsskip_dropped", "cat_plsovr_dropped", "cat_appmon_dropped",
                "cat_cfgcircuit_dropped", "cat_jetsam_dropped",
                "cat_diagstats_dropped", "cat_other_dropped",
            };
            for (int i = 0; i < 7; i++) {
                char msg[96];
                snprintf(msg, sizeof(msg), "DIAG_STATS emits %s (F2 attribution complete)",
                         cat_fields[i]);
                CHECK(stats_get_field(row, cat_fields[i]) >= 0, msg);
            }
            /* F1/F2 联合归因：[8] 留下的 5 次 PLS_OVERRIDE 丢弃必须出现在专属字段 */
            CHECK(stats_get_field(row, "cat_plsovr_dropped") ==
                  (long)g_diag_cat_dropped[DIAG_CAT_PLS_OVERRIDE],
                  "DIAG_STATS cat_plsovr_dropped == dedicated bucket (F1+F2 attribution)");
        }
    }
    printf("[9] OTHER bucket drop visible in DIAG_STATS (cat_other_dropped) OK\n");

    unlink(DIAG_CONFIG_PATH);
    unlink(LOG_PATH);
    unlink(LOG_OLD_PATH);
    rmdir(CONFIG_DIR);

    if (g_fail == 0) {
        printf("ALL v0.8.9 DIAG CHANNELS TESTS OK\n");
        return 0;
    }
    printf("RESULT: FAIL (%d)\n", g_fail);
    return 1;
}
