/* tests/test_v088_batch1.c — v0.8.8 第一批可观测性逻辑模型（自包含 + 负向对照）
 *
 * 覆盖：
 *  1) BL-016 over_restart_thr 两处调用点都放行（25s 死线仍拦），原因可见且每 bid 每天一行；
 *  2) BL-015 JETSAM_STATE 独立 40/日预算，PULSE 共享 300/日不被吃满；
 *  3) BL-017 BGK skip=daymax 每 bid 每天一行，status.txt today/last 不被改动；
 *  4) BL-017 FROZEN_OBS 只在 band==75 && state&(0x40|0x80) && fail-closed 时输出，
 *     每 bid 每天一行，且不因断言放行 kill。
 *
 * 说明：自包含逻辑模型（非源码逐字提取）；负向对照用于证明模型能检出修复前缺陷。
 * 真机日志判读仍需验收，不替代源码互审。
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

/* ---------- 公共：每 (bid,tag) 每天一行 ---------- */
#define SLOTS 32
typedef struct { char bid[64]; char tag[24]; int day; } slot_t;
static slot_t g_slots[SLOTS];
static unsigned g_head = 0;

static int once_per_day(const char *bid, const char *tag, int day) {
    if (!bid || !bid[0]) return 0;
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &g_slots[i];
        if (s->bid[0] && strcmp(s->bid, bid) == 0 && strcmp(s->tag, tag) == 0) {
            if (s->day != day) { s->day = day; return 1; }
            return 0;
        }
    }
    slot_t *s = &g_slots[g_head++ % SLOTS];
    snprintf(s->bid, sizeof(s->bid), "%s", bid);
    snprintf(s->tag, sizeof(s->tag), "%s", tag);
    s->day = day;
    return 1;
}
static void slots_reset(void) { memset(g_slots, 0, sizeof(g_slots)); g_head = 0; }

/* ---------- BL-016: 两处调用点 ---------- */
#define DEADLINE 25
/* 修复后：超阈值只记可见、不 return；25s 死线仍拦 */
static int candidate(uint64_t fp, int thr, int elapsed) {
    (void)(fp > (uint64_t)thr);          /* 触发可见 JPLOG 的条件，不拦截 */
    if (elapsed >= DEADLINE) return 0;
    return 1;
}
static int revalidate(uint64_t fp, int thr) {
    (void)(fp > (uint64_t)thr);          /* 第二调用点同改：不再 return 0 */
    return 1;
}
/* 修复前负向对照：两处都拦 */
static int candidate_pre(uint64_t fp, int thr, int elapsed) {
    if (fp > (uint64_t)thr) return 0;
    if (elapsed >= DEADLINE) return 0;
    return 1;
}
static int revalidate_pre(uint64_t fp, int thr) { return !(fp > (uint64_t)thr); }

/* ---------- BL-015: 预算 ---------- */
#define SHARED_CAP 300
#define JETSAM_CAP 40
static int shared_ev, jetsam_ev, budget_drop;
static void emit_shared(void) { if (shared_ev < SHARED_CAP) shared_ev++; else budget_drop++; }
static void emit_jetsam(void) { if (jetsam_ev < JETSAM_CAP) jetsam_ev++; else budget_drop++; }
static void budget_reset(void) { shared_ev = jetsam_ev = budget_drop = 0; }

/* ---------- BL-017: daymax ---------- */
typedef struct {
    int today_count, y, m, d, daymax_logged, last_skip_mono, log_lines;
} bgst_t;
static void bg_date_reset(bgst_t *st, int y, int m, int d) {
    if (st->y != y || st->m != m || st->d != d) {
        st->today_count = 0; st->y = y; st->m = m; st->d = d; st->daymax_logged = 0;
    }
}
static void bg_skip_daymax(bgst_t *st, int now) {
    if (st->daymax_logged) return;
    st->daymax_logged = 1;
    st->last_skip_mono = now;
    st->log_lines++;
}

/* ---------- BL-017: 0x40 观察 ---------- */
#define SUSP 0x1U
#define FROZ 0x2U
#define ASSERTION 0x40U
#define ACTIVE 0x80U
static int frozen_idle(int band, uint32_t state, int known) {
    if (!known || band != 75) return 0;
    return ((state & (SUSP | FROZ)) == (SUSP | FROZ)) &&
           ((state & (ASSERTION | ACTIVE)) == 0);
}
static int observe_assert(int band, uint32_t state, int known) {
    if (!known || band != 75) return 0;
    int ok = ((state & (SUSP | FROZ)) == (SUSP | FROZ)) &&
             ((state & (ASSERTION | ACTIVE)) == 0);
    return !ok && ((state & (ASSERTION | ACTIVE)) != 0);
}

int main(void) {
    printf("=== v0.8.8 batch1 observability model ===\n");

    /* [1] BL-016 两处放行 + 死线不放宽 */
    CHECK(candidate(800, 600, 10) == 1);        /* 超阈值可以 arm */
    CHECK(revalidate(800, 600) == 1);           /* 第二调用点同样放行 */
    CHECK(candidate(800, 600, 26) == 0);        /* 25s 死线仍拦 */
    CHECK(candidate_pre(800, 600, 10) == 0);    /* 负向：修复前拦 */
    CHECK(revalidate_pre(800, 600) == 0);       /* 负向：修复前拦 */
    printf("[1] over_restart_thr: both sites proceed; 25s deadline intact (pre-fix control fails)\n");

    /* [2] 可见性 + 每 bid 每天一行 */
    slots_reset();
    CHECK(once_per_day("com.xin", "over_restart_thr", 20261129) == 1);
    CHECK(once_per_day("com.xin", "over_restart_thr", 20261129) == 0);
    CHECK(once_per_day("com.xin", "over_restart_thr", 20261130) == 1);
    CHECK(once_per_day("com.other", "over_restart_thr", 20261129) == 1);
    CHECK(once_per_day("com.xin", "frozen_assert", 20261129) == 1);
    printf("[2] over_restart_thr visibility: once/bid/day, tag isolated\n");

    /* [3] BL-015 独立预算：850 行 JETSAM 只占 40，PULSE 仍可写 38 行 */
    budget_reset();
    for (int i = 0; i < 850; i++) emit_jetsam();
    CHECK(jetsam_ev == JETSAM_CAP);
    CHECK(shared_ev == 0);
    CHECK(budget_drop == 850 - JETSAM_CAP);
    for (int i = 0; i < 38; i++) emit_shared();
    CHECK(shared_ev == 38);
    budget_reset();                              /* 负向：修复前 JETSAM 走共享额度 */
    for (int i = 0; i < 850; i++) emit_shared();
    CHECK(shared_ev == SHARED_CAP);
    emit_shared();
    CHECK(budget_drop > 0);
    printf("[3] JETSAM independent budget 40/day; PULSE 38 lines readable (pre-fix saturates)\n");

    /* [4] BL-017 daymax：216 轮 -> 1 行；跨日再 1 行；today_count 不变 */
    bgst_t st;
    memset(&st, 0, sizeof(st));
    bg_date_reset(&st, 2026, 11, 28);
    st.today_count = 3;                           /* 模拟 status.txt today=3 */
    for (int round = 0; round < 216; round++) bg_skip_daymax(&st, 1000 + round * 60);
    CHECK(st.log_lines == 1);
    CHECK(st.today_count == 3);
    bg_date_reset(&st, 2026, 11, 29);
    CHECK(st.daymax_logged == 0);
    bg_skip_daymax(&st, 100000);
    CHECK(st.log_lines == 2);
    printf("[4] daymax: 216 rounds -> 1 line/day; status today untouched\n");

    /* [5] 0x40 观察：75/0x46 fail-closed 且可见；0x7/0x3 不可见；不放行 kill */
    CHECK(frozen_idle(75, 0x46U, 1) == 0);       /* 0x46 仍不放行 */
    CHECK(observe_assert(75, 0x46U, 1) == 1);
    CHECK(frozen_idle(75, 0x7U, 1) == 1);
    CHECK(observe_assert(75, 0x7U, 1) == 0);
    CHECK(frozen_idle(75, 0x3U, 1) == 1);
    CHECK(observe_assert(75, 0x3U, 1) == 0);
    CHECK(observe_assert(75, 0x46U, 0) == 0);    /* 无 state 不输出 */
    CHECK(observe_assert(30, 0x46U, 1) == 0);    /* 非 75 不输出 */
    CHECK(observe_assert(75, 0x83U, 1) == 1);    /* 0x80 Active 同样输出 */
    printf("[5] FROZEN_OBS: 75/0x40|0x80 fail-closed visible, kill not released\n");

    printf("ALL v0.8.8 BATCH1 MODEL TESTS OK\n");
    return 0;
}
