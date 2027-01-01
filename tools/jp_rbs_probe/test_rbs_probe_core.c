/*
 * test_rbs_probe_core.c — Linux ASan/UBSan unit tests + static source & plist assertions
 *                         for JetPilot B2 Phase 1 (jp_rbs_probe).
 *
 * Build & run:
 *   gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 \
 *     -Wall -Wextra -Werror -Itools/jp_rbs_probe \
 *     tools/jp_rbs_probe/test_rbs_probe_core.c -o /tmp/jp_test_bin/rbs_probe_core_asan
 *   /tmp/jp_test_bin/rbs_probe_core_asan
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jp_rbs_probe_core.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static char *read_file_text(const char *path1, const char *path2) {
    FILE *fp = fopen(path1, "rb");
    const char *used = path1;
    if (!fp && path2) {
        fp = fopen(path2, "rb");
        used = path2;
    }
    if (!fp) {
        fprintf(stderr, "FAIL: cannot open %s (fallback: %s)\n",
                path1, path2 ? path2 : "none");
        exit(1);
    }
    CHECK(fseek(fp, 0, SEEK_END) == 0);
    long sz = ftell(fp);
    CHECK(sz > 0 && sz < 8 * 1024 * 1024);
    CHECK(fseek(fp, 0, SEEK_SET) == 0);

    char *buf = (char *)malloc((size_t)sz + 1);
    CHECK(buf != NULL);
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (n != (size_t)sz) {
        fprintf(stderr, "FAIL: short read on %s\n", used);
        free(buf);
        exit(1);
    }
    buf[sz] = '\0';
    return buf;
}

/* [P1] User App path whitelist */
static void test_p1_user_app_path(void) {
    /* Valid user app main binaries */
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/11111111-2222-3333-4444-555555555555/WeChat.app/WeChat") == 1);
    CHECK(jp_rbs_is_user_app_path(
        "/private/var/containers/Bundle/Application/AAAA-BBBB/Swiftgram.app/Swiftgram") == 1);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/UUID/A.app/bin") == 1);

    /* System, daemon, extension, traversal, empty, and malformed paths */
    CHECK(jp_rbs_is_user_app_path(NULL) == 0);
    CHECK(jp_rbs_is_user_app_path("") == 0);
    CHECK(jp_rbs_is_user_app_path("/usr/libexec/runningboardd") == 0);
    CHECK(jp_rbs_is_user_app_path("/System/Library/CoreServices/SpringBoard.app/SpringBoard") == 0);
    CHECK(jp_rbs_is_user_app_path("/var/mobile/Library/JetPilot/jetpilotd") == 0);
    CHECK(jp_rbs_is_user_app_path("/Applications/JetPilot.app/JetPilot") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/UUID/WeChat.app/PlugIns/Widget.appex/Widget") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/UUID/WeChat.app/../../usr/libexec/runningboardd") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/../WeChat.app/WeChat") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/UUID/.app/WeChat") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/.app/WeChat") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/UUID/WeChat.app/") == 0);
    CHECK(jp_rbs_is_user_app_path(
        "/var/containers/Bundle/Application/UUID/WeChat/WeChat") == 0);

    printf("[P1] user app path whitelist OK\n");
}

/* [P2] 5-layer safety guard matrix */
static void test_p2_guard_matrix(void) {
    const char *app = "/var/containers/Bundle/Application/UUID/WeChat.app/WeChat";
    const char *sys = "/usr/libexec/runningboardd";

    /* Normal suspended user app passes */
    CHECK(jp_rbs_guard_check(app, 90, JP_RBS_MEMSTAT_SUSPENDED, 1, 1) == JP_RBS_GUARD_OK);
    CHECK(jp_rbs_guard_check(app, 30, JP_RBS_MEMSTAT_SUSPENDED, 0, 1) == JP_RBS_GUARD_OK);
    CHECK(strcmp(jp_rbs_guard_reason(JP_RBS_GUARD_OK), "OK") == 0);

    /* Non-user app refused (1) */
    CHECK(jp_rbs_guard_check(sys, 30, JP_RBS_MEMSTAT_SUSPENDED, 0, 1) == JP_RBS_GUARD_NON_USER_APP);
    CHECK(strcmp(jp_rbs_guard_reason(JP_RBS_GUARD_NON_USER_APP), "REFUSE_NON_USER_APP") == 0);

    /* Foreground band>=100 and illegal band<0 refused (2) */
    CHECK(jp_rbs_guard_check(app, 100, JP_RBS_MEMSTAT_SUSPENDED, 0, 1) == JP_RBS_GUARD_FOREGROUND);
    CHECK(jp_rbs_guard_check(app, 120, JP_RBS_MEMSTAT_SUSPENDED, 0, 0) == JP_RBS_GUARD_FOREGROUND);
    CHECK(jp_rbs_guard_check(app, -1,  JP_RBS_MEMSTAT_SUSPENDED, 0, 0) == JP_RBS_GUARD_FOREGROUND);
    CHECK(strcmp(jp_rbs_guard_reason(JP_RBS_GUARD_FOREGROUND), "REFUSE_FOREGROUND") == 0);

    /* Truly frozen (0x002 without 0x004) hard refused regardless of require_suspended (3) */
    uint32_t frozen_susp = JP_RBS_MEMSTAT_SUSPENDED | JP_RBS_MEMSTAT_FROZEN; /* 0x3 */
    CHECK(frozen_susp == 0x3U);
    CHECK(jp_rbs_is_truly_frozen(0x0U) == 0);
    CHECK(jp_rbs_is_truly_frozen(JP_RBS_MEMSTAT_SUSPENDED) == 0);
    CHECK(jp_rbs_is_truly_frozen(JP_RBS_MEMSTAT_WAS_THAWED) == 0);
    CHECK(jp_rbs_is_truly_frozen(0x3U) == 1);
    CHECK(jp_rbs_guard_check(app, 75, 0x3U, 0, 1) == JP_RBS_GUARD_FROZEN);
    CHECK(jp_rbs_guard_check(app, 75, 0x3U, 0, 0) == JP_RBS_GUARD_FROZEN);
    CHECK(jp_rbs_is_truly_frozen(0x2U) == 1);
    CHECK(jp_rbs_guard_check(app, 90, 0x2U, 1, 0) == JP_RBS_GUARD_FROZEN);
    CHECK(jp_rbs_guard_check(app, 90, 0x2U, 1, 1) == JP_RBS_GUARD_FROZEN);
    CHECK(strcmp(jp_rbs_guard_reason(JP_RBS_GUARD_FROZEN), "REFUSE_FROZEN") == 0);

    /* Sticky FROZEN (0x002) with WAS_THAWED (0x004) is thawed in RAM, NOT truly frozen */
    uint32_t thawed_susp = JP_RBS_MEMSTAT_SUSPENDED | JP_RBS_MEMSTAT_FROZEN | JP_RBS_MEMSTAT_WAS_THAWED; /* 0x7 */
    CHECK(thawed_susp == 0x7U);
    CHECK(jp_rbs_is_truly_frozen(0x7U) == 0);
    CHECK(jp_rbs_guard_check(app, 75, 0x7U, 1, 1) == JP_RBS_GUARD_OK);

    uint32_t thawed_assert = JP_RBS_MEMSTAT_FROZEN | JP_RBS_MEMSTAT_WAS_THAWED | JP_RBS_MEMSTAT_ASSERTION; /* 0x46 */
    CHECK(thawed_assert == 0x46U);
    CHECK(jp_rbs_is_truly_frozen(0x46U) == 0);
    CHECK(jp_rbs_guard_check(app, 90, 0x46U, 1, 1) == JP_RBS_GUARD_NOT_SUSPENDED);
    CHECK(jp_rbs_guard_check(app, 90, 0x46U, 1, 0) == JP_RBS_GUARD_OK);

    /* Critical memory pressure refused (4) */
    CHECK(jp_rbs_guard_check(app, 90, JP_RBS_MEMSTAT_SUSPENDED, 2, 1) == JP_RBS_GUARD_PRESSURE_CRIT);
    CHECK(jp_rbs_guard_check(app, 90, JP_RBS_MEMSTAT_SUSPENDED, 3, 0) == JP_RBS_GUARD_PRESSURE_CRIT);
    CHECK(strcmp(jp_rbs_guard_reason(JP_RBS_GUARD_PRESSURE_CRIT), "REFUSE_PRESSURE_CRITICAL") == 0);

    /* Not suspended: refused when require_suspended=1 (5), allowed when 0 */
    CHECK(jp_rbs_guard_check(app, 90, JP_RBS_MEMSTAT_ASSERTION, 1, 1) == JP_RBS_GUARD_NOT_SUSPENDED);
    CHECK(jp_rbs_guard_check(app, 90, JP_RBS_MEMSTAT_ASSERTION, 1, 0) == JP_RBS_GUARD_OK);
    CHECK(strcmp(jp_rbs_guard_reason(JP_RBS_GUARD_NOT_SUSPENDED), "REFUSE_NOT_SUSPENDED") == 0);

    /* State flag formatter */
    char fbuf[64];
    jp_rbs_fmt_state_flags(JP_RBS_MEMSTAT_SUSPENDED | JP_RBS_MEMSTAT_ACTIVE, fbuf, sizeof(fbuf));
    CHECK(strcmp(fbuf, "S=1 F=0 T=0 A=0 ACT=1 (0x81)") == 0);
    jp_rbs_fmt_state_flags(0x7U, fbuf, sizeof(fbuf));
    CHECK(strcmp(fbuf, "S=1 F=1 T=1 A=0 ACT=0 (0x7)") == 0);

    printf("[P2] 5-layer safety guard matrix OK\n");
}

/* [P3] Pulse limit formula & 95% non-fatal guard */
static void test_p3_pulse_limit_and_readback(void) {
    CHECK(jp_rbs_calc_pulse_limit(300ULL) == 353ULL);
    CHECK(300ULL * 100ULL < (uint64_t)JP_RBS_PULSE_GUARD_PCT * 353ULL);

    jp_rbs_memlimit_props_t orig = {
        .memlimit_active        = 2098,
        .memlimit_active_attr   = JP_RBS_MEMLIMIT_ATTR_FATAL,
        .memlimit_inactive      = 2098,
        .memlimit_inactive_attr = JP_RBS_MEMLIMIT_ATTR_FATAL
    };
    jp_rbs_memlimit_props_t out;
    uint64_t L = 0;

    /* INACTIVE clears FATAL on inactive only, keeps active untouched */
    CHECK(jp_rbs_plan_memlimit(&orig, 300ULL, JP_RBS_PULSE_INACTIVE, &out, &L) == 0);
    CHECK(L == 353ULL);
    CHECK(out.memlimit_inactive == 353);
    CHECK((out.memlimit_inactive_attr & JP_RBS_MEMLIMIT_ATTR_FATAL) == 0U);
    CHECK(out.memlimit_active == orig.memlimit_active);
    CHECK(out.memlimit_active_attr == orig.memlimit_active_attr);
    CHECK(jp_rbs_verify_memlimit_readback(&out, &out, JP_RBS_PULSE_INACTIVE) == 1);

    /* Readback rejects leftover FATAL or unintended active modification */
    jp_rbs_memlimit_props_t bad = out;
    bad.memlimit_inactive_attr |= JP_RBS_MEMLIMIT_ATTR_FATAL;
    CHECK(jp_rbs_verify_memlimit_readback(&out, &bad, JP_RBS_PULSE_INACTIVE) == 0);
    bad = out;
    bad.memlimit_active = 1000;
    CHECK(jp_rbs_verify_memlimit_readback(&out, &bad, JP_RBS_PULSE_INACTIVE) == 0);

    /* ACTIVE_SOFT clears FATAL on active only, keeps inactive untouched */
    CHECK(jp_rbs_plan_memlimit(&orig, 300ULL, JP_RBS_PULSE_ACTIVE_SOFT, &out, &L) == 0);
    CHECK(L == 353ULL);
    CHECK(out.memlimit_active == 353);
    CHECK((out.memlimit_active_attr & JP_RBS_MEMLIMIT_ATTR_FATAL) == 0U);
    CHECK(out.memlimit_inactive == orig.memlimit_inactive);
    CHECK(out.memlimit_inactive_attr == orig.memlimit_inactive_attr);
    CHECK(jp_rbs_verify_memlimit_readback(&out, &out, JP_RBS_PULSE_ACTIVE_SOFT) == 1);

    bad = out;
    bad.memlimit_active_attr |= JP_RBS_MEMLIMIT_ATTR_FATAL;
    CHECK(jp_rbs_verify_memlimit_readback(&out, &bad, JP_RBS_PULSE_ACTIVE_SOFT) == 0);
    bad = out;
    bad.memlimit_inactive = 500;
    CHECK(jp_rbs_verify_memlimit_readback(&out, &bad, JP_RBS_PULSE_ACTIVE_SOFT) == 0);

    /* Reject fp < 50MB */
    CHECK(jp_rbs_plan_memlimit(&orig, 49ULL, JP_RBS_PULSE_INACTIVE, &out, &L) == -1);
    CHECK(jp_rbs_plan_memlimit(&orig, 0ULL,  JP_RBS_PULSE_INACTIVE, &out, &L) == -1);

    /* Reject when orig_active is too close to fp causing fp*100 >= 95*L */
    jp_rbs_memlimit_props_t tight = orig;
    tight.memlimit_active = 310; /* 300*100 = 30000 >= 95*310 = 29450 */
    CHECK(jp_rbs_plan_memlimit(&tight, 300ULL, JP_RBS_PULSE_INACTIVE, &out, &L) == -1);

    /* Cap to orig_active when orig_active still satisfies <95% guard (300*100 < 95*320=30400) */
    tight.memlimit_active = 320;
    CHECK(jp_rbs_plan_memlimit(&tight, 300ULL, JP_RBS_PULSE_INACTIVE, &out, &L) == 0);
    CHECK(L == 320ULL);
    CHECK(out.memlimit_inactive == 320);

    /* Property sweep across 50..2000 MB */
    for (uint64_t fp = 50ULL; fp <= 2000ULL; fp++) {
        jp_rbs_memlimit_props_t wide = { 4096, 1U, 4096, 1U };
        CHECK(jp_rbs_plan_memlimit(&wide, fp, JP_RBS_PULSE_INACTIVE, &out, &L) == 0);
        CHECK(fp * 100ULL < (uint64_t)JP_RBS_PULSE_GUARD_PCT * L);
        CHECK((out.memlimit_inactive_attr & JP_RBS_MEMLIMIT_ATTR_FATAL) == 0U);
    }

    printf("[P3] pulse limit formula & 95%% non-fatal guard OK\n");
}

/* [P4] CLI parse matrix */
static void test_p4_cli_parse_matrix(void) {
    jp_rbs_opts_t opts;
    char err[256];

    /* Valid cases */
    {
        const char *av[] = { "jp_rbs_probe", "--list" };
        CHECK(jp_rbs_parse_args(2, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.list_apps == 1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--help" };
        CHECK(jp_rbs_parse_args(2, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.show_help == 1);
    }
    {
        const char *av[] = {
            "jp_rbs_probe", "--pid", "1234", "--mode", "primitive",
            "--role", "4", "--duration", "15", "--post", "15",
            "--pulse", "inactive", "--target-mb", "220", "--allow-running"
        };
        CHECK(jp_rbs_parse_args(16, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.has_pid == 1 && opts.pid == 1234);
        CHECK(opts.mode == JP_RBS_MODE_PRIMITIVE);
        CHECK(opts.has_role == 1 && opts.role == 4);
        CHECK(opts.duration_sec == 15 && opts.post_sec == 15);
        CHECK(opts.pulse_kind == JP_RBS_PULSE_INACTIVE && opts.target_mb == 220);
        CHECK(opts.allow_running == 1);
    }
    {
        const char *av[] = {
            "jp_rbs_probe", "--app=Swiftgram", "--mode=domain",
            "--domain=com.apple.common", "--name=FinishTaskInterruptable",
            "--duration=1", "--post=0", "--pulse=active-soft"
        };
        CHECK(jp_rbs_parse_args(8, av, &opts, err, sizeof(err)) == 0);
        CHECK(strcmp(opts.app_query, "Swiftgram") == 0);
        CHECK(opts.mode == JP_RBS_MODE_DOMAIN);
        CHECK(opts.duration_sec == 1 && opts.post_sec == 0);
        CHECK(opts.pulse_kind == JP_RBS_PULSE_ACTIVE_SOFT);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--app", "WeChat", "--mode", "inspect" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.mode == JP_RBS_MODE_INSPECT);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "42", "--mode", "legacy" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.mode == JP_RBS_MODE_LEGACY);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "42", "--mode", "auto", "--pulse", "none", "--role", "0" };
        CHECK(jp_rbs_parse_args(9, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.mode == JP_RBS_MODE_AUTO && opts.pulse_kind == JP_RBS_PULSE_NONE);
        CHECK(opts.has_role == 1 && opts.role == 0);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "42", "--role", "255" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.has_role == 1 && opts.role == 255);
        CHECK(strcmp(opts.domain, "com.apple.frontboard") == 0);
        CHECK(strcmp(opts.name, "Bootstrap-Background") == 0);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--app", "Swiftgram" };
        CHECK(jp_rbs_parse_args(3, av, &opts, err, sizeof(err)) == 0);
        CHECK(opts.mode == JP_RBS_MODE_AUTO);
        CHECK(strcmp(opts.domain, "com.apple.frontboard") == 0);
        CHECK(strcmp(opts.name, "Bootstrap-Background") == 0);
    }

    /* Invalid / rejected cases */
    {
        const char *av[] = { "jp_rbs_probe" };
        CHECK(jp_rbs_parse_args(1, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--duration", "0" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--duration", "16" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--duration", "99" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--post", "16" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--role", "256" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--mode", "foo" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--pulse", "fatal" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--unknown-flag" };
        CHECK(jp_rbs_parse_args(4, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--app", "WeChat" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--mode", "inspect", "--pulse", "inactive" };
        CHECK(jp_rbs_parse_args(7, av, &opts, err, sizeof(err)) == -1);
    }
    {
        const char *av[] = { "jp_rbs_probe", "--pid", "10", "--target-mb", "200" };
        CHECK(jp_rbs_parse_args(5, av, &opts, err, sizeof(err)) == -1);
    }

    printf("[P4] CLI parse matrix OK\n");
}

/* [P5] Static source, plist, and workflow mechanical assertions */
static void test_p5_static_assertions(void) {
    char *probe_m = read_file_text("tools/jp_rbs_probe/jp_rbs_probe.m", "jp_rbs_probe.m");
    char *pl_full = read_file_text("tools/jp_rbs_probe/entitlements-probe.plist", "entitlements-probe.plist");
    char *pl_min  = read_file_text("tools/jp_rbs_probe/entitlements-probe-min.plist", "entitlements-probe-min.plist");
    char *wf_yml  = read_file_text(".github/workflows/build-b2-probe.yml", "../../.github/workflows/build-b2-probe.yml");

    /* Forbidden tokens in jp_rbs_probe.m */
    const char *forbidden_m[] = {
        "terminateAfterInterval",
        "pid_resume",
        "pid_suspend",
        "system(",
        "popen(",
        "MEMORYSTATUS_CMD_GET_JETSAM_SNAPSHOT",
        "MEMORYSTATUS_CMD_SET_PRIORITY_PROPERTIES",
        "[RBSAssertion",
        "setInvalidationHandler:"
    };
    for (size_t i = 0; i < sizeof(forbidden_m) / sizeof(forbidden_m[0]); i++) {
        if (strstr(probe_m, forbidden_m[i]) != NULL) {
            fprintf(stderr, "FAIL: forbidden token '%s' found in jp_rbs_probe.m\n", forbidden_m[i]);
            exit(1);
        }
    }

    /* Required tokens in jp_rbs_probe.m */
    const char *required_m[] = {
        "invalidateAfterInterval:",
        "dlopen(",
        "RunningBoardServices.framework/RunningBoardServices",
        "MEMORYSTATUS_CMD_GET_PRIORITY_LIST",
        "JP_RBS_MEMSTAT_FROZEN",
        "jp_rbs_is_truly_frozen(",
        "ABORT_FOREGROUND",
        "MEMLIMIT_RESTORE",
        "invalidateSyncWithError:",
        "addObserver:",
        "didInvalidateWithError:",
        "T_WAKE_RBS",
        "@[primaryAttr]"
    };
    for (size_t i = 0; i < sizeof(required_m) / sizeof(required_m[0]); i++) {
        if (strstr(probe_m, required_m[i]) == NULL) {
            fprintf(stderr, "FAIL: required token '%s' missing from jp_rbs_probe.m\n", required_m[i]);
            exit(1);
        }
    }

    /* Entitlement plists: zero get-task-allow; min matches workflow baseline */
    CHECK(strstr(pl_full, "get-task-allow") == NULL);
    CHECK(strstr(pl_min,  "get-task-allow") == NULL);
    CHECK(strstr(pl_full, "com.apple.runningboard.primitiveattribute") != NULL);
    CHECK(strstr(pl_min,  "com.apple.runningboard.primitiveattribute") != NULL);
    CHECK(strstr(pl_full, "com.apple.runningboard.assertions.frontboard") != NULL);
    CHECK(strstr(pl_full, "com.apple.multitasking.systemappassertions") != NULL);
    CHECK(strstr(pl_min,  "com.apple.runningboard.assertions.frontboard") == NULL);
    CHECK(strstr(pl_min,  "com.apple.multitasking.systemappassertions") == NULL);

    /* Workflow isolation assertions */
    CHECK(strstr(wf_yml, "workflow_dispatch:") != NULL);
    CHECK(strstr(wf_yml, "review/b2-probe**") != NULL);
    CHECK(strstr(wf_yml, "tools/jp_rbs_probe/**") != NULL);
    CHECK(strstr(wf_yml, ".github/workflows/build-b2-probe.yml") != NULL);
    CHECK(strstr(wf_yml, "jp-rbs-probe-arm64") != NULL);
    CHECK(strstr(wf_yml, "dist/jp-rbs-probe-arm64/README.md") != NULL);

    free(probe_m);
    free(pl_full);
    free(pl_min);
    free(wf_yml);

    printf("[P5] static source, plist & workflow assertions OK\n");
}

int main(void) {
    test_p1_user_app_path();
    test_p2_guard_matrix();
    test_p3_pulse_limit_and_readback();
    test_p4_cli_parse_matrix();
    test_p5_static_assertions();
    printf("ALL JP_RBS_PROBE_CORE TESTS PASSED\n");
    return 0;
}
