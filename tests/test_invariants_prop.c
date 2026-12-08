/* test_invariants_prop.c — White-box exhaustive invariants + 200,000-trial property tests.
 *
 * Groups:
 *   (a) Exhaustive fp in [1, 16384] (+0): calc_pulse_limit / calc_pulse_limit_stage2 /
 *       calc_hard_guard_limit bounds and <95% highwater guard invariant.
 *   (b) Exhaustive band in [-10, 200] x state in [0, 255] x state_known in {0, 1}:
 *       jp_kill_allowed_with_state fail-closed & BAND_FREEZER exact bitmask semantics.
 *   (c) 100,000 randomized (fp0, fp_final, target) trials: pulse_no_drop_judge().
 *   (d) 50,000 randomized clocks: pulse_circuit_on_gone() / pulse_circuit_skip_reason().
 *   (e) 50,000 randomized states: pulse_next_wait_ms() range [1, default_secs*1000] and
 *       unresponsive gate closure.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
#define main jp_daemon_main
#include "jetpilotd.c"
#undef main
#pragma GCC diagnostic pop

/* ---- Darwin / memorystatus link stubs (mirrors test_v089_build34.c) ---- */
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
    (void)command; (void)pid; (void)flags; (void)buffer; (void)buffersize;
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

/* ---- Deterministic PRNG & check macros ---- */
static uint64_t g_rng_state = 0x9e3779b97f4a7c15ULL;

static uint64_t rng_next(void) {
    uint64_t x = g_rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static uint64_t rng_range(uint64_t lo, uint64_t hi) {
    if (hi <= lo) return lo;
    return lo + (rng_next() % (hi - lo + 1ULL));
}

static int g_fail = 0;
static int g_fail_printed = 0;

#define CHECK_PROP(cond, msg) do { \
    if (!(cond)) { \
        g_fail++; \
        if (g_fail_printed < 20) { \
            printf("FAIL: %s (line %d)\n", (msg), __LINE__); \
            g_fail_printed++; \
        } \
    } \
} while (0)

/* (a) Exhaustive fp in [1, 16384] */
static void prop_a_pulse_limit_exhaustive(void) {
    CHECK_PROP(calc_pulse_limit(0) == 0 && calc_pulse_limit_stage2(0) == 0 &&
               calc_hard_guard_limit(0) == 0, "fp==0 limits are 0");
    uint64_t prev_l1 = 0, prev_l2 = 0, prev_guard = 0;
    uint64_t count = 0;
    for (uint64_t fp = 1; fp <= 16384; fp++) {
        uint64_t l1 = calc_pulse_limit(fp);
        uint64_t l2 = calc_pulse_limit_stage2(fp);
        uint64_t guard = calc_hard_guard_limit(fp);
        CHECK_PROP(fp * 100ULL < (uint64_t)PULSE_GUARD_PCT * l1,
                   "stage1 strictly satisfies fp*100 < PULSE_GUARD_PCT*L1");
        CHECK_PROP(fp * 100ULL < (uint64_t)PULSE_GUARD_PCT * l2,
                   "stage2 strictly satisfies fp*100 < PULSE_GUARD_PCT*L2");
        CHECK_PROP(l2 <= l1, "stage2 L2 <= stage1 L1");
        CHECK_PROP(l2 >= guard, "stage2 L2 >= calc_hard_guard_limit(fp)");
        CHECK_PROP(l1 >= prev_l1 && l2 >= prev_l2 && guard >= prev_guard,
                   "limits are monotonically non-decreasing");
        prev_l1 = l1;
        prev_l2 = l2;
        prev_guard = guard;
        count++;
    }
    printf("[a] exhaustive fp in [1, 16384] (%llu checks) OK\n", (unsigned long long)count);
}

/* (b) Exhaustive band in [-10, 200] x state in [0, 255] x state_known in {0, 1} */
static void prop_b_kill_allowed_exhaustive(void) {
    uint64_t count = 0;
    for (int32_t band = -10; band <= 200; band++) {
        for (uint32_t state = 0; state <= 255; state++) {
            for (int known = 0; known <= 1; known++) {
                int allowed = jp_kill_allowed_with_state(band, state, known, "com.prop.test", 1234);
                if (band >= BAND_PROTECT_DEFAULT) {
                    CHECK_PROP(allowed == 0, "band >= BAND_PROTECT_DEFAULT always returns 0");
                } else if (band < BAND_IDLE) {
                    CHECK_PROP(allowed == 0, "band < BAND_IDLE always returns 0");
                } else if (band <= BAND_BACKGROUND) {
                    CHECK_PROP(allowed == 1, "BAND_IDLE <= band <= BAND_BACKGROUND always returns 1");
                } else if (band == BAND_FREEZER) {
                    int expected = (known != 0) && ((state & 0x3U) == 0x3U) && ((state & 0xC0U) == 0U);
                    CHECK_PROP(allowed == expected,
                               "BAND_FREEZER strictly equals state_known && (state&0x3)==0x3 && !(state&0xC0)");
                } else {
                    CHECK_PROP(allowed == 0, "other bands strictly return 0 (fail-closed)");
                }
                count++;
            }
        }
    }
    printf("[b] exhaustive band[-10..200] x state[0..255] x known[0..1] (%llu cases) OK\n",
           (unsigned long long)count);
}

/* (c) 100,000 randomized trials: pulse_no_drop_judge() */
static void prop_c_no_drop_judge_random(void) {
    const int N = 100000;
    for (int i = 0; i < N; i++) {
        uint64_t target = rng_range(0, 4096);
        uint64_t fp0;
        uint64_t fp_final;
        int mode = i % 8;
        if (mode == 0) {
            /* Near-target boundary: around ceil/floor(target * 1.1) */
            uint64_t base = (target * 11ULL) / 10ULL;
            uint64_t delta = rng_range(0, 4);
            fp0 = (base + delta >= 2ULL) ? (base + delta - 2ULL) : 0ULL;
        } else {
            fp0 = rng_range(0, 16384);
        }
        if (mode == 1 && fp0 >= 10) {
            /* 5MB drop boundary */
            fp_final = fp0 - rng_range(0, 10);
        } else {
            fp_final = rng_range(0, 16384);
        }

        pulse_drop_judge_t got = pulse_no_drop_judge(fp0, fp_final, target);
        pulse_drop_judge_t expected;
        if (fp0 * 10ULL <= target * 11ULL) {
            expected = PD_NEAR_TARGET;
        } else if (fp_final + 5ULL >= fp0) {
            expected = PD_NO_DROP;
        } else {
            expected = PD_VALID_DROP;
        }
        CHECK_PROP(got == expected, "pulse_no_drop_judge matches exact specification");

        /* Monotonicity properties */
        if (got == PD_NO_DROP) {
            CHECK_PROP(pulse_no_drop_judge(fp0, fp_final + 1ULL, target) == PD_NO_DROP,
                       "higher fp_final preserves PD_NO_DROP");
        }
        if (got == PD_NEAR_TARGET) {
            CHECK_PROP(pulse_no_drop_judge(fp0, fp_final, target + 100ULL) == PD_NEAR_TARGET,
                       "higher target preserves PD_NEAR_TARGET");
        }
        if (got == PD_VALID_DROP && fp_final > 0) {
            CHECK_PROP(pulse_no_drop_judge(fp0, fp_final - 1ULL, target) == PD_VALID_DROP,
                       "lower fp_final preserves PD_VALID_DROP");
        }
    }
    printf("[c] %d randomized pulse_no_drop_judge trials OK\n", N);
}

/* (d) 50,000 randomized clocks: pulse_circuit_on_gone() & pulse_circuit_skip_reason() */
static void prop_d_circuit_clocks_random(void) {
    const int N = 50000;
    for (int i = 0; i < N; i++) {
        pulse_app_state_t st;
        memset(&st, 0, sizeof(st));

        time_t w0 = (time_t)rng_range(1704067200ULL, 2051222400ULL);
        /* Hit local day boundaries (23:59:58, 23:59:59, 00:00:00) regularly */
        if ((i % 25) == 0) {
            struct tm tm_b;
            localtime_r(&w0, &tm_b);
            tm_b.tm_hour = 23;
            tm_b.tm_min = 59;
            tm_b.tm_sec = 57 + (i % 3);
            tm_b.tm_isdst = -1;
            time_t tweaked = mktime(&tm_b);
            if (tweaked != (time_t)-1) w0 = tweaked;
        }
        time_t m0 = (time_t)rng_range(1000ULL, 1000000000ULL);

        CHECK_PROP(pulse_circuit_skip_reason(&st, w0, m0) == NULL,
                   "fresh state has NULL circuit skip reason");

        const char *r1 = pulse_circuit_on_gone(&st, w0, m0);
        CHECK_PROP(r1 != NULL && strcmp(r1, DSK_CIRCUIT_COOLDOWN) == 0,
                   "first GONE enters DSK_CIRCUIT_COOLDOWN");
        CHECK_PROP(st.circuit_level == CIRCUIT_COOLDOWN && st.cooldowns_today == 1,
                   "first GONE sets CIRCUIT_COOLDOWN and cooldowns_today=1");
        CHECK_PROP(st.tripped_until == w0 + PULSE_CIRCUIT_COOLDOWN_SEC &&
                   st.tripped_until_mono == m0 + PULSE_CIRCUIT_COOLDOWN_SEC,
                   "first GONE sets wall & mono 2h deadlines");

        /* Within 2h cooldown on either wall or mono: remains active & repeated GONE does NOT escalate */
        time_t dw_in = (time_t)rng_range(0ULL, (uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC - 1ULL);
        time_t dm_in = (i & 1)
            ? (time_t)rng_range(0ULL, (uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC - 1ULL)
            : (time_t)rng_range((uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC, (uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC + 5000ULL);
        const char *sr_in = pulse_circuit_skip_reason(&st, w0 + dw_in, m0 + dm_in);
        CHECK_PROP(sr_in != NULL && strcmp(sr_in, DSK_CIRCUIT_COOLDOWN) == 0,
                   "cooldown active while wall or mono deadline not reached");
        const char *r_repeat = pulse_circuit_on_gone(&st, w0 + dw_in, m0 + dm_in);
        CHECK_PROP(r_repeat != NULL && strcmp(r_repeat, DSK_CIRCUIT_COOLDOWN) == 0 &&
                   st.circuit_level == CIRCUIT_COOLDOWN && st.cooldowns_today == 1,
                   "repeated GONE during active cooldown does not escalate or double-count");

        /* Past 2h cooldown on BOTH clocks (including exact boundary +7200) */
        time_t dw_exp = (i % 8 == 0)
            ? (time_t)PULSE_CIRCUIT_COOLDOWN_SEC
            : (time_t)rng_range((uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC, (uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC + 86400ULL);
        time_t dm_exp = (i % 8 == 1)
            ? (time_t)PULSE_CIRCUIT_COOLDOWN_SEC
            : (time_t)rng_range((uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC, (uint64_t)PULSE_CIRCUIT_COOLDOWN_SEC + 86400ULL);
        time_t w1 = w0 + dw_exp;
        time_t m1 = m0 + dm_exp;
        CHECK_PROP(pulse_circuit_skip_reason(&st, w1, m1) == NULL,
                   "first-round 2h cooldown expires once both clocks pass deadline");

        /* Second GONE after 2h cooldown expires -> escalates to CIRCUIT_ESCALATED */
        const char *r2 = pulse_circuit_on_gone(&st, w1, m1);
        CHECK_PROP(r2 != NULL && strcmp(r2, DSK_CIRCUIT_ESCALATED) == 0 &&
                   st.circuit_level == CIRCUIT_ESCALATED && st.tripped_until_mono == 0 &&
                   st.tripped_until > w1,
                   "post-cooldown GONE escalates to EOD with mono=0");

        time_t any_m = (time_t)rng_range(1ULL, 2000000000ULL);
        const char *sr_esc = pulse_circuit_skip_reason(&st, w1, any_m);
        CHECK_PROP(sr_esc != NULL && strcmp(sr_esc, DSK_CIRCUIT_ESCALATED) == 0,
                   "escalated circuit active before EOD regardless of mono clock");

        /* Exact next local calendar day 00:00:00 (must expire even for 23:59:59 edge) */
        struct tm tm_next;
        localtime_r(&w1, &tm_next);
        tm_next.tm_mday += 1;
        tm_next.tm_hour = 0;
        tm_next.tm_min = 0;
        tm_next.tm_sec = 0;
        tm_next.tm_isdst = -1;
        time_t w_next = mktime(&tm_next);
        CHECK_PROP(st.tripped_until <= w_next,
                   "escalated tripped_until does not overshoot next local midnight");
        CHECK_PROP(pulse_circuit_skip_reason(&st, w_next, any_m) == NULL,
                   "escalated circuit expires across day boundary regardless of mono clock");

        /* New-day hook resets escalated state and cooldowns_today */
        pulse_circuit_on_new_day(&st);
        CHECK_PROP(st.circuit_level == CIRCUIT_NONE && st.tripped_until == 0 &&
                   st.tripped_until_mono == 0 && st.cooldowns_today == 0,
                   "pulse_circuit_on_new_day resets escalated state and cooldowns_today");
    }
    printf("[d] %d randomized pulse_circuit clock trials OK\n", N);
}

/* (e) 50,000 randomized states: pulse_next_wait_ms() */
static void prop_e_next_wait_ms_random(void) {
    const int N = 50000;
    time_t base_wall = time(NULL);
    char today_str[16] = {0};
    struct tm tm_now;
    localtime_r(&base_wall, &tm_now);
    strftime(today_str, sizeof(today_str), "%Y-%m-%d", &tm_now);

    for (int i = 0; i < N; i++) {
        g_pulse_cfg_file_absent = (i % 25 == 0) ? 1 : 0;
        int nrules = (i % 20 == 0) ? 0 : (int)rng_range(1, 4);
        g_npulse_rules = nrules;
        g_npulse_app_states = nrules;
        memset(g_pulse_rules, 0, sizeof(g_pulse_rules));
        memset(g_pulse_app_states, 0, sizeof(g_pulse_app_states));

        int default_secs = (int)rng_range(1, 180);
        time_t now_mono = (time_t)rng_range(100000ULL, 10000000ULL);
        int force_all_unresp = (nrules > 0 && !g_pulse_cfg_file_absent && (i % 3 == 0));

        if (force_all_unresp) {
            snprintf(g_pulse_global_today_date, sizeof(g_pulse_global_today_date), "%s", today_str);
            g_pulse_global_today_count = 0;
            g_pulse_ctrl_global_today_count = 0;
        } else {
            if (rng_range(0, 3) == 0) {
                snprintf(g_pulse_global_today_date, sizeof(g_pulse_global_today_date), "2000-01-01");
            } else {
                snprintf(g_pulse_global_today_date, sizeof(g_pulse_global_today_date), "%s", today_str);
            }
            g_pulse_global_today_count = (int)rng_range(0, PULSE_GLOBAL_DAYMAX + 5);
            g_pulse_ctrl_global_today_count = (int)rng_range(0, PULSE_CTRL_GLOBAL_DAYMAX + 3);
        }

        for (int r = 0; r < nrules; r++) {
            pulse_rule_t *rule = &g_pulse_rules[r];
            pulse_app_state_t *st = &g_pulse_app_states[r];
            snprintf(rule->bid, sizeof(rule->bid), "com.prop.app%d", r);
            snprintf(st->bid, sizeof(st->bid), "com.prop.app%d", r);

            rule->enabled = force_all_unresp ? 1 : (int)rng_range(0, 1);
            rule->target_mb = (int32_t)rng_range(100, 1500);
            rule->n_min = (int32_t)rng_range(0, 60);
            rule->daymax = (int32_t)rng_range(1, 16);
            rule->delay_s = (int32_t)rng_range(0, 30);

            if (force_all_unresp) {
                st->tracked_pid = 2000 + r;
                snprintf(st->day_date, sizeof(st->day_date), "%s", today_str);
                st->unresponsive = 1;
                st->unresponsive_until = base_wall + 3600 + (time_t)rng_range(0, 86400);
                if ((i + r) & 1) {
                    /* Active in_bg within 25s deadline */
                    st->in_bg = 1;
                    st->bg_start_mono = now_mono - (time_t)rng_range(0, 20);
                    st->last_fg_seen_mono = st->bg_start_mono;
                    st->first_bg_seen_mono = st->bg_start_mono;
                } else {
                    /* Active APPMON pending */
                    st->in_bg = 0;
                    st->appmon_bg_pending_mono = now_mono - (time_t)rng_range(0, 2);
                }
            } else {
                st->tracked_pid = (rng_range(0, 4) == 0) ? 0 : (pid_t)(2000 + r);
                st->in_bg = (int)rng_range(0, 1);
                if (rng_range(0, 5) == 0) {
                    st->bg_start_mono = now_mono + (time_t)rng_range(1, 10); /* negative elapsed edge */
                } else {
                    st->bg_start_mono = now_mono - (time_t)rng_range(0, 60);
                }
                st->last_fg_seen_mono = st->bg_start_mono - (time_t)rng_range(0, 3);
                st->first_bg_seen_mono = st->bg_start_mono;
                st->appmon_bg_pending_mono = rng_range(0, 2) ? (now_mono - (time_t)rng_range(0, 5)) : 0;
                st->pulsed_this_bg = (int)(rng_range(0, 6) == 0);
                st->ctrl_this_bg = (int)(rng_range(0, 6) == 0);
                st->pulse_late_this_bg = (int)(rng_range(0, 6) == 0);
                st->suspended_this_bg = (int)(rng_range(0, 6) == 0);
                st->restore_tripped_today = (int)(rng_range(0, 6) == 0);
                st->day_count = (int)rng_range(0, 18);
                st->ctrl_day_count = (int)rng_range(0, PULSE_CTRL_APP_DAYMAX + 2);
                st->last_pulse_mono = rng_range(0, 1) ? (now_mono - (time_t)rng_range(0, 4000)) : 0;
                if (rng_range(0, 4) == 0) {
                    snprintf(st->day_date, sizeof(st->day_date), "2000-01-01");
                } else {
                    snprintf(st->day_date, sizeof(st->day_date), "%s", today_str);
                }
                if (rng_range(0, 3) == 0) {
                    st->unresponsive = 1;
                    st->unresponsive_until = (rng_range(0, 1) == 0)
                        ? (base_wall + 3600 + (time_t)rng_range(0, 36000))
                        : (base_wall - 60);
                }
                int c = (int)rng_range(0, 3);
                if (c == 1) {
                    st->circuit_level = CIRCUIT_COOLDOWN;
                    st->tripped_until = base_wall + 1000;
                    st->tripped_until_mono = now_mono + 1000;
                } else if (c == 2) {
                    st->circuit_level = CIRCUIT_ESCALATED;
                    st->tripped_until = base_wall + 5000;
                }
            }
        }

        int open = -1;
        int wms = pulse_next_wait_ms(now_mono, default_secs, &open, NULL);
        CHECK_PROP(wms >= 1 && wms <= default_secs * 1000,
                   "pulse_next_wait_ms always within [1, default_secs * 1000]");
        CHECK_PROP(open == 0 || open == 1, "gate_open_out is boolean 0 or 1");
        if (open == 0) {
            CHECK_PROP(wms == default_secs * 1000,
                       "closed gate returns exact default_secs * 1000");
        }

        if (force_all_unresp) {
            CHECK_PROP(open == 0 && wms == default_secs * 1000,
                       "active unresponsive forces gate_open_out == 0 and wait == default");
            for (int r = 0; r < nrules; r++) {
                CHECK_PROP(g_pulse_app_states[r].appmon_bg_pending_mono == 0,
                           "active unresponsive clears appmon_bg_pending_mono");
            }
        }
    }
    printf("[e] %d randomized pulse_next_wait_ms trials OK\n", N);
}

int main(void) {
    g_loglevel = JP_LOG_OFF;

    prop_a_pulse_limit_exhaustive();
    prop_b_kill_allowed_exhaustive();
    prop_c_no_drop_judge_random();
    prop_d_circuit_clocks_random();
    prop_e_next_wait_ms_random();

    if (g_fail != 0) {
        printf("FAILED: %d check(s)\n", g_fail);
        return 1;
    }
    printf("ALL INVARIANT PROPERTY TESTS OK\n");
    return 0;
}
