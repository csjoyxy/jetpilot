/*
 * jp_rbs_probe.m — Independent arm64 Objective-C (ARC) CLI probe for JetPilot B2 Phase 1.
 *
 * Purpose:
 *   Validate Route A (zero-injection root CLI holding RunningBoardServices entitlements)
 *   on iPhone 11 / iOS 16.4.1 (Dopamine RootHide + TrollStore) without touching JetPilot
 *   daemon/app binaries or modifying Jetsam priority bands.
 *
 * Hard safety invariants:
 *   - Runtime dlopen() of RunningBoardServices; zero static linkage to private frameworks.
 *   - Uses RBSDurationAttribute +invalidateAfterInterval: only (never kills target on expiry).
 *   - Never bypasses runningboardd via raw kernel suspend/resume syscalls.
 *   - Hard refuses truly frozen processes (JP_RBS_MEMSTAT_FROZEN without JP_RBS_MEMSTAT_WAS_THAWED),
 *     foreground processes (band >= 100), non-user-app paths, and critical system memory pressure (level >= 2).
 *   - Never writes MEMORYSTATUS_MEMLIMIT_ATTR_FATAL; enforces ceil(fp/0.85) & <95% hard guard.
 *   - Never modifies Jetsam band; unconditionally restores memlimit and invalidates assertion.
 *
 * Build (macOS GitHub Actions runner):
 *   xcrun -sdk iphoneos clang -arch arm64 -O2 -Wall -Wextra -Werror -fobjc-arc \
 *     -miphoneos-version-min=15.0 -Itools/jp_rbs_probe -framework Foundation \
 *     tools/jp_rbs_probe/jp_rbs_probe.m -o jp_rbs_probe_raw
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <dlfcn.h>
#include <errno.h>
#include <mach/mach_time.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "jp_rbs_probe_core.h"

/* ---- Manual XNU / libproc declarations (byte-identical to src/jetpilotd.c) ---- */
#ifndef PROC_PIDPATHINFO_MAXSIZE
#define PROC_PIDPATHINFO_MAXSIZE (4 * 1024)
#endif
extern int proc_pidpath(int pid, void *buffer, uint32_t buffersize);

#ifndef RUSAGE_INFO_V4
#define RUSAGE_INFO_V4 4
typedef void *rusage_info_t;
struct rusage_info_v4 {
    uint8_t  ri_uuid[16];
    uint64_t ri_user_time;
    uint64_t ri_system_time;
    uint64_t ri_pkg_idle_wkups;
    uint64_t ri_interrupt_wkups;
    uint64_t ri_pageins;
    uint64_t ri_wired_size;
    uint64_t ri_resident_size;
    uint64_t ri_phys_footprint;
    uint64_t ri_proc_start_abstime;
    uint64_t ri_proc_exit_abstime;
    uint64_t ri_child_user_time;
    uint64_t ri_child_system_time;
    uint64_t ri_child_pkg_idle_wkups;
    uint64_t ri_child_interrupt_wkups;
    uint64_t ri_child_pageins;
    uint64_t ri_child_elapsed_abstime;
    uint64_t ri_diskio_bytesread;
    uint64_t ri_diskio_byteswritten;
    uint64_t ri_cpu_time_qos_default;
    uint64_t ri_cpu_time_qos_maintenance;
    uint64_t ri_cpu_time_qos_background;
    uint64_t ri_cpu_time_qos_utility;
    uint64_t ri_cpu_time_qos_legacy;
    uint64_t ri_cpu_time_qos_user_initiated;
    uint64_t ri_cpu_time_qos_user_interactive;
    uint64_t ri_billed_system_time;
    uint64_t ri_serviced_system_time;
    uint64_t ri_logical_writes;
    uint64_t ri_lifetime_max_phys_footprint;
    uint64_t ri_instructions;
    uint64_t ri_cycles;
    uint64_t ri_billed_energy;
    uint64_t ri_serviced_energy;
    uint64_t ri_interval_max_phys_footprint;
    uint64_t ri_runnable_time;
};
#endif
extern int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer);

#ifndef _SYS_PROC_INFO_H
#define PROC_PIDTBSDINFO 3
struct proc_bsdinfo {
    uint32_t  pbi_flags;
    uint32_t  pbi_status;
    uint32_t  pbi_xstatus;
    uint32_t  pbi_pid;
    uint32_t  pbi_ppid;
    uid_t     pbi_uid;
    gid_t     pbi_gid;
    uid_t     pbi_ruid;
    gid_t     pbi_rgid;
    uid_t     pbi_svuid;
    gid_t     pbi_svgid;
    uint32_t  rfu_1;
    char      pbi_comm[16];
    char      pbi_name[32];
    uint32_t  pbi_nfiles;
    uint32_t  pbi_pgid;
    uint32_t  pbi_pjobc;
    uint32_t  e_tdev;
    uint32_t  e_tpgid;
    int32_t   pbi_nice;
    uint64_t  pbi_start_tvsec;
    uint64_t  pbi_start_tvusec;
};
#endif
extern int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize);

#define MEMORYSTATUS_CMD_GET_PRIORITY_LIST        1
#define MEMORYSTATUS_CMD_SET_MEMLIMIT_PROPERTIES  7
#define MEMORYSTATUS_CMD_GET_MEMLIMIT_PROPERTIES  8

typedef struct memorystatus_priority_entry {
    pid_t    pid;
    int32_t  priority;
    uint64_t user_data;
    int32_t  limit;
    uint32_t state;
} memorystatus_priority_entry_t;

extern int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags,
                                void *buffer, size_t buffersize);

/* ---- Private RunningBoardServices selector declarations (compile-time only, zero linkage) ---- */
@protocol JPRBSAssertionProto <NSObject>
- (instancetype)initWithExplanation:(NSString *)explanation
                             target:(id)target
                         attributes:(NSArray *)attributes;
- (BOOL)acquireWithError:(NSError *__autoreleasing *)error;
- (BOOL)invalidateSyncWithError:(NSError *__autoreleasing *)error;
- (void)invalidate;
- (BOOL)isValid;
- (void)addObserver:(id)observer;
- (void)removeObserver:(id)observer;
@end

@protocol JPRBSFactorySelectors <NSObject>
+ (id)targetWithPid:(int)pid;
+ (id)grant;
+ (id)grantUserInitiated;
+ (id)grantWithRole:(unsigned char)role;
+ (id)invalidateAfterInterval:(double)interval;
+ (id)attributeWithDomain:(NSString *)domain name:(NSString *)name;
+ (id)attributeWithReason:(unsigned long long)reason flags:(unsigned long long)flags;
+ (id)identifierWithPid:(int)pid;
+ (id)handleForIdentifier:(id)identifier error:(NSError *__autoreleasing *)error;
- (id)currentState;
- (unsigned char)taskState;
- (unsigned char)role;
@end

typedef id (*jp_msg_id_v_fn)(id, SEL);
typedef id (*jp_msg_id_int_fn)(id, SEL, int);
typedef id (*jp_msg_id_u8_fn)(id, SEL, unsigned char);
typedef id (*jp_msg_id_dbl_fn)(id, SEL, double);
typedef id (*jp_msg_id_id_id_fn)(id, SEL, id, id);
typedef id (*jp_msg_id_u64_u64_fn)(id, SEL, unsigned long long, unsigned long long);
typedef id (*jp_msg_id_id_err_fn)(id, SEL, id, NSError *__autoreleasing *);
typedef unsigned char (*jp_msg_u8_v_fn)(id, SEL);

/* ---- Signal & callback flags ---- */
static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_rbs_will_invalidate = 0;
static volatile sig_atomic_t g_rbs_invalidated = 0;

static void jp_handle_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void jp_install_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = jp_handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

/* ---- Timing helpers ---- */
static int64_t jp_monotonic_ms(void) {
    struct timespec ts;
    memset(&ts, 0, sizeof(ts));
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)ts.tv_nsec / 1000000LL;
}

/* Sleep up to ms milliseconds in 100ms slices, stopping immediately on SIGINT/SIGTERM */
static void jp_sleep_interruptible_ms(int64_t ms) {
    int64_t remaining = ms;
    while (remaining > 0 && !g_stop) {
        int64_t slice = (remaining > 100LL) ? 100LL : remaining;
        struct timespec req;
        req.tv_sec = (time_t)(slice / 1000LL);
        req.tv_nsec = (long)((slice % 1000LL) * 1000000LL);
        nanosleep(&req, NULL);
        remaining -= slice;
    }
}

/* CPU time delta in ms (same mach_timebase_info formula as src/jetpilotd.c) */
static uint64_t jp_calc_cpu_ms(uint64_t cpu_start, uint64_t cpu_end) {
    if (cpu_end <= cpu_start) {
        return 0ULL;
    }
    uint64_t raw_diff = cpu_end - cpu_start;
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    uint64_t ms = 0ULL;
    if (tb.denom > 0) {
        ms = (uint64_t)(((double)raw_diff * (double)tb.numer) / ((double)tb.denom * 1000000.0));
    } else {
        ms = raw_diff / 1000000ULL;
    }
    if (raw_diff > 0ULL && ms == 0ULL) {
        ms = 1ULL;
    }
    return ms;
}

/* ---- Kernel inspection helpers ---- */
typedef struct {
    int32_t  pid;
    uint64_t start_sec;
    uint64_t start_usec;
    char     path[PROC_PIDPATHINFO_MAXSIZE];
    char     exec_name[256];
    char     app_dir[256];
    char     bundle_id[256];
} jp_proc_identity_t;

static int jp_read_pressure_level(int *level_out, int *err_out) {
    int lvl = 0;
    size_t sz = sizeof(lvl);
    errno = 0;
    int rc = sysctlbyname("kern.memorystatus_vm_pressure_level", &lvl, &sz, NULL, 0);
    if (rc != 0) {
        if (err_out) *err_out = errno;
        if (level_out) *level_out = -1;
        return -1;
    }
    if (err_out) *err_out = 0;
    if (level_out) *level_out = lvl;
    return 0;
}

/* Directed single-PID query via MEMORYSTATUS_CMD_GET_PRIORITY_LIST (1) only */
static int jp_read_priority_entry(int32_t pid, memorystatus_priority_entry_t *out, int *err_out) {
    if (pid <= 0 || !out) {
        if (err_out) *err_out = EINVAL;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    errno = 0;
    int ret = memorystatus_control(MEMORYSTATUS_CMD_GET_PRIORITY_LIST, pid, 0, out, sizeof(*out));
    if (ret != (int)sizeof(*out) || out->pid != pid) {
        if (err_out) *err_out = (ret < 0) ? errno : ESRCH;
        return -1;
    }
    if (err_out) *err_out = 0;
    return 0;
}

static int jp_read_memlimit(int32_t pid, jp_rbs_memlimit_props_t *out, int *err_out) {
    if (pid <= 0 || !out) {
        if (err_out) *err_out = EINVAL;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    errno = 0;
    int ret = memorystatus_control(MEMORYSTATUS_CMD_GET_MEMLIMIT_PROPERTIES, pid, 0, out, sizeof(*out));
    if (ret != 0) {
        if (err_out) *err_out = errno;
        return -1;
    }
    if (err_out) *err_out = 0;
    return 0;
}

static int jp_write_memlimit(int32_t pid, const jp_rbs_memlimit_props_t *props, int *err_out) {
    if (pid <= 0 || !props) {
        if (err_out) *err_out = EINVAL;
        return -1;
    }
    jp_rbs_memlimit_props_t copy = *props;
    errno = 0;
    int ret = memorystatus_control(MEMORYSTATUS_CMD_SET_MEMLIMIT_PROPERTIES, pid, 0, &copy, sizeof(copy));
    if (ret != 0) {
        if (err_out) *err_out = errno;
        return -1;
    }
    if (err_out) *err_out = 0;
    return 0;
}

static int jp_read_rusage(int32_t pid, uint64_t *fp_bytes_out, uint64_t *cpu_raw_out) {
    struct rusage_info_v4 ri;
    memset(&ri, 0, sizeof(ri));
    if (proc_pid_rusage(pid, RUSAGE_INFO_V4, (rusage_info_t *)&ri) != 0) {
        return -1;
    }
    if (fp_bytes_out) *fp_bytes_out = ri.ri_phys_footprint;
    if (cpu_raw_out) *cpu_raw_out = ri.ri_user_time + ri.ri_system_time;
    return 0;
}

static void jp_extract_bundle_meta(const char *path,
                                   char *exec_out, size_t exec_sz,
                                   char *app_dir_out, size_t app_dir_sz,
                                   char *bid_out, size_t bid_sz) {
    if (exec_out && exec_sz > 0) exec_out[0] = '\0';
    if (app_dir_out && app_dir_sz > 0) app_dir_out[0] = '\0';
    if (bid_out && bid_sz > 0) bid_out[0] = '\0';
    if (!path || path[0] == '\0') return;

    const char *last_slash = strrchr(path, '/');
    if (!last_slash || last_slash[1] == '\0') return;

    if (exec_out && exec_sz > 0) {
        snprintf(exec_out, exec_sz, "%s", last_slash + 1);
    }

    size_t bundle_dir_len = (size_t)(last_slash - path);
    if (bundle_dir_len > 0 && bundle_dir_len < PROC_PIDPATHINFO_MAXSIZE - 32) {
        const char *prev_slash = last_slash;
        while (prev_slash > path && prev_slash[-1] != '/') {
            prev_slash--;
        }
        size_t dir_name_len = (size_t)(last_slash - prev_slash);
        if (app_dir_out && app_dir_sz > 0) {
            size_t copy_len = (dir_name_len < app_dir_sz - 1) ? dir_name_len : (app_dir_sz - 1);
            memcpy(app_dir_out, prev_slash, copy_len);
            app_dir_out[copy_len] = '\0';
        }

        if (bid_out && bid_sz > 0) {
            @autoreleasepool {
                NSString *bundleDir = [[NSString alloc] initWithBytes:path
                                                               length:bundle_dir_len
                                                             encoding:NSUTF8StringEncoding];
                if (bundleDir) {
                    NSString *plistPath = [bundleDir stringByAppendingPathComponent:@"Info.plist"];
                    NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:plistPath];
                    id bidObj = info[@"CFBundleIdentifier"];
                    if ([bidObj isKindOfClass:[NSString class]]) {
                        const char *cstr = [(NSString *)bidObj UTF8String];
                        if (cstr) {
                            snprintf(bid_out, bid_sz, "%s", cstr);
                        }
                    }
                }
            }
        }
    }
}

static int jp_capture_identity(int32_t pid, jp_proc_identity_t *ident) {
    if (pid <= 0 || !ident) return -1;
    memset(ident, 0, sizeof(*ident));
    ident->pid = pid;

    struct proc_bsdinfo bi;
    memset(&bi, 0, sizeof(bi));
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bi, (int)sizeof(bi)) != (int)sizeof(bi)) {
        return -1;
    }
    ident->start_sec = bi.pbi_start_tvsec;
    ident->start_usec = bi.pbi_start_tvusec;

    if (proc_pidpath(pid, ident->path, (uint32_t)sizeof(ident->path)) <= 0) {
        return -1;
    }
    jp_extract_bundle_meta(ident->path,
                           ident->exec_name, sizeof(ident->exec_name),
                           ident->app_dir, sizeof(ident->app_dir),
                           ident->bundle_id, sizeof(ident->bundle_id));
    return 0;
}

static int jp_verify_identity(const jp_proc_identity_t *orig) {
    if (!orig || orig->pid <= 0) return 0;
    struct proc_bsdinfo bi;
    memset(&bi, 0, sizeof(bi));
    if (proc_pidinfo(orig->pid, PROC_PIDTBSDINFO, 0, &bi, (int)sizeof(bi)) != (int)sizeof(bi)) {
        return 0;
    }
    if (bi.pbi_start_tvsec != orig->start_sec || bi.pbi_start_tvusec != orig->start_usec) {
        return 0;
    }
    char cur_path[PROC_PIDPATHINFO_MAXSIZE];
    memset(cur_path, 0, sizeof(cur_path));
    if (proc_pidpath(orig->pid, cur_path, (uint32_t)sizeof(cur_path)) <= 0) {
        return 0;
    }
    return (strcmp(cur_path, orig->path) == 0) ? 1 : 0;
}

static int jp_list_all_priority_entries(memorystatus_priority_entry_t **entries_out, size_t *count_out) {
    if (!entries_out || !count_out) return -1;
    *entries_out = NULL;
    *count_out = 0;

    int needed = memorystatus_control(MEMORYSTATUS_CMD_GET_PRIORITY_LIST, 0, 0, NULL, 0);
    if (needed <= 0) return -1;

    size_t cap = (size_t)needed + sizeof(memorystatus_priority_entry_t) * 16;
    memorystatus_priority_entry_t *buf = (memorystatus_priority_entry_t *)calloc(1, cap);
    if (!buf) return -1;

    int got = memorystatus_control(MEMORYSTATUS_CMD_GET_PRIORITY_LIST, 0, 0, buf, cap);
    if (got <= 0) {
        free(buf);
        return -1;
    }
    *entries_out = buf;
    *count_out = (size_t)got / sizeof(memorystatus_priority_entry_t);
    return 0;
}

/* ---- RunningBoardServices dynamic runtime wrapper ---- */
typedef struct {
    void  *dl_handle;
    Class  clsAssertion;
    Class  clsTarget;
    Class  clsCPU;
    Class  clsDur;
    Class  clsDom;
    Class  clsLeg;
    Class  clsIdent;
    Class  clsHandle;
    int    has_init;
    int    has_acquire;
    int    has_inv_sync;
    int    has_inv;
    int    has_is_valid;
    int    has_add_obs;
    int    has_rem_obs;
    int    has_target_pid;
    int    has_grant;
    int    has_grant_ui;
    int    has_grant_role;
    int    has_dur_inv;
    int    has_dom_attr;
    int    has_leg_attr;
    int    has_ident_pid;
    int    has_handle_for_id;
} jp_rbs_rt_t;

static NSString *jp_sanitize_single_line(NSString *s) {
    if (!s) return @"";
    NSString *clean = [s stringByReplacingOccurrencesOfString:@"\r" withString:@" "];
    clean = [clean stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
    clean = [clean stringByReplacingOccurrencesOfString:@"\"" withString:@"'"];
    if (clean.length > 220) {
        clean = [[clean substringToIndex:220] stringByAppendingString:@"..."];
    }
    return clean;
}

static NSString *jp_format_nserror(NSError *err) {
    if (!err) return @"none";
    NSString *desc = jp_sanitize_single_line(err.localizedDescription ?: @"");
    return [NSString stringWithFormat:@"domain=%@ code=%ld desc=%@",
            err.domain ?: @"unknown", (long)err.code, desc];
}

/* Lightweight observer matching Apple WebKit ProcessAssertionCocoa (addObserver:/removeObserver:) */
@interface JPRBSObserver : NSObject
- (void)assertionWillInvalidate:(id)assertion;
- (void)assertion:(id)assertion didInvalidateWithError:(NSError *)error;
@end

@implementation JPRBSObserver
- (void)assertionWillInvalidate:(id)assertion {
    (void)assertion;
    g_rbs_will_invalidate = 1;
}
- (void)assertion:(id)assertion didInvalidateWithError:(NSError *)error {
    (void)assertion;
    g_rbs_invalidated = 1;
    @autoreleasepool {
        NSString *errStr = jp_format_nserror(error);
        printf("RBS_EVENT_INVALIDATED err=\"%s\"\n", [errStr UTF8String]);
        fflush(stdout);
    }
}
@end

static int jp_rbs_init(jp_rbs_rt_t *rt, char *err_buf, size_t err_sz) {
    memset(rt, 0, sizeof(*rt));
    static const char *kRBSPath =
        "/System/Library/PrivateFrameworks/RunningBoardServices.framework/RunningBoardServices";
    rt->dl_handle = dlopen(kRBSPath, RTLD_NOW);
    if (!rt->dl_handle) {
        const char *de = dlerror();
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "%s", de ? de : "dlopen returned NULL");
        }
        return -1;
    }

    rt->clsAssertion = NSClassFromString(@"RBSAssertion");
    rt->clsTarget    = NSClassFromString(@"RBSTarget");
    rt->clsCPU       = NSClassFromString(@"RBSCPUAccessGrant");
    rt->clsDur       = NSClassFromString(@"RBSDurationAttribute");
    rt->clsDom       = NSClassFromString(@"RBSDomainAttribute");
    rt->clsLeg       = NSClassFromString(@"RBSLegacyAttribute");
    rt->clsIdent     = NSClassFromString(@"RBSProcessIdentifier");
    rt->clsHandle    = NSClassFromString(@"RBSProcessHandle");

    if (rt->clsAssertion) {
        rt->has_init        = [rt->clsAssertion instancesRespondToSelector:@selector(initWithExplanation:target:attributes:)] ? 1 : 0;
        rt->has_acquire     = [rt->clsAssertion instancesRespondToSelector:@selector(acquireWithError:)] ? 1 : 0;
        rt->has_inv_sync    = [rt->clsAssertion instancesRespondToSelector:@selector(invalidateSyncWithError:)] ? 1 : 0;
        rt->has_inv         = [rt->clsAssertion instancesRespondToSelector:@selector(invalidate)] ? 1 : 0;
        rt->has_is_valid = [rt->clsAssertion instancesRespondToSelector:@selector(isValid)] ? 1 : 0;
        rt->has_add_obs  = [rt->clsAssertion instancesRespondToSelector:@selector(addObserver:)] ? 1 : 0;
        rt->has_rem_obs  = [rt->clsAssertion instancesRespondToSelector:@selector(removeObserver:)] ? 1 : 0;
    }
    if (rt->clsTarget) {
        rt->has_target_pid = [rt->clsTarget respondsToSelector:@selector(targetWithPid:)] ? 1 : 0;
    }
    if (rt->clsCPU) {
        rt->has_grant      = [rt->clsCPU respondsToSelector:@selector(grant)] ? 1 : 0;
        rt->has_grant_ui   = [rt->clsCPU respondsToSelector:@selector(grantUserInitiated)] ? 1 : 0;
        rt->has_grant_role = [rt->clsCPU respondsToSelector:@selector(grantWithRole:)] ? 1 : 0;
    }
    if (rt->clsDur) {
        rt->has_dur_inv = [rt->clsDur respondsToSelector:@selector(invalidateAfterInterval:)] ? 1 : 0;
    }
    if (rt->clsDom) {
        rt->has_dom_attr = [rt->clsDom respondsToSelector:@selector(attributeWithDomain:name:)] ? 1 : 0;
    }
    if (rt->clsLeg) {
        rt->has_leg_attr = [rt->clsLeg respondsToSelector:@selector(attributeWithReason:flags:)] ? 1 : 0;
    }
    if (rt->clsIdent) {
        rt->has_ident_pid = [rt->clsIdent respondsToSelector:@selector(identifierWithPid:)] ? 1 : 0;
    }
    if (rt->clsHandle) {
        rt->has_handle_for_id = [rt->clsHandle respondsToSelector:@selector(handleForIdentifier:error:)] ? 1 : 0;
    }
    return 0;
}

static void jp_rbs_log_meta(const jp_rbs_rt_t *rt) {
    @autoreleasepool {
        int grantRole = -1;
        NSString *grantDesc = @"unavailable";
        if (rt->clsCPU && rt->has_grant) {
            id g = ((jp_msg_id_v_fn)objc_msgSend)((id)rt->clsCPU, @selector(grant));
            if (g) {
                if ([g respondsToSelector:@selector(role)]) {
                    grantRole = (int)((jp_msg_u8_v_fn)objc_msgSend)(g, @selector(role));
                }
                grantDesc = jp_sanitize_single_line([g description]);
            }
        }

        int uiRole = -1;
        NSString *uiDesc = @"unavailable";
        if (rt->clsCPU && rt->has_grant_ui) {
            id g = ((jp_msg_id_v_fn)objc_msgSend)((id)rt->clsCPU, @selector(grantUserInitiated));
            if (g) {
                if ([g respondsToSelector:@selector(role)]) {
                    uiRole = (int)((jp_msg_u8_v_fn)objc_msgSend)(g, @selector(role));
                }
                uiDesc = jp_sanitize_single_line([g description]);
            }
        }

        printf("RBS_META classes=A:%d/T:%d/CPU:%d/DUR:%d/DOM:%d/LEG:%d/ID:%d/H:%d "
               "sel=init:%d/acq:%d/invSync:%d/inv:%d/valid:%d/addObs:%d/remObs:%d/durInv:%d/role:%d/dom:%d/leg:%d\n",
               rt->clsAssertion ? 1 : 0, rt->clsTarget ? 1 : 0, rt->clsCPU ? 1 : 0,
               rt->clsDur ? 1 : 0, rt->clsDom ? 1 : 0, rt->clsLeg ? 1 : 0,
               rt->clsIdent ? 1 : 0, rt->clsHandle ? 1 : 0,
               rt->has_init, rt->has_acquire, rt->has_inv_sync, rt->has_inv,
               rt->has_is_valid, rt->has_add_obs, rt->has_rem_obs, rt->has_dur_inv,
               rt->has_grant_role, rt->has_dom_attr, rt->has_leg_attr);
        printf("RBS_META grant_role=%d grant_desc=\"%s\" ui_role=%d ui_desc=\"%s\"\n",
               grantRole, [grantDesc UTF8String], uiRole, [uiDesc UTF8String]);
        fflush(stdout);
    }
}

static unsigned int jp_query_rbs_state(const jp_rbs_rt_t *rt, int32_t pid,
                                       char *desc_buf, size_t desc_sz) {
    if (desc_buf && desc_sz > 0) {
        snprintf(desc_buf, desc_sz, "unavailable");
    }
    if (!rt || !rt->clsIdent || !rt->clsHandle || !rt->has_ident_pid || !rt->has_handle_for_id) {
        return 0U;
    }
    @autoreleasepool {
        id ident = ((jp_msg_id_int_fn)objc_msgSend)((id)rt->clsIdent, @selector(identifierWithPid:), (int)pid);
        if (!ident) {
            return 0U;
        }
        NSError *__autoreleasing err = nil;
        id handle = ((jp_msg_id_id_err_fn)objc_msgSend)((id)rt->clsHandle,
                                                        @selector(handleForIdentifier:error:),
                                                        ident, &err);
        if (!handle) {
            if (desc_buf && desc_sz > 0 && err) {
                NSString *es = jp_format_nserror(err);
                snprintf(desc_buf, desc_sz, "handle_err(%s)", [es UTF8String]);
            }
            return 0U;
        }
        if (![handle respondsToSelector:@selector(currentState)]) {
            return 0U;
        }
        id st = ((jp_msg_id_v_fn)objc_msgSend)(handle, @selector(currentState));
        if (!st) {
            return 0U;
        }
        unsigned int ts = 0U;
        if ([st respondsToSelector:@selector(taskState)]) {
            ts = (unsigned int)((jp_msg_u8_v_fn)objc_msgSend)(st, @selector(taskState));
        }
        if (desc_buf && desc_sz > 0) {
            NSString *ds = jp_sanitize_single_line([st description]);
            snprintf(desc_buf, desc_sz, "%s", [ds UTF8String]);
        }
        return ts;
    }
}

/* Build attributes array for a single mode:
 *   - DOMAIN: @[primaryAttr] only (RBSDomainAttribute carries its own duration in runningboardd)
 *   - PRIMITIVE / LEGACY: @[primaryAttr, durAttr] using RBSDurationAttribute +invalidateAfterInterval:
 */
static NSArray *jp_build_attrs(const jp_rbs_rt_t *rt, const jp_rbs_opts_t *opts,
                               jp_rbs_mode_t mode, NSString *__strong *attrs_desc_out) {
    if (mode == JP_RBS_MODE_DOMAIN) {
        if (!rt->clsDom || !rt->has_dom_attr) return nil;
        NSString *dom = [NSString stringWithUTF8String:opts->domain];
        NSString *nam = [NSString stringWithUTF8String:opts->name];
        id primaryAttr = ((jp_msg_id_id_id_fn)objc_msgSend)((id)rt->clsDom,
                                                            @selector(attributeWithDomain:name:),
                                                            dom, nam);
        if (!primaryAttr) {
            return nil;
        }
        NSArray *attrs = @[primaryAttr];
        if (attrs_desc_out) {
            NSString *d1 = jp_sanitize_single_line([primaryAttr description]);
            *attrs_desc_out = [NSString stringWithFormat:@"[%@]", d1];
        }
        return attrs;
    }

    if (!rt->clsDur || !rt->has_dur_inv) {
        return nil;
    }
    id durAttr = ((jp_msg_id_dbl_fn)objc_msgSend)((id)rt->clsDur,
                                                  @selector(invalidateAfterInterval:),
                                                  (double)opts->duration_sec);
    if (!durAttr) {
        return nil;
    }

    id primaryAttr = nil;
    if (mode == JP_RBS_MODE_PRIMITIVE) {
        if (!rt->clsCPU) return nil;
        if (opts->has_role) {
            if (!rt->has_grant_role) return nil;
            primaryAttr = ((jp_msg_id_u8_fn)objc_msgSend)((id)rt->clsCPU,
                                                          @selector(grantWithRole:),
                                                          (unsigned char)opts->role);
        } else {
            if (!rt->has_grant) return nil;
            primaryAttr = ((jp_msg_id_v_fn)objc_msgSend)((id)rt->clsCPU, @selector(grant));
        }
    } else if (mode == JP_RBS_MODE_LEGACY) {
        if (!rt->clsLeg || !rt->has_leg_attr) return nil;
        /* Reason 4 = FinishTask, Flags 1 = PreventTaskSuspend (background safe) */
        primaryAttr = ((jp_msg_id_u64_u64_fn)objc_msgSend)((id)rt->clsLeg,
                                                           @selector(attributeWithReason:flags:),
                                                           4ULL, 1ULL);
    } else {
        return nil;
    }

    if (!primaryAttr) {
        return nil;
    }
    NSArray *attrs = @[primaryAttr, durAttr];
    if (attrs_desc_out) {
        NSString *d1 = jp_sanitize_single_line([primaryAttr description]);
        NSString *d2 = jp_sanitize_single_line([durAttr description]);
        *attrs_desc_out = [NSString stringWithFormat:@"[%@, %@]", d1, d2];
    }
    return attrs;
}

/* ---- Usage & listing ---- */
static void jp_print_usage(const char *argv0) {
    printf("Usage:\n"
           "  %s --list\n"
           "  %s (--pid <pid> | --app <name|bid>) [options]\n\n"
           "Options:\n"
           "  --mode <auto|inspect|primitive|domain|legacy>  Assertion mode (default: auto)\n"
           "  --role <0..255>                                Optional role for primitive grantWithRole:\n"
           "  --domain <str>                                 Domain for domain mode (default: com.apple.frontboard)\n"
           "  --name <str>                                   Name for domain mode (default: Bootstrap-Background)\n"
           "  --duration <1..15>                             Assertion duration sec (default: 8)\n"
           "  --post <0..15>                                 Post-invalidate observe sec (default: 5)\n"
           "  --pulse <none|inactive|active-soft>            Optional non-fatal memlimit pulse (default: none)\n"
           "  --target-mb <50..2000>                         Early-stop footprint target MB (requires --pulse)\n"
           "  --allow-running                                Allow non-suspended target (never bypasses FROZEN/FG/CRIT)\n"
           "  -h, --help                                     Show this help\n",
           argv0 ? argv0 : "jp_rbs_probe",
           argv0 ? argv0 : "jp_rbs_probe");
}

static int jp_do_list(const jp_rbs_rt_t *rt) {
    memorystatus_priority_entry_t *entries = NULL;
    size_t count = 0;
    if (jp_list_all_priority_entries(&entries, &count) != 0) {
        fprintf(stderr, "ERROR: MEMORYSTATUS_CMD_GET_PRIORITY_LIST failed (errno=%d, root+entitlement required)\n", errno);
        return 1;
    }

    int pressure = -1, perr = 0;
    (void)jp_read_pressure_level(&pressure, &perr);
    printf("USER_APPS uid=%u euid=%u pressure=%d total_procs=%zu\n",
           (unsigned)getuid(), (unsigned)geteuid(), pressure, count);
    printf("%-7s %-5s %-26s %-8s %-12s %-12s %-6s %-32s %s\n",
           "PID", "BAND", "STATE", "FP_MB", "ACT_LIM", "INACT_LIM", "RBS_TS", "BUNDLE_ID", "EXEC");

    size_t shown = 0;
    for (size_t i = 0; i < count; i++) {
        if (entries[i].pid <= 0) continue;
        char path[PROC_PIDPATHINFO_MAXSIZE];
        memset(path, 0, sizeof(path));
        if (proc_pidpath(entries[i].pid, path, (uint32_t)sizeof(path)) <= 0) continue;
        if (!jp_rbs_is_user_app_path(path)) continue;

        char exec_name[256], app_dir[256], bid[256];
        jp_extract_bundle_meta(path, exec_name, sizeof(exec_name),
                               app_dir, sizeof(app_dir), bid, sizeof(bid));

        uint64_t fp_bytes = 0, cpu_raw = 0;
        double fp_mb = -1.0;
        if (jp_read_rusage(entries[i].pid, &fp_bytes, &cpu_raw) == 0) {
            fp_mb = (double)fp_bytes / (1024.0 * 1024.0);
        }

        jp_rbs_memlimit_props_t ml;
        int ml_ok = (jp_read_memlimit(entries[i].pid, &ml, NULL) == 0);
        char act_s[24], inact_s[24];
        if (ml_ok) {
            snprintf(act_s, sizeof(act_s), "%d/0x%x", ml.memlimit_active, ml.memlimit_active_attr);
            snprintf(inact_s, sizeof(inact_s), "%d/0x%x", ml.memlimit_inactive, ml.memlimit_inactive_attr);
        } else {
            snprintf(act_s, sizeof(act_s), "err");
            snprintf(inact_s, sizeof(inact_s), "err");
        }

        char st_buf[64];
        jp_rbs_fmt_state_flags(entries[i].state, st_buf, sizeof(st_buf));
        unsigned int rbs_ts = jp_query_rbs_state(rt, entries[i].pid, NULL, 0);

        printf("%-7d %-5d %-26s %-8.1f %-12s %-12s %-6u %-32s %s\n",
               (int)entries[i].pid, (int)entries[i].priority, st_buf,
               fp_mb, act_s, inact_s, rbs_ts,
               bid[0] ? bid : "-", exec_name[0] ? exec_name : "-");
        shown++;
    }
    printf("USER_APPS_COUNT=%zu\n", shown);
    free(entries);
    return 0;
}

static int jp_ci_contains(const char *haystack, const char *needle) {
    if (!haystack || !needle || needle[0] == '\0') return 0;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p != '\0'; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return 1;
        }
    }
    return 0;
}

static int jp_resolve_app_target(const char *query, int32_t *pid_out) {
    memorystatus_priority_entry_t *entries = NULL;
    size_t count = 0;
    if (jp_list_all_priority_entries(&entries, &count) != 0) {
        fprintf(stderr, "ERROR: failed to enumerate processes (errno=%d)\n", errno);
        return -1;
    }

    int32_t exact_pids[32];
    char    exact_desc[32][320];
    size_t  exact_n = 0;

    int32_t sub_pids[32];
    char    sub_desc[32][320];
    size_t  sub_n = 0;

    for (size_t i = 0; i < count; i++) {
        if (entries[i].pid <= 0) continue;
        char path[PROC_PIDPATHINFO_MAXSIZE];
        memset(path, 0, sizeof(path));
        if (proc_pidpath(entries[i].pid, path, (uint32_t)sizeof(path)) <= 0) continue;
        if (!jp_rbs_is_user_app_path(path)) continue;

        char exec_name[256], app_dir[256], bid[256];
        jp_extract_bundle_meta(path, exec_name, sizeof(exec_name),
                               app_dir, sizeof(app_dir), bid, sizeof(bid));

        char app_stem[256];
        snprintf(app_stem, sizeof(app_stem), "%s", app_dir);
        size_t alen = strlen(app_stem);
        if (alen > 4 && strcasecmp(app_stem + alen - 4, ".app") == 0) {
            app_stem[alen - 4] = '\0';
        }

        int is_exact = (strcasecmp(exec_name, query) == 0 ||
                        strcasecmp(app_dir, query) == 0 ||
                        strcasecmp(app_stem, query) == 0 ||
                        (bid[0] != '\0' && strcasecmp(bid, query) == 0));
        if (is_exact) {
            if (exact_n < 32) {
                exact_pids[exact_n] = entries[i].pid;
                snprintf(exact_desc[exact_n], sizeof(exact_desc[exact_n]),
                         "pid=%d exec=%s app=%s bid=%s",
                         (int)entries[i].pid, exec_name, app_dir, bid[0] ? bid : "-");
            }
            exact_n++;
        } else if (jp_ci_contains(exec_name, query) ||
                   jp_ci_contains(app_dir, query) ||
                   (bid[0] != '\0' && jp_ci_contains(bid, query))) {
            if (sub_n < 32) {
                sub_pids[sub_n] = entries[i].pid;
                snprintf(sub_desc[sub_n], sizeof(sub_desc[sub_n]),
                         "pid=%d exec=%s app=%s bid=%s",
                         (int)entries[i].pid, exec_name, app_dir, bid[0] ? bid : "-");
            }
            sub_n++;
        }
    }
    free(entries);

    if (exact_n == 1) {
        *pid_out = exact_pids[0];
        return 0;
    }
    if (exact_n > 1) {
        fprintf(stderr, "ERROR: --app '%s' matched %zu processes (ambiguous, use --pid):\n", query, exact_n);
        for (size_t i = 0; i < exact_n && i < 32; i++) {
            fprintf(stderr, "  %s\n", exact_desc[i]);
        }
        return -1;
    }
    if (sub_n == 1) {
        *pid_out = sub_pids[0];
        return 0;
    }
    if (sub_n > 1) {
        fprintf(stderr, "ERROR: --app '%s' matched %zu processes (ambiguous, use --pid):\n", query, sub_n);
        for (size_t i = 0; i < sub_n && i < 32; i++) {
            fprintf(stderr, "  %s\n", sub_desc[i]);
        }
        return -1;
    }
    fprintf(stderr, "ERROR: --app '%s' matched 0 running user apps (try --list)\n", query);
    return -1;
}

/* ---- Main probe lifecycle ---- */
int main(int argc, const char *argv[]) {
    @autoreleasepool {
        jp_rbs_opts_t opts;
        char err_buf[256];
        if (jp_rbs_parse_args(argc, argv, &opts, err_buf, sizeof(err_buf)) != 0) {
            fprintf(stderr, "ERROR: %s\n", err_buf);
            jp_print_usage(argc > 0 ? argv[0] : "jp_rbs_probe");
            return 2;
        }
        if (opts.show_help) {
            jp_print_usage(argc > 0 ? argv[0] : "jp_rbs_probe");
            return 0;
        }

        jp_install_signals();

        jp_rbs_rt_t rt;
        char dl_err[256];
        if (jp_rbs_init(&rt, dl_err, sizeof(dl_err)) != 0) {
            fprintf(stderr, "RBS_DLOPEN_ERR err=\"%s\"\n", dl_err);
            return 1;
        }

        if (opts.list_apps) {
            return jp_do_list(&rt);
        }

        int pressure = -1, pressure_err = 0;
        int pressure_rc = jp_read_pressure_level(&pressure, &pressure_err);

        printf("PROBE_START uid=%u euid=%u mode=%s pulse=%s dur=%ds post=%ds pressure=%d\n",
               (unsigned)getuid(), (unsigned)geteuid(),
               jp_rbs_mode_str(opts.mode), jp_rbs_pulse_str(opts.pulse_kind),
               opts.duration_sec, opts.post_sec, pressure);
        if (pressure_rc != 0) {
            printf("PRESSURE_READ_WARN errno=%d (wake modes fail-closed)\n", pressure_err);
        }
        jp_rbs_log_meta(&rt);

        int32_t target_pid = opts.pid;
        if (!opts.has_pid) {
            if (jp_resolve_app_target(opts.app_query, &target_pid) != 0) {
                return 2;
            }
        }

        jp_proc_identity_t ident;
        if (jp_capture_identity(target_pid, &ident) != 0) {
            fprintf(stderr, "ERROR: cannot read identity/path for pid=%d (errno=%d)\n",
                    (int)target_pid, errno);
            return 2;
        }

        memorystatus_priority_entry_t pre_entry;
        int pe_err = 0;
        if (jp_read_priority_entry(target_pid, &pre_entry, &pe_err) != 0) {
            fprintf(stderr, "ERROR: MEMORYSTATUS_CMD_GET_PRIORITY_LIST failed for pid=%d (errno=%d)\n",
                    (int)target_pid, pe_err);
            return 2;
        }

        jp_rbs_memlimit_props_t pre_ml;
        int ml_err = 0;
        int pre_ml_ok = (jp_read_memlimit(target_pid, &pre_ml, &ml_err) == 0);

        uint64_t fp0_bytes = 0, cpu0_raw = 0;
        int ru_ok = (jp_read_rusage(target_pid, &fp0_bytes, &cpu0_raw) == 0);
        double fp_pre = ru_ok ? ((double)fp0_bytes / (1024.0 * 1024.0)) : -1.0;

        char rbs_desc[256];
        unsigned int rbs_ts_pre = jp_query_rbs_state(&rt, target_pid, rbs_desc, sizeof(rbs_desc));
        char st_buf[64];
        jp_rbs_fmt_state_flags(pre_entry.state, st_buf, sizeof(st_buf));

        printf("T_PRE pid=%d path=%s bid=%s band=%d %s rbs_ts=%u rbs_desc=\"%s\" "
               "act=%d/0x%x inact=%d/0x%x fp=%.1fMB pressure=%d\n",
               (int)target_pid, ident.path, ident.bundle_id[0] ? ident.bundle_id : "-",
               (int)pre_entry.priority, st_buf, rbs_ts_pre, rbs_desc,
               pre_ml_ok ? pre_ml.memlimit_active : -1,
               pre_ml_ok ? pre_ml.memlimit_active_attr : 0U,
               pre_ml_ok ? pre_ml.memlimit_inactive : -1,
               pre_ml_ok ? pre_ml.memlimit_inactive_attr : 0U,
               fp_pre, pressure);
        fflush(stdout);

        /* Pre-flight 5-layer guard */
        int pressure_for_guard = (pressure_rc == 0) ? pressure : 2;
        int require_susp = opts.allow_running ? 0 : 1;
        jp_rbs_guard_rc_t grc = jp_rbs_guard_check(ident.path, pre_entry.priority,
                                                   pre_entry.state, pressure_for_guard,
                                                   require_susp);

        if (opts.mode == JP_RBS_MODE_INSPECT) {
            if (grc == JP_RBS_GUARD_NON_USER_APP) {
                printf("GUARD_REFUSE rc=%d reason=%s pid=%d path=%s\n",
                       (int)grc, jp_rbs_guard_reason(grc), (int)target_pid, ident.path);
                return 3;
            }
            printf("INSPECT_DONE guard_rc=%d guard_reason=%s (read-only, no assertion acquired)\n",
                   (int)grc, jp_rbs_guard_reason(grc));
            return 0;
        }

        /* Explicit defense-in-depth check against waking truly frozen processes (0x002 without 0x004) */
        if (jp_rbs_is_truly_frozen(pre_entry.state)) {
            grc = JP_RBS_GUARD_FROZEN;
        }
        if (grc != JP_RBS_GUARD_OK) {
            printf("GUARD_REFUSE rc=%d reason=%s pid=%d band=%d state=0x%x pressure=%d\n",
                   (int)grc, jp_rbs_guard_reason(grc), (int)target_pid,
                   (int)pre_entry.priority, pre_entry.state, pressure);
            return 3;
        }

        if (!rt.clsAssertion || !rt.clsTarget || !rt.has_init || !rt.has_acquire || !rt.has_target_pid) {
            fprintf(stderr, "ERROR: required RunningBoardServices classes/selectors unavailable\n");
            return 1;
        }

        id rbsTarget = ((jp_msg_id_int_fn)objc_msgSend)((id)rt.clsTarget,
                                                        @selector(targetWithPid:),
                                                        (int)target_pid);
        if (!rbsTarget) {
            fprintf(stderr, "ERROR: RBSTarget +targetWithPid:%d returned nil\n", (int)target_pid);
            return 1;
        }

        jp_rbs_mode_t modes_to_try[3];
        int mode_count = 0;
        if (opts.mode == JP_RBS_MODE_AUTO) {
            modes_to_try[0] = JP_RBS_MODE_DOMAIN;
            modes_to_try[1] = JP_RBS_MODE_PRIMITIVE;
            modes_to_try[2] = JP_RBS_MODE_LEGACY;
            mode_count = 3;
        } else {
            modes_to_try[0] = opts.mode;
            mode_count = 1;
        }

        id<JPRBSAssertionProto> active_assertion = nil;
        JPRBSObserver *active_obs = nil;
        jp_rbs_mode_t mode_used = JP_RBS_MODE_AUTO;
        int acq_ok = 0;

        for (int mi = 0; mi < mode_count && !g_stop; mi++) {
            jp_rbs_mode_t cur_mode = modes_to_try[mi];
            NSString *attrs_desc = @"";
            NSArray *attrs = jp_build_attrs(&rt, &opts, cur_mode, &attrs_desc);
            if (!attrs) {
                printf("T_TRY mode=%s attrs=\"unavailable\"\n", jp_rbs_mode_str(cur_mode));
                printf("T_ACQ ok=0 dt_ms=0 valid=0 err=\"failed_to_build_attributes\"\n");
                fflush(stdout);
                continue;
            }

            printf("T_TRY mode=%s attrs=\"%s\"\n",
                   jp_rbs_mode_str(cur_mode), [attrs_desc UTF8String]);
            fflush(stdout);

            NSString *expl = [NSString stringWithFormat:@"jp_rbs_probe_%s", jp_rbs_mode_str(cur_mode)];
            id<JPRBSAssertionProto> assertion =
                [(id<JPRBSAssertionProto>)[rt.clsAssertion alloc] initWithExplanation:expl
                                                                               target:rbsTarget
                                                                           attributes:attrs];
            if (!assertion) {
                printf("T_ACQ ok=0 dt_ms=0 valid=0 err=\"initWithExplanation_returned_nil\"\n");
                fflush(stdout);
                continue;
            }

            g_rbs_will_invalidate = 0;
            g_rbs_invalidated = 0;
            JPRBSObserver *obs = nil;
            if (rt.has_add_obs) {
                obs = [[JPRBSObserver alloc] init];
                [assertion addObserver:obs];
            }

            int64_t t_acq0 = jp_monotonic_ms();
            NSError *acqErr = nil;
            BOOL ok = [assertion acquireWithError:&acqErr];
            int64_t dt_ms = jp_monotonic_ms() - t_acq0;
            BOOL isValid = (ok && rt.has_is_valid) ? [assertion isValid] : NO;
            NSString *errStr = ok ? @"none" : jp_format_nserror(acqErr);

            printf("T_ACQ ok=%d dt_ms=%lld valid=%d err=\"%s\"\n",
                   ok ? 1 : 0, (long long)dt_ms, isValid ? 1 : 0, [errStr UTF8String]);
            fflush(stdout);

            if (ok) {
                active_assertion = assertion;
                active_obs = obs;
                mode_used = cur_mode;
                acq_ok = 1;
                break;
            }
            if (obs && rt.has_rem_obs) {
                [assertion removeObserver:obs];
            }
        }

        if (!acq_ok || !active_assertion) {
            printf("SUMMARY mode_used=%s acq_ok=0 woke_susp0=0 act_during_wake=0 "
                   "band_pre=%d band_wake_min=%d band_post=%d "
                   "fp_pre=%.1f fp_min=%.1f fp_post=%.1f drop_mb=0.0 peak_drop_mb=0.0 "
                   "cpu_ms=0 susp_back_s=-1.0 overrides=0 restore_ok=-1\n",
                   jp_rbs_mode_str(opts.mode),
                   (int)pre_entry.priority, (int)pre_entry.priority, (int)pre_entry.priority,
                   fp_pre, fp_pre, fp_pre);
            return 4;
        }

        /* ---- Active observation window (500ms ticks) ---- */
        int64_t t_win0 = jp_monotonic_ms();
        int woke_susp0 = 0;
        int act_during_wake = 0;
        int32_t band_wake_min = pre_entry.priority;
        double fp_min = fp_pre;
        double fp_last = fp_pre;
        int32_t band_last = pre_entry.priority;
        uint64_t cpu_last_raw = cpu0_raw;

        int pulse_applied = 0;
        int pulse_needs_restore = 0;
        int pulse_skipped = 0;
        jp_rbs_memlimit_props_t pulse_orig_props;
        jp_rbs_memlimit_props_t pulse_planned_props;
        jp_rbs_memlimit_props_t pulse_last_override;
        memset(&pulse_orig_props, 0, sizeof(pulse_orig_props));
        memset(&pulse_planned_props, 0, sizeof(pulse_planned_props));
        memset(&pulse_last_override, 0, sizeof(pulse_last_override));
        uint64_t pulse_L = 0ULL;
        int64_t pulse_set_ms = 0;
        int64_t pulse_last_drop_ms = 0;
        double pulse_best_fp = fp_pre;
        int pulse_saw_drop = 0;
        int wake_rbs_logged = 0;
        int overrides = 0;
        int tick_idx = 0;

        while (!g_stop) {
            tick_idx++;
            int64_t target_ms = (int64_t)tick_idx * 500LL;
            if (target_ms > (int64_t)opts.duration_sec * 1000LL) {
                break;
            }
            int64_t now_ms = jp_monotonic_ms();
            int64_t wait_ms = (t_win0 + target_ms) - now_ms;
            if (wait_ms > 0) {
                jp_sleep_interruptible_ms(wait_ms);
            }
            if (g_stop) {
                break;
            }

            int64_t elapsed_ms = jp_monotonic_ms() - t_win0;
            double t_sec = (double)elapsed_ms / 1000.0;

            if (!jp_verify_identity(&ident)) {
                printf("ABORT_PROC_GONE t=%.1fs pid=%d\n", t_sec, (int)target_pid);
                fflush(stdout);
                break;
            }

            memorystatus_priority_entry_t cur_entry;
            if (jp_read_priority_entry(target_pid, &cur_entry, NULL) != 0) {
                printf("ABORT_PROC_GONE t=%.1fs pid=%d reason=priority_read_failed\n",
                       t_sec, (int)target_pid);
                fflush(stdout);
                break;
            }

            jp_rbs_memlimit_props_t cur_ml;
            int cur_ml_ok = (jp_read_memlimit(target_pid, &cur_ml, NULL) == 0);

            uint64_t cur_fp_bytes = 0, cur_cpu_raw = cpu_last_raw;
            double cur_fp = fp_last;
            if (jp_read_rusage(target_pid, &cur_fp_bytes, &cur_cpu_raw) == 0) {
                cur_fp = (double)cur_fp_bytes / (1024.0 * 1024.0);
                fp_last = cur_fp;
                cpu_last_raw = cur_cpu_raw;
                if (fp_min < 0.0 || cur_fp < fp_min) {
                    fp_min = cur_fp;
                }
            }

            band_last = cur_entry.priority;
            if (cur_entry.priority < band_wake_min) {
                band_wake_min = cur_entry.priority;
            }
            unsigned int s_bit   = (cur_entry.state & JP_RBS_MEMSTAT_SUSPENDED)  ? 1U : 0U;
            unsigned int f_bit   = (cur_entry.state & JP_RBS_MEMSTAT_FROZEN)     ? 1U : 0U;
            unsigned int t_bit   = (cur_entry.state & JP_RBS_MEMSTAT_WAS_THAWED) ? 1U : 0U;
            unsigned int a_bit   = (cur_entry.state & JP_RBS_MEMSTAT_ASSERTION)  ? 1U : 0U;
            unsigned int act_bit = (cur_entry.state & JP_RBS_MEMSTAT_ACTIVE)     ? 1U : 0U;
            if (s_bit == 0U) woke_susp0 = 1;
            if (act_bit != 0U) act_during_wake = 1;

            char wake_rbs_desc[256];
            int want_wake_rbs = (!wake_rbs_logged &&
                                 (s_bit == 0U || tick_idx >= 3 || tick_idx == opts.duration_sec * 2));
            unsigned int rbs_ts = jp_query_rbs_state(&rt, target_pid,
                                                     want_wake_rbs ? wake_rbs_desc : NULL,
                                                     want_wake_rbs ? sizeof(wake_rbs_desc) : 0);
            int valid_now = rt.has_is_valid ? ([active_assertion isValid] ? 1 : 0) : 1;
            uint64_t dcpu_ms = jp_calc_cpu_ms(cpu0_raw, cpu_last_raw);

            printf("TICK t=%.1fs band=%d S=%u F=%u T=%u A=%u ACT=%u rbs_ts=%u "
                   "act=%d/0x%x inact=%d/0x%x fp=%.1fMB dfp=%+.1fMB dcpu=%llums valid=%d\n",
                   t_sec, (int)cur_entry.priority, s_bit, f_bit, t_bit, a_bit, act_bit, rbs_ts,
                   cur_ml_ok ? cur_ml.memlimit_active : -1,
                   cur_ml_ok ? cur_ml.memlimit_active_attr : 0U,
                   cur_ml_ok ? cur_ml.memlimit_inactive : -1,
                   cur_ml_ok ? cur_ml.memlimit_inactive_attr : 0U,
                   cur_fp, (fp_pre >= 0.0) ? (cur_fp - fp_pre) : 0.0,
                   (unsigned long long)dcpu_ms, valid_now);
            if (want_wake_rbs) {
                printf("T_WAKE_RBS t=%.1fs rbs_ts=%u rbs_desc=\"%s\"\n",
                       t_sec, rbs_ts, wake_rbs_desc);
                wake_rbs_logged = 1;
            }
            fflush(stdout);

            /* Foreground abort check */
            if (cur_entry.priority >= JP_RBS_BAND_FOREGROUND) {
                printf("ABORT_FOREGROUND t=%.1fs pid=%d band=%d\n",
                       t_sec, (int)target_pid, (int)cur_entry.priority);
                fflush(stdout);
                break;
            }
            if (jp_rbs_is_truly_frozen(cur_entry.state)) {
                printf("ABORT_FROZEN t=%.1fs pid=%d state=0x%x\n",
                       t_sec, (int)target_pid, cur_entry.state);
                fflush(stdout);
                break;
            }

            /* Optional Phase 2 non-fatal memlimit pulse */
            if (opts.pulse_kind != JP_RBS_PULSE_NONE) {
                if (!pulse_applied && !pulse_skipped) {
                    if (s_bit == 0U && cur_ml_ok && cur_fp_bytes > 0ULL) {
                        uint64_t fp_ceil_mb = (cur_fp_bytes + 1048575ULL) / 1048576ULL;
                        pulse_orig_props = cur_ml;
                        if (jp_rbs_plan_memlimit(&pulse_orig_props, fp_ceil_mb,
                                                 (int)opts.pulse_kind,
                                                 &pulse_planned_props, &pulse_L) != 0) {
                            printf("PULSE_SKIP_PLAN_REJECT t=%.1fs fp=%.1fMB act=%d/0x%x inact=%d/0x%x\n",
                                   t_sec, cur_fp, cur_ml.memlimit_active, cur_ml.memlimit_active_attr,
                                   cur_ml.memlimit_inactive, cur_ml.memlimit_inactive_attr);
                            fflush(stdout);
                            pulse_skipped = 1;
                        } else {
                            int set_err = 0;
                            int set_rc = jp_write_memlimit(target_pid, &pulse_planned_props, &set_err);
                            jp_rbs_memlimit_props_t rb;
                            int rb_ok = 0;
                            if (set_rc == 0) {
                                pulse_needs_restore = 1;
                                if (jp_read_memlimit(target_pid, &rb, NULL) == 0) {
                                    rb_ok = jp_rbs_verify_memlimit_readback(&pulse_planned_props, &rb,
                                                                            (int)opts.pulse_kind);
                                }
                            }
                            printf("PULSE_SET kind=%s fp0=%.1fMB L=%lluMB set_rc=%d errno=%d readback_ok=%d\n",
                                   jp_rbs_pulse_str(opts.pulse_kind), cur_fp,
                                   (unsigned long long)pulse_L, set_rc, set_err, rb_ok);
                            fflush(stdout);
                            if (set_rc != 0 || !rb_ok) {
                                printf("ABORT_PULSE_READBACK_FAIL t=%.1fs set_rc=%d readback_ok=%d\n",
                                       t_sec, set_rc, rb_ok);
                                fflush(stdout);
                                break;
                            }
                            pulse_applied = 1;
                            pulse_last_override = pulse_planned_props;
                            pulse_set_ms = elapsed_ms;
                            pulse_last_drop_ms = elapsed_ms;
                            pulse_best_fp = cur_fp;
                            pulse_saw_drop = 0;
                        }
                    } else if (elapsed_ms >= 1500LL) {
                        printf("PULSE_SKIP_STILL_SUSPENDED t=%.1fs pid=%d state=0x%x\n",
                               t_sec, (int)target_pid, cur_entry.state);
                        fflush(stdout);
                        pulse_skipped = 1;
                    }
                } else if (pulse_applied) {
                    /* Hard 95% guard abort */
                    if (cur_fp * 100.0 >= (double)JP_RBS_PULSE_GUARD_PCT * (double)pulse_L) {
                        printf("ABORT_PULSE_GUARD95 t=%.1fs fp=%.1fMB L=%lluMB\n",
                               t_sec, cur_fp, (unsigned long long)pulse_L);
                        fflush(stdout);
                        break;
                    }
                    /* Observe system memlimit overrides without fighting runningboardd */
                    if (cur_ml_ok &&
                        !jp_rbs_memlimit_props_equal(&cur_ml, &pulse_planned_props) &&
                        !jp_rbs_memlimit_props_equal(&cur_ml, &pulse_last_override)) {
                        overrides++;
                        pulse_last_override = cur_ml;
                        printf("PULSE_OVERRIDE t=%.1fs act=%d/0x%x inact=%d/0x%x band=%d\n",
                               t_sec, cur_ml.memlimit_active, cur_ml.memlimit_active_attr,
                               cur_ml.memlimit_inactive, cur_ml.memlimit_inactive_attr,
                               (int)cur_entry.priority);
                        fflush(stdout);
                    }
                    /* Early stop on target or 2s plateau */
                    if (opts.target_mb > 0 && cur_fp <= (double)opts.target_mb) {
                        printf("PULSE_TARGET_REACHED t=%.1fs fp=%.1fMB target=%dMB\n",
                               t_sec, cur_fp, opts.target_mb);
                        fflush(stdout);
                        break;
                    }
                    if (cur_fp < pulse_best_fp - 1.0) {
                        pulse_best_fp = cur_fp;
                        pulse_last_drop_ms = elapsed_ms;
                        pulse_saw_drop = 1;
                    }
                    if (opts.target_mb == 0) {
                        int64_t since_set_ms = elapsed_ms - pulse_set_ms;
                        int64_t since_drop_ms = elapsed_ms - pulse_last_drop_ms;
                        if ((pulse_saw_drop && since_drop_ms >= 2000LL) ||
                            (!pulse_saw_drop && since_set_ms >= 5000LL)) {
                            printf("PULSE_STABLE_DONE t=%.1fs fp=%.1fMB best=%.1fMB saw_drop=%d\n",
                                   t_sec, cur_fp, pulse_best_fp, pulse_saw_drop);
                            fflush(stdout);
                            break;
                        }
                    }
                }
            }

            if (!valid_now || g_rbs_invalidated) {
                printf("ASSERTION_INVALIDATED_EARLY t=%.1fs valid=%d obs_inv=%d will_inv=%d\n",
                       t_sec, valid_now, (int)g_rbs_invalidated, (int)g_rbs_will_invalidate);
                fflush(stdout);
                break;
            }
        }

        /* ---- Unconditional teardown Step 1: Restore memlimit ---- */
        int restore_ok = -1;
        if (pulse_needs_restore) {
            if (jp_verify_identity(&ident)) {
                int rerr = 0;
                int rrc = jp_write_memlimit(target_pid, &pulse_orig_props, &rerr);
                jp_rbs_memlimit_props_t rb;
                int eq = 0;
                if (rrc == 0 && jp_read_memlimit(target_pid, &rb, NULL) == 0) {
                    eq = jp_rbs_memlimit_props_equal(&rb, &pulse_orig_props);
                }
                restore_ok = (rrc == 0 && eq) ? 1 : 0;
                printf("MEMLIMIT_RESTORE ok=%d set_rc=%d errno=%d act=%d/0x%x inact=%d/0x%x\n",
                       restore_ok, rrc, rerr,
                       pulse_orig_props.memlimit_active, pulse_orig_props.memlimit_active_attr,
                       pulse_orig_props.memlimit_inactive, pulse_orig_props.memlimit_inactive_attr);
            } else {
                restore_ok = 0;
                printf("MEMLIMIT_RESTORE ok=0 reason=proc_gone\n");
            }
            fflush(stdout);
        }

        /* ---- Unconditional teardown Step 2: Invalidate assertion ---- */
        {
            int64_t t_inv0 = jp_monotonic_ms();
            NSError *invErr = nil;
            BOOL invOk = NO;
            if (rt.has_inv_sync) {
                invOk = [active_assertion invalidateSyncWithError:&invErr];
            } else if (rt.has_inv) {
                [active_assertion invalidate];
                invOk = YES;
            }
            int64_t inv_dt = jp_monotonic_ms() - t_inv0;
            NSString *invErrStr = invOk ? @"none" : jp_format_nserror(invErr);
            printf("T_INV ok=%d dt_ms=%lld err=\"%s\"\n",
                   invOk ? 1 : 0, (long long)inv_dt, [invErrStr UTF8String]);
            fflush(stdout);
            if (active_obs && rt.has_rem_obs) {
                [active_assertion removeObserver:active_obs];
            }
        }

        /* ---- Unconditional teardown Step 3: Post-invalidation observation ---- */
        double susp_back_s = -1.0;
        double fp_post = fp_last;
        int32_t band_post = band_last;

        if (!g_stop && opts.post_sec > 0) {
            int64_t t_post0 = jp_monotonic_ms();
            int post_ticks = opts.post_sec * 2;
            for (int pi = 1; pi <= post_ticks && !g_stop; pi++) {
                int64_t target_ms = (int64_t)pi * 500LL;
                int64_t wait_ms = (t_post0 + target_ms) - jp_monotonic_ms();
                if (wait_ms > 0) {
                    jp_sleep_interruptible_ms(wait_ms);
                }
                if (g_stop) break;

                double pt = (double)(jp_monotonic_ms() - t_post0) / 1000.0;
                if (!jp_verify_identity(&ident)) {
                    printf("POST t=+%.1fs PROC_GONE pid=%d\n", pt, (int)target_pid);
                    fflush(stdout);
                    break;
                }

                memorystatus_priority_entry_t pe;
                if (jp_read_priority_entry(target_pid, &pe, NULL) != 0) {
                    printf("POST t=+%.1fs PROC_GONE pid=%d\n", pt, (int)target_pid);
                    fflush(stdout);
                    break;
                }
                jp_rbs_memlimit_props_t pml;
                int pml_ok = (jp_read_memlimit(target_pid, &pml, NULL) == 0);

                uint64_t pfp_b = 0, pcpu = cpu_last_raw;
                if (jp_read_rusage(target_pid, &pfp_b, &pcpu) == 0) {
                    fp_post = (double)pfp_b / (1024.0 * 1024.0);
                    cpu_last_raw = pcpu;
                    if (fp_min < 0.0 || fp_post < fp_min) {
                        fp_min = fp_post;
                    }
                }
                band_post = pe.priority;
                unsigned int ps     = (pe.state & JP_RBS_MEMSTAT_SUSPENDED)  ? 1U : 0U;
                unsigned int pf     = (pe.state & JP_RBS_MEMSTAT_FROZEN)     ? 1U : 0U;
                unsigned int pt_bit = (pe.state & JP_RBS_MEMSTAT_WAS_THAWED) ? 1U : 0U;
                unsigned int pa     = (pe.state & JP_RBS_MEMSTAT_ASSERTION)  ? 1U : 0U;
                unsigned int pact   = (pe.state & JP_RBS_MEMSTAT_ACTIVE)     ? 1U : 0U;
                if (ps == 1U && susp_back_s < 0.0) {
                    susp_back_s = pt;
                }

                unsigned int prbs = jp_query_rbs_state(&rt, target_pid, NULL, 0);
                uint64_t pcpu_ms = jp_calc_cpu_ms(cpu0_raw, cpu_last_raw);

                printf("POST t=+%.1fs band=%d S=%u F=%u T=%u A=%u ACT=%u rbs_ts=%u "
                       "act=%d/0x%x inact=%d/0x%x fp=%.1fMB dfp=%+.1fMB dcpu=%llums\n",
                       pt, (int)pe.priority, ps, pf, pt_bit, pa, pact, prbs,
                       pml_ok ? pml.memlimit_active : -1,
                       pml_ok ? pml.memlimit_active_attr : 0U,
                       pml_ok ? pml.memlimit_inactive : -1,
                       pml_ok ? pml.memlimit_inactive_attr : 0U,
                       fp_post, (fp_pre >= 0.0) ? (fp_post - fp_pre) : 0.0,
                       (unsigned long long)pcpu_ms);
                fflush(stdout);
            }
        }

        uint64_t total_cpu_ms = jp_calc_cpu_ms(cpu0_raw, cpu_last_raw);
        double drop_mb = (fp_pre >= 0.0 && fp_post >= 0.0) ? (fp_pre - fp_post) : 0.0;
        double peak_drop_mb = (fp_pre >= 0.0 && fp_min >= 0.0) ? (fp_pre - fp_min) : 0.0;

        printf("SUMMARY mode_used=%s acq_ok=%d woke_susp0=%d act_during_wake=%d "
               "band_pre=%d band_wake_min=%d band_post=%d "
               "fp_pre=%.1f fp_min=%.1f fp_post=%.1f drop_mb=%.1f peak_drop_mb=%.1f "
               "cpu_ms=%llu susp_back_s=%.1f overrides=%d restore_ok=%d\n",
               jp_rbs_mode_str(mode_used), acq_ok, woke_susp0, act_during_wake,
               (int)pre_entry.priority, (int)band_wake_min, (int)band_post,
               fp_pre, fp_min, fp_post, drop_mb, peak_drop_mb,
               (unsigned long long)total_cpu_ms, susp_back_s, overrides, restore_ok);
        fflush(stdout);
        return 0;
    }
}
