/* tests/test_v089_safety_batch1.c — v0.8.9 安全批模型（自包含 + 负向对照 + 源码静态断言）
 *
 * 覆盖：
 *  A7–A10  BL-021 fp 序列三态判定：近目标豁免写进函数本体、连续 2 次无降幅
 *          置位到当日 23:59:59、单次有效降幅只清连击不清标记、不读 PULSE_OVERRIDE；
 *  A19-a/b/c/d/f  tracked_pid 真变更清三字段、同 pid 回前台不清、APPMON 前台
 *          事件先于 pulse_round 时同样清（BL-021 不复发）；C1/C2/C3 负向对照复现；
 *  A11     配置两阶段逐 bid 清除（daymax-only / target-only / 仅保存 / 删后重建）；
 *
 *  源码静态断言（全部读 ../src/jetpilotd.c，或 src/jetpilotd.c / JP_SOURCE 指定；
 *  读不到即 FAIL，绝不静默通过）：
 *   A1/A2/A5  jp_prekill_verify 全文件恰 1 定义 + 恰 2 调用、两调用各在按内容
 *             定位的 kill(main_pid,SIGKILL) 前 30 行内；函数体禁用符号（memorystatus_control
 *             /jp_read_current_entry/start_sec/uniqueid/jp_log_write/JPLOG/任何状态写）
 *             0 命中；三个失败返回字面量 EINVAL / e?e:EIO / EPROTO 全在函数体内，
 *             `return e;`（errno==0 fail-open）与 `return errno;` 0 命中；
 *             pulse_check_candidate 内 unresponsive_until 闸恰 1 且在 delay 之前，
 *             pulse_revalidate_conditions / pulse_fast_gate_open 内各 0（复制闸必 FAIL）。
 *   A6①/②    pulse_load_config 的 wrlock→unlock 窗口内 s_pulse_mutex 0 命中，
 *             pulse_clear_unresponsive_bids() 调用恰 1 且严格在 unlock 之后（删调用必 FAIL）。
 *   A6③/A19-e 全文件按持有者类型扫描 tracked_pid 直接赋值（空白容忍，排除 ==）：
 *             pulse_app_state_t 在 helper 外恰 0 / helper 内恰 1；rst_rule_state_t 3 处、
 *             bgkill_rule_state_t 4 处同名字段排除（变量 st/bst/r_state 跨函数按声明类型消歧）。
 *   A19-f     APPMON 前台 helper 调用在既有 s_pulse_mutex 临界区内，无新锁边。
 *   A3        按内容定位两处 kill 行（不写死行号），前 30 行切片含唯一 read_fail
 *             else 块（ESRCH 静默 + INFO 取证 + main_state/main_state_known）。
 *   BL-021    三处字面锚点：阈值 2/2、EOD 23:59:59（两处）、time(NULL) < unresponsive_until。
 *   A14       常量值断言：PULSE_DEADLINE_BG_SEC=25、PULSE_GUARD_PCT=95、BAND_FREEZER=75。
 *   A20       state=NA 二态渲染 / OBS_ONCE_PER_DAY_SLOTS 256（覆盖 5 tag×32 bid=160 键）
 *             / version 0.8.9 三元组。
 *
 * 行为部分为自包含逻辑模型（非源码逐字提取），用于证明修复/负向对照的行为差异；
 * 「半修不可检出」由上面的源码静态断言兜底。真机日志判读仍需验收。
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <errno.h>
#include <ctype.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

/* ==================== A7–A10: fp 三态判定 ==================== */
typedef enum { PD_NEAR_TARGET = 0, PD_NO_DROP, PD_VALID_DROP } judge_t;

/* 与 jetpilotd.c 的 pulse_no_drop_judge 同构 */
static judge_t judge(uint64_t fp0, uint64_t fp_final, uint64_t target) {
    if (fp0 * 10 <= target * 11) return PD_NEAR_TARGET;
    if (fp_final + 5 >= fp0) return PD_NO_DROP;
    return PD_VALID_DROP;
}
/* 负向对照：修复前无近目标豁免 */
static judge_t judge_pre(uint64_t fp0, uint64_t fp_final, uint64_t target) {
    (void)target;
    return (fp_final + 5 >= fp0) ? PD_NO_DROP : PD_VALID_DROP;
}

typedef struct {
    int    tracked_pid;
    int    unresponsive;
    time_t until;
    int    no_drop;
    int    total;
} appst_t;

/* 与 worker 置位块同构；ovr_t 不参与判定（不读 PULSE_OVERRIDE） */
static void feed_fp(appst_t *st, uint64_t fp0, uint64_t fp_final,
                    uint64_t target, time_t now, int ovr_t) {
    (void)ovr_t;
    judge_t j = judge(fp0, fp_final, target);
    if (j == PD_NO_DROP) {
        st->no_drop++;
        if (st->total >= 2 && st->no_drop >= 2 && !st->unresponsive) {
            st->unresponsive = 1;
            struct tm tm_end;
            time_t n = now;
            localtime_r(&n, &tm_end);
            tm_end.tm_hour = 23; tm_end.tm_min = 59; tm_end.tm_sec = 59;
            tm_end.tm_isdst = -1;
            time_t eod = mktime(&tm_end);
            if (eod <= n) eod = n + 1;
            st->until = eod;
        }
    } else if (j == PD_VALID_DROP) {
        st->no_drop = 0;   /* 有效降幅只清连击，不清 unresponsive */
    }
}

static int gate_open(const appst_t *st, time_t now) {
    return !(st->unresponsive && now < st->until);
}

/* ==================== A19: tracked_pid helper 模型 ==================== */
static void set_tracked(appst_t *st, int new_pid) {
    if (st->tracked_pid == new_pid) return;   /* 同 pid 不清 */
    st->unresponsive = 0;
    st->until = 0;
    st->no_drop = 0;
    st->tracked_pid = new_pid;
}
/* 负向对照 C1/C2/C3: 直接赋值不清三字段 */
static void raw_set_tracked(appst_t *st, int new_pid) { st->tracked_pid = new_pid; }

static void make_stuck(appst_t *st) {
    memset(st, 0, sizeof(*st));
    st->tracked_pid = 100;
    st->unresponsive = 1;
    st->until = 999999;
    st->no_drop = 2;
    st->total = 13;
}

/* ==================== A11: 配置两阶段逐 bid 清除模型 ==================== */
typedef struct {
    char   bid[32];
    int    enabled, target, n, daymax, delay;
} rule_t;
static int need_clear(const rule_t *o, const rule_t *n) {
    if (!o) return 1;                       /* 删后重建 / 新 bid */
    return o->enabled != n->enabled || o->target != n->target ||
           o->n != n->n || o->delay != n->delay;   /* daymax 不在清除集 */
}

/* ==================== A1/A2: kill 前置身份核模型 ==================== */
/* read_rc<=0 表示 proc_pidpath 失败；read_errno 为其 errno（可能为 0） */
static int verify_model(int pid, const char *cached, const char *live,
                        int read_rc, int read_errno) {
    if (pid <= 0 || !cached || !cached[0]) return EINVAL;
    if (read_rc <= 0) return read_errno ? read_errno : EIO;
    if (strcmp(live, cached) != 0) return EPROTO;
    return 0;
}
/* 负向对照已移除：verify_pre_failopen() 恒返回 0、对实现改动无判别力。
 * fail-open 的负向检测改由源码断言驱动：jp_prekill_verify 函数体内
 * `return e;` / `return errno;` 必须 0 命中，且 `return e ? e : EIO;` 必须命中。 */

/* ==================== 源码读取 / 锚点工具 ==================== */
static int read_source(char *buf, size_t cap) {
    const char *cand[4];
    int n = 0;
    const char *env = getenv("JP_SOURCE");
    if (env && env[0]) cand[n++] = env;
    cand[n++] = "../src/jetpilotd.c";
    cand[n++] = "src/jetpilotd.c";
    cand[n] = NULL;
    for (int i = 0; i < n; i++) {
        FILE *f = fopen(cand[i], "rb");
        if (!f) continue;
        size_t got = fread(buf, 1, cap - 1, f);
        fclose(f);
        buf[got] = '\0';
        return 1;
    }
    return 0;
}
static int src_count(const char *src, const char *needle) {
    int n = 0;
    const char *p = src;
    while ((p = strstr(p, needle)) != NULL) { n++; p += strlen(needle); }
    return n;
}
/* 空白容忍计数：unresponsive <ws> = <ws> 0（不匹配 unresponsive_until） */
static int count_unresponsive_clear(const char *src) {
    int n = 0;
    const char *p = src;
    while ((p = strstr(p, "unresponsive")) != NULL) {
        const char *q = p + strlen("unresponsive");
        while (*q == ' ' || *q == '\t') q++;
        if (*q == '=') {
            q++;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '0') n++;
        }
        p += strlen("unresponsive");
    }
    return n;
}
/* 按函数签名抽取函数体（大括号配对，起点为签名后第一个 '{'） */
static int extract_fn(const char *src, const char *sig, char *out, size_t cap) {
    const char *s = strstr(src, sig);
    if (!s) return 0;
    const char *p = strchr(s, '{');
    if (!p) return 0;
    int depth = 0, len = 0;
    for (; *p; p++) {
        if (*p == '{') depth++;
        if (len < (int)cap - 1) out[len++] = *p;
        if (*p == '}') {
            depth--;
            if (depth == 0) break;
        }
    }
    out[len] = '\0';
    return depth == 0;
}
/* 取某 needle 首次出现处之前 max_lines 行的切片（用于 A3 内容定位 kill 行） */
static int slice_before_line(const char *src, const char *needle, int max_lines,
                             char *out, size_t cap) {
    const char *p = strstr(src, needle);
    if (!p) return 0;
    const char *start = p;
    int lines = 0;
    while (start > src && lines < max_lines) {
        start--;
        if (*start == '\n') lines++;
    }
    size_t len = (size_t)(p - start);
    if (len >= cap) len = cap - 1;
    memcpy(out, start, len);
    out[len] = '\0';
    return 1;
}

/* 匹配的右花括号（p 指向 '{'）；返回 '}' 位置，失败返回 NULL */
static const char *brace_end(const char *p) {
    int depth = 0;
    for (; *p; p++) {
        if (*p == '{') depth++;
        else if (*p == '}') { if (--depth == 0) return p; }
    }
    return NULL;
}
/* 函数边界：[签名起点, 右花括号+1)；按签名定位，不写死行号 */
static int fn_bounds(const char *src, const char *sig, const char **beg, const char **end) {
    const char *s = strstr(src, sig);
    if (!s) return 0;
    const char *b = strchr(s, '{');
    if (!b) return 0;
    const char *e = brace_end(b);
    if (!e) return 0;
    *beg = s; *end = e + 1;
    return 1;
}
/* 有界计数（函数体/窗口切片专用，src_count 只吃 NUL 结尾整串） */
static int src_count_range(const char *beg, const char *end, const char *needle) {
    int n = 0;
    size_t nl = strlen(needle);
    const char *p = beg;
    while (p < end && (p = strstr(p, needle)) != NULL) {
        if ((size_t)(p - beg) + nl > (size_t)(end - beg)) break;
        n++; p += nl;
    }
    return n;
}
/* 取 pos 之前 max_lines 行的切片（按内容定位的任意第 N 处 kill 行） */
static int slice_before_offset(const char *src, const char *pos, int max_lines,
                               char *out, size_t cap) {
    const char *start = pos;
    int lines = 0;
    while (start > src && lines < max_lines) { start--; if (*start == '\n') lines++; }
    size_t len = (size_t)(pos - start);
    if (len >= cap) len = cap - 1;
    memcpy(out, start, len);
    out[len] = '\0';
    return 1;
}
/* 前一个列首 '}' 之后作为本次查找的下界——阻止跨函数误取同名变量的声明 */
static const char *region_start_before(const char *src, const char *pos) {
    const char *lo = src;
    for (const char *q = src; q < pos; q++)
        if (*q == '}' && (q == src || q[-1] == '\n')) lo = q + 1;
    return lo;
}
/* 在 [lo,hi) 内找 `<holder type> *<var>` 声明，返回最近一次的类型名（静态串） */
static const char *find_decl_type(const char *lo, const char *hi, const char *var) {
    static const char *types[] = {
        "pulse_app_state_t", "rst_rule_state_t", "bgkill_rule_state_t"
    };
    const char *best = NULL, *best_type = NULL;
    size_t vl = strlen(var);
    for (int t = 0; t < 3; t++) {
        const char *p = lo;
        while (p < hi && (p = strstr(p, types[t])) != NULL) {
            if (p >= hi) break;
            const char *q = p + strlen(types[t]);
            while (q < hi && (*q == ' ' || *q == '\t')) q++;
            if (q < hi && *q == '*') {
                q++;
                while (q < hi && (*q == ' ' || *q == '\t')) q++;
                if ((size_t)(hi - q) >= vl && strncmp(q, var, vl) == 0 &&
                    (q + vl >= hi ||
                     !(isalnum((unsigned char)q[vl]) || q[vl] == '_')) &&
                    (!best || p > best)) {
                    best = p; best_type = types[t];
                }
            }
            p++;
        }
    }
    return best_type;
}
/* 全文件按持有者类型扫描 `<var>->tracked_pid <ws>=<ws> ...`（空白容忍、排除 == 与字段声明）。
 * 分类：pulse_app_state_t 在 helper 内 / 外；rst_rule_state_t；bgkill_rule_state_t；无法解析。 */
static void count_tracked_by_type(const char *src,
                                  const char *helper_beg, const char *helper_end,
                                  int *pulse_in, int *pulse_out,
                                  int *rst_cnt, int *bgk_cnt, int *unknown) {
    *pulse_in = *pulse_out = *rst_cnt = *bgk_cnt = *unknown = 0;
    const char *p = src;
    while ((p = strstr(p, "tracked_pid")) != NULL) {
        const char *q = p + strlen("tracked_pid");
        while (*q == ' ' || *q == '\t') q++;
        if (*q == '=' && q[1] != '=') {
            const char *a = p;
            while (a > src && (a[-1] == ' ' || a[-1] == '\t')) a--;
            char var[64];
            size_t vl = 0;
            if (a > src && a[-1] == '>') {
                a--;                                   /* '>' */
                while (a > src && (a[-1] == ' ' || a[-1] == '\t')) a--;
                if (a > src && a[-1] == '-') a--;      /* '-' of -> */
                const char *e = a;
                while (a > src && (isalnum((unsigned char)a[-1]) || a[-1] == '_')) a--;
                vl = (size_t)(e - a);
                if (vl && vl < sizeof(var)) memcpy(var, a, vl);
            }
            if (vl == 0 || vl >= sizeof(var)) {
                (*unknown)++;
            } else {
                var[vl] = '\0';
                const char *ty = find_decl_type(region_start_before(src, p), p, var);
                if (!ty) (*unknown)++;
                else if (strcmp(ty, "pulse_app_state_t") == 0) {
                    if (p >= helper_beg && p < helper_end) (*pulse_in)++;
                    else (*pulse_out)++;
                } else if (strcmp(ty, "rst_rule_state_t") == 0) (*rst_cnt)++;
                else if (strcmp(ty, "bgkill_rule_state_t") == 0) (*bgk_cnt)++;
                else (*unknown)++;
            }
        }
        p += strlen("tracked_pid");
    }
}
/* `#define <name> <ws> <value>` 的值断言（空白容忍，避免对齐空格造成脆弱断言） */
static int define_value_is(const char *src, const char *name, const char *value) {
    const char *p = src;
    size_t nl = strlen(name), vl = strlen(value);
    while ((p = strstr(p, "#define")) != NULL) {
        const char *q = p + 7;
        while (*q == ' ' || *q == '\t') q++;
        if (strncmp(q, name, nl) == 0 &&
            !(isalnum((unsigned char)q[nl]) || q[nl] == '_')) {
            q += nl;
            while (*q == ' ' || *q == '\t') q++;
            if (strncmp(q, value, vl) == 0 &&
                !(isalnum((unsigned char)q[vl]) || q[vl] == '_')) return 1;
        }
        p += 7;
    }
    return 0;
}

int main(void) {
    printf("=== v0.8.9 safety batch model ===\n");

    /* [A7] 连续 2 次无降幅 → 置位到当日 23:59:59 */
    appst_t st;
    time_t now = time(NULL);
    memset(&st, 0, sizeof(st));
    st.total = 2;
    feed_fp(&st, 273, 272, 150, now, 0);
    CHECK(st.unresponsive == 0);            /* 第 1 次仅累计 */
    feed_fp(&st, 273, 271, 150, now, 0);
    CHECK(st.unresponsive == 1);
    CHECK(st.until > now);
    {
        struct tm t;
        time_t u = st.until;
        localtime_r(&u, &t);
        CHECK(t.tm_hour == 23 && t.tm_min == 59 && t.tm_sec == 59);
    }
    CHECK(gate_open(&st, now) == 0);        /* 有效期内不发 pulse */
    printf("[A7] 2 consecutive no-drop -> unresponsive until EOD; gate closed\n");

    /* [A8] 单次偶然有效降幅只清连击，不清标记 */
    feed_fp(&st, 273, 250, 150, now, 0);
    CHECK(st.no_drop == 0);
    CHECK(st.unresponsive == 1);
    CHECK(gate_open(&st, now) == 0);
    printf("[A8] valid drop clears streak only; unresponsive stays set\n");

    /* [A9] 近目标豁免写进函数本体；165/166 边界 */
    CHECK(judge(160, 159, 150) == PD_NEAR_TARGET);
    CHECK(judge(165, 160, 150) == PD_NEAR_TARGET);
    CHECK(judge(166, 161, 150) == PD_NO_DROP);
    CHECK(judge_pre(160, 159, 150) == PD_NO_DROP);   /* 负向：修复前会误累计 */
    {
        appst_t near;
        memset(&near, 0, sizeof(near));
        near.total = 5; near.no_drop = 1; near.unresponsive = 0;
        feed_fp(&near, 160, 159, 150, now, 0);
        CHECK(near.no_drop == 1 && near.unresponsive == 0);
    }
    printf("[A9] near-target (fp0<=target*1.1) neutral; 165/166 boundary OK\n");

    /* [A10] t=1 覆盖但有有效降幅 → 不置位（证明未读 PULSE_OVERRIDE） */
    {
        appst_t ovr;
        memset(&ovr, 0, sizeof(ovr));
        ovr.total = 13;
        feed_fp(&ovr, 600, 520, 150, now, 1);        /* ovr_t=1 */
        CHECK(judge(600, 520, 150) == PD_VALID_DROP);
        CHECK(ovr.unresponsive == 0);
    }
    printf("[A10] PULSE_OVERRIDE not read; valid drop with ovr_t=1 does not trip\n");

    /* [A19-a/b/c] 新 pid 首次观测（候选/100/120）即清三字段 */
    {
        appst_t a;
        make_stuck(&a);
        set_tracked(&a, 4242);                       /* 顶部 helper 覆盖 100/120/候选 */
        CHECK(a.unresponsive == 0 && a.until == 0 && a.no_drop == 0);
        CHECK(a.tracked_pid == 4242);
        printf("[A19-a/b/c] new pid first observation clears 3 fields\n");
    }
    /* [A19-d] 同 pid 回前台不清 */
    {
        appst_t d;
        make_stuck(&d);
        d.tracked_pid = 4242;
        set_tracked(&d, 4242);
        CHECK(d.unresponsive == 1 && d.until == 999999 && d.no_drop == 2);
        printf("[A19-d] same-pid foreground no clear (ADR decision 8)\n");
    }
    /* [A19-f] APPMON 前台事件先于 pulse_round：helper 先清，随后 round 快照 0 但门开 */
    {
        appst_t f;
        make_stuck(&f);
        set_tracked(&f, 7777);                       /* :8433 APPMON 前台 helper */
        int pid_changed = (f.tracked_pid != 7777);   /* pulse_round 顶部快照 = 0 */
        set_tracked(&f, 7777);                       /* 顶部 helper 提前 return */
        CHECK(pid_changed == 0);
        CHECK(f.unresponsive == 0 && f.until == 0 && f.no_drop == 0);
        CHECK(gate_open(&f, 999998) == 1);           /* 门开，BL-021 不复发 */
        printf("[A19-f] APPMON-first clears before round; gate open (BL-021 fixed)\n");
    }
    /* [C1] 负向：保留 :8270 直接赋值（不清）+ 顶部快照 0 → 门关，BL-021 复现 */
    {
        appst_t c;
        make_stuck(&c);
        raw_set_tracked(&c, 8888);
        int pid_changed = (c.tracked_pid != 8888);
        if (pid_changed) { c.unresponsive = 0; c.until = 0; c.no_drop = 0; }
        CHECK(pid_changed == 0);
        CHECK(c.unresponsive == 1 && c.until == 999999 && c.no_drop == 2);
        CHECK(gate_open(&c, 999998) == 0);
        printf("[C1] negative: raw :8270 assignment reproduces BL-021 (gate closed)\n");
    }
    /* [C2] 负向：只在候选档 :5885 清；新 pid 先在 100 档被 raw 改写 → 候选时条件已假 */
    {
        appst_t c;
        make_stuck(&c);
        raw_set_tracked(&c, 9999);                   /* 100 档先改写 */
        if (c.tracked_pid != 9999) { c.unresponsive = 0; c.until = 0; c.no_drop = 0; }
        CHECK(c.unresponsive == 1 && gate_open(&c, 999998) == 0);
        printf("[C2] negative: :5885-only clear reproduces BL-021\n");
    }
    /* [C3] 负向：顶部 helper 修复但 APPMON 仍 raw 改写 */
    {
        appst_t c;
        make_stuck(&c);
        set_tracked(&c, 1234);                       /* 顶部 helper 生效 */
        CHECK(c.unresponsive == 0);
        make_stuck(&c);                              /* 重新置位模拟后续停用 */
        raw_set_tracked(&c, 5678);                   /* APPMON raw 覆盖 → 不清 */
        int pid_changed = (c.tracked_pid != 5678);
        if (pid_changed) { c.unresponsive = 0; c.until = 0; c.no_drop = 0; }
        CHECK(pid_changed == 0 && c.unresponsive == 1 && gate_open(&c, 999998) == 0);
        printf("[C3] negative: top helper + raw APPMON mutation reproduces BL-021\n");
    }

    /* [A11] 配置两阶段逐 bid 清除 */
    {
        rule_t old = { .bid="com.a", .enabled=1, .target=150, .n=10, .daymax=3, .delay=10 };
        rule_t nw = old;
        nw.daymax = 4;
        CHECK(need_clear(&old, &nw) == 0);            /* daymax-only 不清 */
        nw = old; nw.target = 200;
        CHECK(need_clear(&old, &nw) == 1);            /* target-only 清该 bid */
        nw = old;
        CHECK(need_clear(&old, &nw) == 0);            /* 仅保存全不清 */
        CHECK(need_clear(NULL, &old) == 1);           /* 删后重建 / 新 bid 清 */
        printf("[A11] two-phase config clear: per-bid fields only; daymax excluded\n");
    }

    /* [A1/A2] kill 前置身份核：失败路径全非 0（负向 fail-open 由源码断言兜底） */
    CHECK(verify_model(0, "/App", "/App", 1, 0) != 0);
    CHECK(verify_model(100, "", "/App", 1, 0) != 0);
    CHECK(verify_model(100, NULL, "/App", 1, 0) != 0);
    CHECK(verify_model(100, "/App", "/App", -1, 0) == EIO);   /* errno==0 兜底 */
    CHECK(verify_model(100, "/App", "/App", -1, ESRCH) == ESRCH);
    CHECK(verify_model(100, "/App", "/Other", 1, 0) == EPROTO);
    CHECK(verify_model(100, "/App", "/App", 1, 0) == 0);
    printf("[A1/A2] model: prekill verify failure returns all non-zero; no fail-open\n");

    /* ============ 源码静态断言（源码切片驱动，非自包含模型） ============ */
    {
        static char src[1 << 20];                    /* 源码 ~400KB */
        CHECK(read_source(src, sizeof(src)));

        /* A6③: unresponsive 清零恰好 4 处（日重置2 + 配置helper1 + tracked helper1）。
         * 空白容忍：多一处（如 candidate 分支复活）即 FAIL。 */
        CHECK(count_unresponsive_clear(src) == 4);

        /* ---------- P2-1 A1/A2/A5: jp_prekill_verify 定义/调用/函数体/失败字面量 ---------- */
        {
            const char *beg = NULL, *end = NULL;
            static char body[4096];
            CHECK(fn_bounds(src, "static int jp_prekill_verify(", &beg, &end));
            CHECK(src_count(src, "static int jp_prekill_verify(pid_t pid, const char *cached_path) {") == 1);
            CHECK(src_count(src, "jp_prekill_verify(") == 3);              /* 1 定义 + 2 调用 */
            CHECK(src_count(src, "jp_prekill_verify(main_pid, main_path)") == 2);
            size_t blen = (size_t)(end - beg);
            CHECK(blen && blen < sizeof(body));
            memcpy(body, beg, blen); body[blen] = '\0';

            /* 函数体禁用符号 0 命中：只读 path，不重判门槛、不写状态、不打日志 */
            CHECK(src_count(body, "memorystatus_control") == 0);
            CHECK(src_count(body, "jp_read_current_entry") == 0);
            CHECK(src_count(body, "start_sec") == 0);
            CHECK(src_count(body, "uniqueid") == 0);
            CHECK(src_count(body, "jp_log_write") == 0);
            CHECK(src_count(body, "JPLOG") == 0);
            CHECK(src_count(body, "->") == 0);        /* 任何经指针的状态写 */
            CHECK(src_count(body, "g_") == 0);        /* 任何全局状态写 */

            /* 三个失败返回字面量都在函数体内；fail-open 负向变体必须 0 命中 */
            CHECK(src_count(body, "return EINVAL;") == 1);
            CHECK(src_count(body, "return e ? e : EIO;") == 1);
            CHECK(src_count(body, "return EPROTO;") == 1);
            CHECK(src_count(body, "return e;") == 0);
            CHECK(src_count(body, "return errno;") == 0);

            /* 两处调用分别位于按内容定位的 kill(main_pid,SIGKILL) 前 30 行内（不写死行号） */
            CHECK(src_count(src, "int krc = kill(main_pid, SIGKILL);") == 2);
            const char *kp = src;
            int kills = 0;
            while ((kp = strstr(kp, "int krc = kill(main_pid, SIGKILL);")) != NULL) {
                static char slice[4096];
                CHECK(slice_before_offset(src, kp, 30, slice, sizeof(slice)));
                CHECK(src_count(slice, "jp_prekill_verify(main_pid, main_path)") == 1);
                kills++;
                kp += strlen("int krc = kill(main_pid, SIGKILL);");
            }
            CHECK(kills == 2);
        }

        /* ---------- P2-1 A5: BL-021 唯一停用闸在 candidate，其余两函数各 0 ---------- */
        {
            const char *cb = NULL, *ce = NULL, *rb = NULL, *re = NULL, *fb = NULL, *fe = NULL;
            CHECK(fn_bounds(src, "static int pulse_check_candidate(", &cb, &ce));
            CHECK(fn_bounds(src, "static int pulse_revalidate_conditions(", &rb, &re));
            CHECK(fn_bounds(src, "static int pulse_fast_gate_open(", &fb, &fe));
            CHECK(src_count_range(cb, ce, "unresponsive_until") == 1);
            CHECK(src_count_range(cb, ce,
                  "if (st->unresponsive && time(NULL) < st->unresponsive_until)") == 1);
            /* 闸必须在 delay 判定之前（m4「闸移到 delay 之后」须 FAIL） */
            {
                const char *gate = strstr(cb, "if (st->unresponsive && time(NULL) < st->unresponsive_until)");
                const char *dly  = strstr(cb, "if (delay_elapsed < (time_t)rule->delay_s)");
                CHECK(gate && dly && gate < dly && dly < ce);
            }
            /* 复制闸到 revalidate / fast_gate 的负向变体必须 FAIL */
            CHECK(src_count_range(rb, re, "unresponsive_until") == 0);
            CHECK(src_count_range(rb, re, "unresponsive") == 0);
            CHECK(src_count_range(fb, fe, "unresponsive_until") == 0);
            CHECK(src_count_range(fb, fe, "unresponsive") == 0);
        }

        /* ---------- P2-2 A6①/②: pulse_load_config 锁窗口与清除调用位置 ---------- */
        {
            const char *beg = NULL, *end = NULL;
            CHECK(fn_bounds(src, "static int pulse_load_config(void)", &beg, &end));
            const char *wl = strstr(beg, "pthread_rwlock_wrlock(&s_rule_lock);");
            CHECK(wl && wl < end);
            const char *ul = strstr(wl, "pthread_rwlock_unlock(&s_rule_lock);");
            CHECK(ul && ul < end);
            /* ① wrlock→unlock 窗口内不得出现 s_pulse_mutex（两锁不嵌套） */
            CHECK(src_count_range(wl, ul, "s_pulse_mutex") == 0);
            /* ② pulse_clear_unresponsive_bids() 恰 1 次且严格在 unlock 之后；删调用必 FAIL */
            CHECK(src_count_range(beg, ul, "pulse_clear_unresponsive_bids(") == 0);
            CHECK(src_count_range(ul, end, "pulse_clear_unresponsive_bids(") == 1);
        }

        /* ---------- P2-2 A19-e: 全文件按持有者类型扫描 tracked_pid 直接赋值 ---------- */
        {
            static char helper[4096];
            const char *hb = NULL, *he = NULL;
            CHECK(extract_fn(src, "static void pulse_set_tracked_pid(", helper, sizeof(helper)));
            CHECK(fn_bounds(src, "static void pulse_set_tracked_pid(", &hb, &he));
            CHECK(src_count(helper, "tracked_pid = new_pid") == 1);
            int pin = 0, pout = 0, rst = 0, bgk = 0, unk = 0;
            count_tracked_by_type(src, hb, he, &pin, &pout, &rst, &bgk, &unk);
            CHECK(pin == 1);                 /* helper 内唯一直接赋值 */
            CHECK(pout == 0);                /* helper 外 pulse_app_state_t 零直接赋值 */
            CHECK(rst == 3);                 /* rst_rule_state_t 同名字段排除（3 处） */
            CHECK(bgk == 4);                 /* bgkill_rule_state_t 同名字段排除（4 处） */
            CHECK(unk == 0);                 /* 不留无法解析的裸写（新变量名也会命中） */
        }

        /* 保留两函数切片的补充断言：helper 调用点计数与 APPMON 裸写 0 命中 */
        {
            static char pr[65536], apmon[65536];
            CHECK(extract_fn(src, "static void pulse_round(", pr, sizeof(pr)));
            CHECK(src_count(pr, "tracked_pid = ") == 0);
            CHECK(src_count(pr, "pulse_set_tracked_pid(") == 3);   /* off / no-pid / 顶部 */
            CHECK(extract_fn(src, "static void appmon_apply_single_event(", apmon, sizeof(apmon)));
            CHECK(src_count(apmon, "pst->tracked_pid = ") == 0);
            CHECK(src_count(apmon, "pulse_set_tracked_pid(pst, ev->pid)") == 1);
            CHECK(src_count(src, "pulse_set_tracked_pid(") == 5);  /* 1 定义 + 4 调用 */

            /* A19-f 静态：APPMON 前台 helper 调用在既有锁内、无新锁边 */
            char *lock = strstr(apmon, "pthread_mutex_lock(&s_pulse_mutex);");
            char *call = strstr(apmon, "pulse_set_tracked_pid(pst, ev->pid);");
            char *unlock = strstr(apmon, "pthread_mutex_unlock(&s_pulse_mutex);");
            CHECK(lock && call && unlock);
            CHECK(lock < call && call < unlock);
        }

        /* ---------- A3: 按内容定位 kill 行，不写死行号；窗口 20→30 行 ---------- */
        {
            static char slice[4096];
            CHECK(slice_before_line(src, "int krc = kill(main_pid, SIGKILL);", 30,
                                    slice, sizeof(slice)));
            CHECK(src_count(slice, "jp_obs_fail_closed(\"RST\", \"read_fail\"") == 1);
            CHECK(src_count(slice, "if (e == ESRCH) { continue; }") == 1);
            CHECK(src_count(slice, "main_state, main_state_known") == 1);
            CHECK(strstr(slice, "if (e == ESRCH)") <
                  strstr(slice, "jp_obs_fail_closed(\"RST\", \"read_fail\""));
            CHECK(src_count(src, "jp_obs_fail_closed(\"RST\", \"read_fail\"") == 1);
        }

        /* ---------- P3 BL-021: 三处字面锚点（m12/m13/m14 须 FAIL） ---------- */
        CHECK(src_count(src, "st->total_pulses >= 2 && st->no_drop_pulses >= 2") == 1);
        CHECK(src_count(src, "tm_end.tm_hour = 23; tm_end.tm_min = 59; tm_end.tm_sec = 59;") == 2);
        CHECK(src_count(src, "time(NULL) < st->unresponsive_until") == 1);

        /* A9 静态：纯函数在 worker 定义之前、近目标写进本体 */
        {
            const char *j = strstr(src, "static pulse_drop_judge_t pulse_no_drop_judge(");
            const char *w = strstr(src, "static void *pulse_worker_thread(");
            CHECK(j && w && j < w);
            CHECK(src_count(src, "if (fp0 * 10 <= target_mb * 11) return PD_NEAR_TARGET;") == 1);
            CHECK(src_count(src, "pulse_no_drop_judge(fp0, fp_final, pulse_target_mb)") == 1);
        }

        /* A20: 二态渲染 / 每 bid 每天 / 256 槽覆盖 160 键 / 版本 */
        CHECK(src_count(src, "snprintf(state_str, sizeof(state_str), \"0x%x\", state)") == 1);
        CHECK(src_count(src, "snprintf(state_str, sizeof(state_str), \"NA\")") == 1);
        CHECK(src_count(src, "obs_log_once_per_day(bid, \"unresponsive\")") == 0); /* 见下方 bid 实参 */
        CHECK(src_count(src, "obs_log_once_per_day(dbid, \"unresponsive\")") == 1);
        CHECK(src_count(src, "DIAG event=PLS_SKIP") == 1);
        CHECK(src_count(src, "#define DSK_UNRESPONSIVE") == 1);
        CHECK(src_count(src, "#define OBS_ONCE_PER_DAY_SLOTS 256") == 1);
        CHECK(src_count(src, "256 >= 160") == 1);                 /* 5 tag×32 bid = 160 键 */
        CHECK(src_count(src, "PULSE_MAX_RULES(32) = 160") == 1);
        CHECK(src_count(src, "#define JP_VERSION   \"0.11.1\"") == 1);

        /* A14: 不变量锚点仍在 + 常量值断言（m15 25→30 / m16 95→90 须 FAIL） */
        CHECK(src_count(src, "calc_pulse_limit") >= 2);
        CHECK(src_count(src, "PULSE_DEADLINE_BG_SEC") >= 3);
        CHECK(src_count(src, "jp_kill_allowed_with_state") >= 4);
        CHECK(src_count(src, "BAND_FREEZER") >= 2);
        CHECK(define_value_is(src, "PULSE_DEADLINE_BG_SEC", "25"));
        CHECK(define_value_is(src, "PULSE_GUARD_PCT", "95"));
        CHECK(define_value_is(src, "BAND_FREEZER", "75"));

        printf("[static] A1/A2/A5 + A6①②③ + A19-e/f + A3(30) + BL-021 + A14/A20 OK\n");
    }

    printf("ALL v0.8.9 SAFETY BATCH MODEL TESTS OK\n");
    return 0;
}
