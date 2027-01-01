/*
 * jp_rbs_probe_core.h — Pure C11 static inline safety guards, pulse limit math,
 *                       CLI parser, and state formatting for jp_rbs_probe.
 *
 * Zero Foundation / Apple SDK dependency so it compiles & runs under Linux
 * GCC/Clang ASan/UBSan and iOS arm64 Clang identically.
 */
#ifndef JP_RBS_PROBE_CORE_H
#define JP_RBS_PROBE_CORE_H

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Kernel constants (byte-identical to src/jetpilotd.c) ---- */
#define JP_RBS_BAND_FOREGROUND      100

#define JP_RBS_MEMSTAT_SUSPENDED    0x001U
#define JP_RBS_MEMSTAT_FROZEN       0x002U
#define JP_RBS_MEMSTAT_WAS_THAWED   0x004U
#define JP_RBS_MEMSTAT_ASSERTION    0x040U
#define JP_RBS_MEMSTAT_ACTIVE       0x080U

#define JP_RBS_MEMLIMIT_ATTR_FATAL  0x1U

#define JP_RBS_MIN_DURATION_SEC     1
#define JP_RBS_DEFAULT_DURATION_SEC 8
#define JP_RBS_MAX_DURATION_SEC     15
#define JP_RBS_DEFAULT_POST_SEC     5
#define JP_RBS_MAX_POST_SEC         15

#define JP_RBS_PULSE_GUARD_PCT      95
#define JP_RBS_PULSE_MIN_FP_MB      50
#define JP_RBS_TARGET_MIN_MB        50
#define JP_RBS_TARGET_MAX_MB        2000

/* 16-byte XNU memorystatus_memlimit_properties layout */
typedef struct jp_rbs_memlimit_props {
    int32_t  memlimit_active;
    uint32_t memlimit_active_attr;
    int32_t  memlimit_inactive;
    uint32_t memlimit_inactive_attr;
} jp_rbs_memlimit_props_t;

_Static_assert(sizeof(jp_rbs_memlimit_props_t) == 16,
               "jp_rbs_memlimit_props_t must be exactly 16 bytes");

/* ---- Enums ---- */
typedef enum {
    JP_RBS_GUARD_OK            = 0,
    JP_RBS_GUARD_NON_USER_APP  = 1,
    JP_RBS_GUARD_FOREGROUND    = 2,
    JP_RBS_GUARD_FROZEN        = 3,
    JP_RBS_GUARD_PRESSURE_CRIT = 4,
    JP_RBS_GUARD_NOT_SUSPENDED = 5
} jp_rbs_guard_rc_t;

typedef enum {
    JP_RBS_MODE_AUTO      = 0,
    JP_RBS_MODE_INSPECT   = 1,
    JP_RBS_MODE_PRIMITIVE = 2,
    JP_RBS_MODE_DOMAIN    = 3,
    JP_RBS_MODE_LEGACY    = 4
} jp_rbs_mode_t;

typedef enum {
    JP_RBS_PULSE_NONE        = 0,
    JP_RBS_PULSE_INACTIVE    = 1,
    JP_RBS_PULSE_ACTIVE_SOFT = 2
} jp_rbs_pulse_kind_t;

typedef struct {
    int                 show_help;
    int                 list_apps;
    int                 has_pid;
    int32_t             pid;
    char                app_query[256];
    jp_rbs_mode_t       mode;
    int                 has_role;
    uint8_t             role;
    char                domain[128];
    char                name[128];
    int                 duration_sec;
    int                 post_sec;
    jp_rbs_pulse_kind_t pulse_kind;
    int                 target_mb;
    int                 allow_running;
} jp_rbs_opts_t;

/* ---- String helpers ---- */
static inline const char *jp_rbs_mode_str(jp_rbs_mode_t mode) {
    switch (mode) {
        case JP_RBS_MODE_AUTO:      return "auto";
        case JP_RBS_MODE_INSPECT:   return "inspect";
        case JP_RBS_MODE_PRIMITIVE: return "primitive";
        case JP_RBS_MODE_DOMAIN:    return "domain";
        case JP_RBS_MODE_LEGACY:    return "legacy";
        default:                    return "unknown";
    }
}

static inline const char *jp_rbs_pulse_str(jp_rbs_pulse_kind_t kind) {
    switch (kind) {
        case JP_RBS_PULSE_NONE:        return "none";
        case JP_RBS_PULSE_INACTIVE:    return "inactive";
        case JP_RBS_PULSE_ACTIVE_SOFT: return "active-soft";
        default:                       return "unknown";
    }
}

static inline const char *jp_rbs_guard_reason(jp_rbs_guard_rc_t rc) {
    switch (rc) {
        case JP_RBS_GUARD_OK:            return "OK";
        case JP_RBS_GUARD_NON_USER_APP:  return "REFUSE_NON_USER_APP";
        case JP_RBS_GUARD_FOREGROUND:    return "REFUSE_FOREGROUND";
        case JP_RBS_GUARD_FROZEN:        return "REFUSE_FROZEN";
        case JP_RBS_GUARD_PRESSURE_CRIT: return "REFUSE_PRESSURE_CRITICAL";
        case JP_RBS_GUARD_NOT_SUSPENDED: return "REFUSE_NOT_SUSPENDED";
        default:                         return "REFUSE_UNKNOWN";
    }
}

/* ---- User App path whitelist ----
 * Accepts only main binaries directly inside a *.app bundle under
 * /var/containers/Bundle/Application/ or /private/var/containers/Bundle/Application/,
 * rejecting empty strings, path traversal (".."), non-.app parent dirs (e.g. .appex),
 * and unnamed ".app" directories.
 */
static inline int jp_rbs_is_user_app_path(const char *path) {
    static const char kPrefix1[] = "/var/containers/Bundle/Application/";
    static const char kPrefix2[] = "/private/var/containers/Bundle/Application/";
    size_t prefix_len = 0;

    if (!path || path[0] == '\0') {
        return 0;
    }
    if (strncmp(path, kPrefix1, sizeof(kPrefix1) - 1) == 0) {
        prefix_len = sizeof(kPrefix1) - 1;
    } else if (strncmp(path, kPrefix2, sizeof(kPrefix2) - 1) == 0) {
        prefix_len = sizeof(kPrefix2) - 1;
    } else {
        return 0;
    }

    if (strstr(path, "..") != NULL) {
        return 0;
    }

    const char *rest = path + prefix_len;
    const char *last_slash = strrchr(rest, '/');
    if (!last_slash) {
        return 0;
    }
    /* Executable name after final '/' must be non-empty */
    if (last_slash[1] == '\0') {
        return 0;
    }
    /* Directory immediately before final '/' must have at least 1 char before ".app" */
    if ((size_t)(last_slash - rest) < 5) {
        return 0;
    }
    if (strncmp(last_slash - 4, ".app", 4) != 0) {
        return 0;
    }
    if (last_slash[-5] == '/') {
        return 0;
    }
    return 1;
}

/* ---- True-frozen predicate ----
 * In XNU (kern_memorystatus.h / kern_memorystatus_freeze.c), kMemorystatusFrozen (0x002)
 * is sticky for the lifetime of a process once frozen, whereas kMemorystatusWasThawed (0x004)
 * is set when thawed back into RAM and cleared when re-frozen to disk.
 * Therefore a process is currently frozen on disk iff 0x002 is set AND 0x004 is clear.
 */
static inline int jp_rbs_is_truly_frozen(uint32_t state) {
    return ((state & JP_RBS_MEMSTAT_FROZEN) != 0U) &&
           ((state & JP_RBS_MEMSTAT_WAS_THAWED) == 0U);
}

/* ---- 5-layer pre-flight safety guard ---- */
static inline jp_rbs_guard_rc_t jp_rbs_guard_check(const char *path,
                                                   int32_t band,
                                                   uint32_t memstat_state,
                                                   int pressure_level,
                                                   int require_suspended) {
    if (!jp_rbs_is_user_app_path(path)) {
        return JP_RBS_GUARD_NON_USER_APP;
    }
    if (band >= JP_RBS_BAND_FOREGROUND || band < 0) {
        return JP_RBS_GUARD_FOREGROUND;
    }
    if (jp_rbs_is_truly_frozen(memstat_state)) {
        return JP_RBS_GUARD_FROZEN;
    }
    if (pressure_level >= 2) {
        return JP_RBS_GUARD_PRESSURE_CRIT;
    }
    if (require_suspended != 0 && (memstat_state & JP_RBS_MEMSTAT_SUSPENDED) == 0U) {
        return JP_RBS_GUARD_NOT_SUSPENDED;
    }
    return JP_RBS_GUARD_OK;
}

/* ---- Non-fatal pulse limit calculation ---- */
static inline uint64_t jp_rbs_calc_pulse_limit(uint64_t fp_mb) {
    if (fp_mb > (UINT64_MAX - 84ULL) / 100ULL) {
        return 0ULL;
    }
    return (fp_mb * 100ULL + 84ULL) / 85ULL;
}

static inline uint64_t jp_rbs_calc_hard_guard(uint64_t fp_mb) {
    if (fp_mb > UINT64_MAX / 100ULL) {
        return 0ULL;
    }
    return (fp_mb * 100ULL) / (uint64_t)JP_RBS_PULSE_GUARD_PCT + 1ULL;
}

static inline int jp_rbs_plan_memlimit(const jp_rbs_memlimit_props_t *orig,
                                       uint64_t fp_mb,
                                       int pulse_kind,
                                       jp_rbs_memlimit_props_t *out_props,
                                       uint64_t *out_L) {
    if (!orig || !out_props) {
        return -1;
    }
    if (pulse_kind != JP_RBS_PULSE_INACTIVE && pulse_kind != JP_RBS_PULSE_ACTIVE_SOFT) {
        return -1;
    }
    if (fp_mb < (uint64_t)JP_RBS_PULSE_MIN_FP_MB || fp_mb > (uint64_t)INT32_MAX / 2ULL) {
        return -1;
    }

    uint64_t L = jp_rbs_calc_pulse_limit(fp_mb);
    uint64_t hard = jp_rbs_calc_hard_guard(fp_mb);
    if (L == 0ULL || hard == 0ULL) {
        return -1;
    }
    if (L < hard) {
        L = hard;
    }
    if (orig->memlimit_active > 0 && L > (uint64_t)orig->memlimit_active) {
        L = (uint64_t)orig->memlimit_active;
    }
    if (L == 0ULL || L > (uint64_t)INT32_MAX) {
        return -1;
    }
    if (fp_mb * 100ULL >= (uint64_t)JP_RBS_PULSE_GUARD_PCT * L) {
        return -1;
    }

    *out_props = *orig;
    if (pulse_kind == JP_RBS_PULSE_INACTIVE) {
        out_props->memlimit_inactive = (int32_t)L;
        out_props->memlimit_inactive_attr &= ~JP_RBS_MEMLIMIT_ATTR_FATAL;
    } else {
        out_props->memlimit_active = (int32_t)L;
        out_props->memlimit_active_attr &= ~JP_RBS_MEMLIMIT_ATTR_FATAL;
    }
    if (out_L) {
        *out_L = L;
    }
    return 0;
}

static inline int jp_rbs_verify_memlimit_readback(const jp_rbs_memlimit_props_t *expected,
                                                  const jp_rbs_memlimit_props_t *actual,
                                                  int pulse_kind) {
    if (!expected || !actual) {
        return 0;
    }
    if (pulse_kind == JP_RBS_PULSE_INACTIVE) {
        if (actual->memlimit_inactive != expected->memlimit_inactive) return 0;
        if ((actual->memlimit_inactive_attr & JP_RBS_MEMLIMIT_ATTR_FATAL) != 0U) return 0;
        if (actual->memlimit_inactive_attr != expected->memlimit_inactive_attr) return 0;
        if (actual->memlimit_active != expected->memlimit_active) return 0;
        if (actual->memlimit_active_attr != expected->memlimit_active_attr) return 0;
        return 1;
    }
    if (pulse_kind == JP_RBS_PULSE_ACTIVE_SOFT) {
        if (actual->memlimit_active != expected->memlimit_active) return 0;
        if ((actual->memlimit_active_attr & JP_RBS_MEMLIMIT_ATTR_FATAL) != 0U) return 0;
        if (actual->memlimit_active_attr != expected->memlimit_active_attr) return 0;
        if (actual->memlimit_inactive != expected->memlimit_inactive) return 0;
        if (actual->memlimit_inactive_attr != expected->memlimit_inactive_attr) return 0;
        return 1;
    }
    return 0;
}

static inline int jp_rbs_memlimit_props_equal(const jp_rbs_memlimit_props_t *a,
                                              const jp_rbs_memlimit_props_t *b) {
    if (!a || !b) return 0;
    return (a->memlimit_active == b->memlimit_active &&
            a->memlimit_active_attr == b->memlimit_active_attr &&
            a->memlimit_inactive == b->memlimit_inactive &&
            a->memlimit_inactive_attr == b->memlimit_inactive_attr);
}

/* ---- State flags formatter ---- */
static inline int jp_rbs_fmt_state_flags(uint32_t state, char *buf, size_t sz) {
    if (!buf || sz == 0) {
        return 0;
    }
    unsigned s   = (state & JP_RBS_MEMSTAT_SUSPENDED)  ? 1U : 0U;
    unsigned f   = (state & JP_RBS_MEMSTAT_FROZEN)     ? 1U : 0U;
    unsigned t   = (state & JP_RBS_MEMSTAT_WAS_THAWED) ? 1U : 0U;
    unsigned a   = (state & JP_RBS_MEMSTAT_ASSERTION)  ? 1U : 0U;
    unsigned act = (state & JP_RBS_MEMSTAT_ACTIVE)     ? 1U : 0U;
    return snprintf(buf, sz, "S=%u F=%u T=%u A=%u ACT=%u (0x%x)", s, f, t, a, act, state);
}

/* ---- CLI argument parsing ---- */
static inline void jp_rbs_set_err(char *err_buf, size_t err_sz, const char *msg) {
    if (err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "%s", msg ? msg : "unknown error");
    }
}

static inline int jp_rbs_parse_int_range(const char *s, long min_val, long max_val, long *out) {
    if (!s || s[0] == '\0' || !out) {
        return -1;
    }
    /* Reject leading whitespace to avoid sloppy inputs */
    if (s[0] == ' ' || s[0] == '\t' || s[0] == '\n' || s[0] == '\r') {
        return -1;
    }
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') {
        return -1;
    }
    if (v < min_val || v > max_val) {
        return -1;
    }
    *out = v;
    return 0;
}

static inline int jp_rbs_match_opt_val(int argc,
                                       const char *const *argv,
                                       int *idx,
                                       const char *opt_name,
                                       const char **val_out,
                                       char *err_buf,
                                       size_t err_sz) {
    const char *arg = argv[*idx];
    size_t nlen = strlen(opt_name);
    if (strcmp(arg, opt_name) == 0) {
        if (*idx + 1 >= argc) {
            if (err_buf && err_sz > 0) {
                snprintf(err_buf, err_sz, "missing value for %s", opt_name);
            }
            return -1;
        }
        *idx += 1;
        *val_out = argv[*idx];
        return 1;
    }
    if (strncmp(arg, opt_name, nlen) == 0 && arg[nlen] == '=') {
        *val_out = arg + nlen + 1;
        return 1;
    }
    return 0;
}

static inline int jp_rbs_parse_args(int argc,
                                    const char *const *argv,
                                    jp_rbs_opts_t *opts,
                                    char *err_buf,
                                    size_t err_sz) {
    if (!opts) {
        jp_rbs_set_err(err_buf, err_sz, "null opts");
        return -1;
    }
    if (err_buf && err_sz > 0) {
        err_buf[0] = '\0';
    }

    memset(opts, 0, sizeof(*opts));
    opts->mode = JP_RBS_MODE_AUTO;
    opts->duration_sec = JP_RBS_DEFAULT_DURATION_SEC;
    opts->post_sec = JP_RBS_DEFAULT_POST_SEC;
    opts->pulse_kind = JP_RBS_PULSE_NONE;
    snprintf(opts->domain, sizeof(opts->domain), "%s", "com.apple.frontboard");
    snprintf(opts->name, sizeof(opts->name), "%s", "Bootstrap-Background");

    if (argc <= 1 || !argv) {
        jp_rbs_set_err(err_buf, err_sz, "no arguments provided (use --help, --list, --pid, or --app)");
        return -1;
    }

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *val = NULL;
        int m = 0;

        if (!arg) {
            jp_rbs_set_err(err_buf, err_sz, "null argument");
            return -1;
        }
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            opts->show_help = 1;
            continue;
        }
        if (strcmp(arg, "--list") == 0) {
            opts->list_apps = 1;
            continue;
        }
        if (strcmp(arg, "--allow-running") == 0) {
            opts->allow_running = 1;
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--pid", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            long v = 0;
            if (jp_rbs_parse_int_range(val, 1L, (long)INT32_MAX, &v) != 0) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --pid (must be positive 32-bit integer)");
                return -1;
            }
            opts->has_pid = 1;
            opts->pid = (int32_t)v;
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--app", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            if (val[0] == '\0' || strlen(val) >= sizeof(opts->app_query)) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --app value");
                return -1;
            }
            snprintf(opts->app_query, sizeof(opts->app_query), "%s", val);
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--mode", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            if (strcmp(val, "auto") == 0) {
                opts->mode = JP_RBS_MODE_AUTO;
            } else if (strcmp(val, "inspect") == 0) {
                opts->mode = JP_RBS_MODE_INSPECT;
            } else if (strcmp(val, "primitive") == 0) {
                opts->mode = JP_RBS_MODE_PRIMITIVE;
            } else if (strcmp(val, "domain") == 0) {
                opts->mode = JP_RBS_MODE_DOMAIN;
            } else if (strcmp(val, "legacy") == 0) {
                opts->mode = JP_RBS_MODE_LEGACY;
            } else {
                jp_rbs_set_err(err_buf, err_sz, "invalid --mode (expected inspect|primitive|domain|legacy|auto)");
                return -1;
            }
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--role", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            long v = 0;
            if (jp_rbs_parse_int_range(val, 0L, 255L, &v) != 0) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --role (must be 0..255)");
                return -1;
            }
            opts->has_role = 1;
            opts->role = (uint8_t)v;
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--domain", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            if (val[0] == '\0' || strlen(val) >= sizeof(opts->domain)) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --domain value");
                return -1;
            }
            snprintf(opts->domain, sizeof(opts->domain), "%s", val);
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--name", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            if (val[0] == '\0' || strlen(val) >= sizeof(opts->name)) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --name value");
                return -1;
            }
            snprintf(opts->name, sizeof(opts->name), "%s", val);
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--duration", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            long v = 0;
            if (jp_rbs_parse_int_range(val, JP_RBS_MIN_DURATION_SEC, JP_RBS_MAX_DURATION_SEC, &v) != 0) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --duration (must be 1..15)");
                return -1;
            }
            opts->duration_sec = (int)v;
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--post", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            long v = 0;
            if (jp_rbs_parse_int_range(val, 0L, JP_RBS_MAX_POST_SEC, &v) != 0) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --post (must be 0..15)");
                return -1;
            }
            opts->post_sec = (int)v;
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--pulse", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            if (strcmp(val, "none") == 0) {
                opts->pulse_kind = JP_RBS_PULSE_NONE;
            } else if (strcmp(val, "inactive") == 0) {
                opts->pulse_kind = JP_RBS_PULSE_INACTIVE;
            } else if (strcmp(val, "active-soft") == 0) {
                opts->pulse_kind = JP_RBS_PULSE_ACTIVE_SOFT;
            } else {
                jp_rbs_set_err(err_buf, err_sz, "invalid --pulse (expected none|inactive|active-soft)");
                return -1;
            }
            continue;
        }

        m = jp_rbs_match_opt_val(argc, argv, &i, "--target-mb", &val, err_buf, err_sz);
        if (m < 0) return -1;
        if (m > 0) {
            long v = 0;
            if (jp_rbs_parse_int_range(val, JP_RBS_TARGET_MIN_MB, JP_RBS_TARGET_MAX_MB, &v) != 0) {
                jp_rbs_set_err(err_buf, err_sz, "invalid --target-mb (must be 50..2000)");
                return -1;
            }
            opts->target_mb = (int)v;
            continue;
        }

        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "unknown argument: %s", arg);
        }
        return -1;
    }

    if (opts->show_help) {
        return 0;
    }
    if (opts->has_pid && opts->app_query[0] != '\0') {
        jp_rbs_set_err(err_buf, err_sz, "--pid and --app are mutually exclusive");
        return -1;
    }
    if (opts->list_apps && (opts->has_pid || opts->app_query[0] != '\0')) {
        jp_rbs_set_err(err_buf, err_sz, "--list cannot be combined with --pid or --app");
        return -1;
    }
    if (!opts->list_apps && !opts->has_pid && opts->app_query[0] == '\0') {
        jp_rbs_set_err(err_buf, err_sz, "must specify --list, --pid <pid>, or --app <name>");
        return -1;
    }
    if (opts->mode == JP_RBS_MODE_INSPECT && opts->pulse_kind != JP_RBS_PULSE_NONE) {
        jp_rbs_set_err(err_buf, err_sz, "--pulse cannot be used with --mode inspect");
        return -1;
    }
    if (opts->target_mb > 0 && opts->pulse_kind == JP_RBS_PULSE_NONE) {
        jp_rbs_set_err(err_buf, err_sz, "--target-mb requires --pulse inactive|active-soft");
        return -1;
    }
    return 0;
}

#endif /* JP_RBS_PROBE_CORE_H */
