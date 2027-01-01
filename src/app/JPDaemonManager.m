#import "JPDaemonManager.h"
#import "JPLaunchDaemonManager.h"
#include <spawn.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <dlfcn.h>
#include <sys/wait.h>
#include <notify.h>

#define POSIX_SPAWN_PERSONA_FLAGS_OVERRIDE 1
extern int posix_spawnattr_set_persona_np(const posix_spawnattr_t *, uid_t, uint32_t);
extern int posix_spawnattr_set_persona_uid_np(const posix_spawnattr_t *, uid_t);
extern int posix_spawnattr_set_persona_gid_np(const posix_spawnattr_t *, uid_t);
extern char **environ;

typedef struct __SecTask *SecTaskRef;
typedef SecTaskRef (*SecTaskCreateFromSelfFunc)(CFAllocatorRef allocator);
typedef CFTypeRef (*SecTaskCopyValueForEntitlementFunc)(SecTaskRef task, CFStringRef entitlement, CFErrorRef *error);

typedef NS_ENUM(NSInteger, JPPersonaEntitlementStatus) {
    JPPersonaEntitlementStatusUnknown = -1,
    JPPersonaEntitlementStatusNo = 0,
    JPPersonaEntitlementStatusYes = 1,
};

static JPPersonaEntitlementStatus JPAppPersonaEntitlementStatus(void) {
    void *secHandle = dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LAZY);
    if (!secHandle) secHandle = RTLD_DEFAULT;
    SecTaskCreateFromSelfFunc taskCreate = (SecTaskCreateFromSelfFunc)dlsym(secHandle, "SecTaskCreateFromSelf");
    SecTaskCopyValueForEntitlementFunc copyEnt = (SecTaskCopyValueForEntitlementFunc)dlsym(secHandle, "SecTaskCopyValueForEntitlement");
    if (!taskCreate || !copyEnt) return JPPersonaEntitlementStatusUnknown;

    SecTaskRef task = taskCreate(NULL);
    if (!task) return JPPersonaEntitlementStatusUnknown;

    CFErrorRef err = NULL;
    CFTypeRef val = copyEnt(task, CFSTR("com.apple.private.persona-mgmt"), &err);
    JPPersonaEntitlementStatus status = JPPersonaEntitlementStatusNo;
    if (val) {
        if (CFGetTypeID(val) == CFBooleanGetTypeID()) {
            status = CFBooleanGetValue((CFBooleanRef)val) ? JPPersonaEntitlementStatusYes : JPPersonaEntitlementStatusNo;
        }
        CFRelease(val);
    }
    if (err) CFRelease(err);
    CFRelease(task);
    return status;
}

static BOOL JPAppHasPersonaEntitlement(void) {
    return JPAppPersonaEntitlementStatus() == JPPersonaEntitlementStatusYes;
}

/*
 * 探测执行辅助函数 (C3)
 * - withPersona: YES 带 persona 99/uid 0/gid 0，NO 不带
 * - sigOut: 记录子进程被信号杀掉时的信号编号 (WIFSIGNALED -> WTERMSIG)
 * - waitpid 遇到 EINTR 自动循环重试 (复审 L2)
 * - 5 秒超时：WNOHANG 轮询，每 100ms 一次；超时发 SIGKILL 并回收，errOut 设为 ETIMEDOUT (预审 L4)
 */
static int JPSpawnProbeCommon(BOOL withPersona, int *exitCodeOut, int *sigOut, int *errOut) {
    NSString *bin = [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"jetpilotd"];
    const char *cpath = bin.fileSystemRepresentation;
    const char *argv[] = { cpath, "--probe", NULL };

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    if (withPersona) {
        posix_spawnattr_set_persona_np(&attr, 99, POSIX_SPAWN_PERSONA_FLAGS_OVERRIDE);
        posix_spawnattr_set_persona_uid_np(&attr, 0);
        posix_spawnattr_set_persona_gid_np(&attr, 0);
    }

    pid_t pid = 0;
    int rc = posix_spawn(&pid, cpath, NULL, &attr, (char **)argv, environ);
    posix_spawnattr_destroy(&attr);

    int exitCode = -1;
    int sig = 0;
    int err = 0;
    if (rc != 0) {
        err = rc;
    } else if (pid > 0) {
        int status = 0;
        BOOL finished = NO;
        // 等待最多 5 秒 (50 次 × 100ms)
        for (int i = 0; i < 50; i++) {
            pid_t wpid;
            do {
                wpid = waitpid(pid, &status, WNOHANG);
            } while (wpid < 0 && errno == EINTR);

            if (wpid == pid) {
                finished = YES;
                if (WIFEXITED(status)) {
                    exitCode = WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    sig = WTERMSIG(status);
                }
                break;
            } else if (wpid < 0) {
                err = errno;
                finished = YES;
                break;
            }
            usleep(100000); // 100 ms
        }

        if (!finished) {
            // 超时：SIGKILL 并 waitpid 回收
            kill(pid, SIGKILL);
            pid_t wpid;
            do {
                wpid = waitpid(pid, &status, 0);
            } while (wpid < 0 && errno == EINTR);
            if (wpid == pid && WIFSIGNALED(status)) {
                sig = WTERMSIG(status);
            }
            err = ETIMEDOUT;
        }
    }
    if (exitCodeOut) *exitCodeOut = exitCode;
    if (sigOut) *sigOut = sig;
    if (errOut) *errOut = err;
    return rc;
}

static int JPSpawnPersonaProbe(int *exitCodeOut, int *sigOut, int *errOut) {
    return JPSpawnProbeCommon(YES, exitCodeOut, sigOut, errOut);
}

static int JPSpawnPlainProbe(int *exitCodeOut, int *sigOut, int *errOut) {
    return JPSpawnProbeCommon(NO, exitCodeOut, sigOut, errOut);
}


static CFAbsoluteTime s_sharedLastSpawnTime = 0;

void JPPokeDaemon(void) {
    (void)notify_post("com.lili.jetpilot.wake");
}

BOOL JPWriteConfigAndPoke(NSString *content, NSError **errorOut) {
    if (!content) return NO;
    BOOL ok = [content writeToFile:kConfig atomically:YES encoding:NSUTF8StringEncoding error:errorOut];
    if (ok) {
        JPPokeDaemon();
    }
    return ok;
}

@implementation JPDaemonManager

+ (JPDaemonState)daemonStateWithLastSpawnTime:(CFAbsoluteTime)lastSpawnTime {
    NSFileManager *fm = NSFileManager.defaultManager;
    if (![fm fileExistsAtPath:kFlag]) return JPDaemonStateStopped;

    CFAbsoluteTime effectiveSpawn = (lastSpawnTime > s_sharedLastSpawnTime) ? lastSpawnTime : s_sharedLastSpawnTime;
    if (effectiveSpawn > 0 && CFAbsoluteTimeGetCurrent() - effectiveSpawn < 10.0)
        return JPDaemonStateRunning;

    NSDate *mtime = [[fm attributesOfItemAtPath:kStatus error:nil] fileModificationDate];
    time_t boot = JPBootTime();
    if (!mtime) return JPDaemonStateDead;
    if (boot > 0 && (time_t)mtime.timeIntervalSince1970 < boot) return JPDaemonStateDead;

    NSString *pidStr = [NSString stringWithContentsOfFile:kPidFile encoding:NSUTF8StringEncoding error:nil];
    pid_t pid = (pid_t)[pidStr intValue];
    if (pid <= 0) return JPDaemonStateDead;
    JPPidCheckResult chk = JPCheckPidJetpilotd(pid, NULL, NULL);
    if (chk == JPPidCheckMatch) return JPDaemonStateRunning;
    if (chk == JPPidCheckNoMatch) return JPDaemonStateDead;
    if (kill(pid, 0) != 0 && errno == ESRCH) return JPDaemonStateDead;
    return JPDaemonStateRunning;
}

+ (int)startDaemonWithLastSpawnTime:(CFAbsoluteTime *)lastSpawnTimeOut {
    NSString *bin = [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"jetpilotd"];
    BOOL handledByLaunchd = NO;
    CFAbsoluteTime launchdSpawnTime = 0;
    int jbRc = [[JPLaunchDaemonManager sharedManager] startManagedDaemonWithBinaryPath:bin
                                                                     lastSpawnTimeOut:&launchdSpawnTime
                                                                           handledOut:&handledByLaunchd];
    if (handledByLaunchd) {
        if (jbRc == 0) {
            s_sharedLastSpawnTime = launchdSpawnTime;
            if (lastSpawnTimeOut) *lastSpawnTimeOut = launchdSpawnTime;
        }
        JPAppLog(@"DAEMON_OP op=start mode=launchd rc=%d pid=0", jbRc);
        return jbRc;
    }

    [@"run" writeToFile:kFlag atomically:YES encoding:NSUTF8StringEncoding error:nil];

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    posix_spawnattr_set_persona_np(&attr, 99, POSIX_SPAWN_PERSONA_FLAGS_OVERRIDE);
    posix_spawnattr_set_persona_uid_np(&attr, 0);
    posix_spawnattr_set_persona_gid_np(&attr, 0);

    pid_t pid = 0;
    const char *argv[] = { bin.fileSystemRepresentation, NULL };
    int rc = posix_spawn(&pid, bin.fileSystemRepresentation, NULL, &attr, (char **)argv, environ);
    posix_spawnattr_destroy(&attr);
    if (rc == 0) {
        CFAbsoluteTime nowSpawn = CFAbsoluteTimeGetCurrent();
        s_sharedLastSpawnTime = nowSpawn;
        if (lastSpawnTimeOut) {
            *lastSpawnTimeOut = nowSpawn;
        }
    }
    JPAppLog(@"DAEMON_OP op=start rc=%d pid=%d", rc, (int)pid);
    return rc;
}

+ (void)stopDaemon {
    s_sharedLastSpawnTime = 0;
    NSString *pidStr = [NSString stringWithContentsOfFile:kPidFile encoding:NSUTF8StringEncoding error:nil];
    pid_t pid = (pid_t)[pidStr intValue];
    int ppRc = 0, ppErr = 0;
    BOOL matched = (pid > 0) ? JPIsPidJetpilotdEx(pid, &ppRc, &ppErr) : NO;
    JPAppLog(@"DAEMON_OP op=stop pid=%d pidpath_rc=%d pidpath_errno=%d match=%d",
             (int)pid, ppRc, ppErr, matched ? 1 : 0);
    BOOL removed = [NSFileManager.defaultManager removeItemAtPath:kFlag error:nil];
    if (removed || ![NSFileManager.defaultManager fileExistsAtPath:kFlag]) {
        JPPokeDaemon();
    }
    [[JPLaunchDaemonManager sharedManager] bootoutIfActiveAsync];
}

+ (void)runProbeDiagnosticsFromViewController:(UIViewController *)vc {
    /*
     * E2-4 --probe 探测模式（仅限手动触发的诊断）
     * 约束：探测只在用户手动点诊断时运行，不进入正常启动流程；
     * 不带 persona 的子进程因为 --probe 会立即退出，不会以 mobile 身份常驻。
     *
     * 判读（写进代码注释，不用实现自动判断）：
     * (a) 返回 EPERM、(b) 成功 → 问题在 persona 这一步；
     * (a)(b) 都返回 EPERM → 内核拒绝执行这个文件；
     * 两者都成功 → 问题在常规启动路径的环境里；
     * persona-mgmt 权限=NO 时，(a) 失败是预期结果，不能读作 persona 这一步有问题；
     * sig=9 一般是被代码签名或系统拒绝执行（未核实），请截图。
     */
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int persona_exit = -1;
        int persona_sig = 0;
        int persona_err = 0;
        int persona_rc = JPSpawnPersonaProbe(&persona_exit, &persona_sig, &persona_err);

        int plain_exit = -1;
        int plain_sig = 0;
        int plain_err = 0;
        int plain_rc = JPSpawnPlainProbe(&plain_exit, &plain_sig, &plain_err);

        JPPersonaEntitlementStatus entStatus = JPAppPersonaEntitlementStatus();
        NSString *entStr = (entStatus == JPPersonaEntitlementStatusYes) ? @"YES"
                         : ((entStatus == JPPersonaEntitlementStatusNo) ? @"NO" : @"UNKNOWN");

        // 记录结论行（E2-4 格式规范，包含 persona_sig= 与 plain_sig=）
        NSLog(@"SPAWN_PROBE persona_rc=%d persona_exit=%d persona_sig=%d persona_err=%d plain_rc=%d plain_exit=%d plain_sig=%d plain_err=%d persona_ent=%@",
              persona_rc, persona_exit, persona_sig, persona_err,
              plain_rc, plain_exit, plain_sig, plain_err, entStr);
        JPAppLog(@"SPAWN_PROBE persona_rc=%d persona_exit=%d persona_sig=%d persona_err=%d plain_rc=%d plain_exit=%d plain_sig=%d plain_err=%d persona_ent=%@",
                 persona_rc, persona_exit, persona_sig, persona_err,
                 plain_rc, plain_exit, plain_sig, plain_err, entStr);

        dispatch_async(dispatch_get_main_queue(), ^{
            if (!vc) return;

            NSString *personaDesc = nil;
            if (persona_rc != 0) {
                personaDesc = [NSString stringWithFormat:@"spawn 失败: %s (rc=%d)", strerror(persona_rc), persona_rc];
            } else if (persona_err == ETIMEDOUT) {
                personaDesc = @"探测超时";
            } else if (persona_err != 0) {
                personaDesc = [NSString stringWithFormat:@"waitpid 失败: %s (errno=%d)", strerror(persona_err), persona_err];
            } else if (persona_sig != 0) {
                personaDesc = [NSString stringWithFormat:@"被信号杀掉 (sig=%d)", persona_sig];
            } else {
                personaDesc = [NSString stringWithFormat:@"正常退出 (exit=%d)", persona_exit];
            }

            NSString *plainDesc = nil;
            if (plain_rc != 0) {
                plainDesc = [NSString stringWithFormat:@"spawn 失败: %s (rc=%d)", strerror(plain_rc), plain_rc];
            } else if (plain_err == ETIMEDOUT) {
                plainDesc = @"探测超时";
            } else if (plain_err != 0) {
                plainDesc = [NSString stringWithFormat:@"waitpid 失败: %s (errno=%d)", strerror(plain_err), plain_err];
            } else if (plain_sig != 0) {
                plainDesc = [NSString stringWithFormat:@"被信号杀掉 (sig=%d)", plain_sig];
            } else {
                plainDesc = [NSString stringWithFormat:@"正常退出 (exit=%d)", plain_exit];
            }

            NSMutableString *interpretRef = [NSMutableString stringWithFormat:
                @"【判读参考】\n"
                @"• (a) EPERM、(b) 成功 → 问题在 persona 这一步\n"
                @"• (a)(b) 都 EPERM → 内核拒绝执行该文件\n"
                @"• 两者都成功 → 问题在常规启动环境\n"
                @"• persona-mgmt 权限=NO 时，(a) 失败是预期结果，不能读作 persona 这一步有问题"];
            BOOL showSigHint = NO;
            if (persona_sig > 0 && !(persona_err == ETIMEDOUT && persona_sig == 9)) {
                showSigHint = YES;
            }
            if (plain_sig > 0 && !(plain_err == ETIMEDOUT && plain_sig == 9)) {
                showSigHint = YES;
            }
            if (showSigHint) {
                [interpretRef appendString:@"\n• sig=9 一般是被代码签名或系统拒绝执行（未核实），请截图"];
            }

            NSString *diagMsg = [NSString stringWithFormat:
                @"SPAWN_PROBE persona_rc=%d plain_rc=%d plain_exit=%d persona_ent=%@ persona_sig=%d plain_sig=%d\n\n"
                @"【探测详情】\n"
                @"a. 带 persona: %@\n"
                @"b. 不带 persona: %@\n"
                @"c. persona-mgmt 权限: %@\n\n"
                @"%@",
                persona_rc, plain_rc, plain_exit, entStr, persona_sig, plain_sig,
                personaDesc,
                plainDesc,
                entStr,
                interpretRef];

            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"进程探测诊断"
                                                                           message:diagMsg
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
            [vc presentViewController:alert animated:YES completion:nil];
        });
    });
}

+ (BOOL)precheckDaemonWithRc:(int *)rcOut exitOut:(int *)exitOut sigOut:(int *)sigOut errOut:(int *)errOut reason:(NSString **)reasonOut {
    /*
     * E2-1 重启前预检（先验后停）
     * 1. jetpilotd 存在且可执行（access(X_OK)）；
     * 2. App 自身持有 persona-mgmt（SecTaskCopyValueForEntitlement）；
     * 3. 带 persona spawn jetpilotd --probe（即 E2-4 (a)），rc 为 0 且退出码为 0 才允许停旧进程。
     */
    NSString *bin = [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"jetpilotd"];
    const char *cpath = bin.fileSystemRepresentation;

    // 1. jetpilotd 存在且可执行（access(X_OK)）
    if (access(cpath, X_OK) != 0) {
        int e = errno;
        if (rcOut) *rcOut = -1;
        if (exitOut) *exitOut = -1;
        if (sigOut) *sigOut = 0;
        if (errOut) *errOut = e;
        if (reasonOut) *reasonOut = [NSString stringWithFormat:@"jetpilotd 不存在或不可执行 (access X_OK 失败: %s)", strerror(e)];
        return NO;
    }

    // 2. App 自身持有 persona-mgmt（SecTaskCopyValueForEntitlement）
    // 复审 L1: 缺少权限时 errOut 设为 0，不再编造 EPERM
    // 预审 L6: dlsym 取不到符号时改记为无法判断权限，跳过此步继续做第 3 步 probe
    JPPersonaEntitlementStatus entStatus = JPAppPersonaEntitlementStatus();
    if (entStatus == JPPersonaEntitlementStatusNo) {
        if (rcOut) *rcOut = -1;
        if (exitOut) *exitOut = -1;
        if (sigOut) *sigOut = 0;
        if (errOut) *errOut = 0;
        if (reasonOut) *reasonOut = @"App 缺少 com.apple.private.persona-mgmt 权限";
        return NO;
    }

    // 3. 带 persona spawn jetpilotd --probe (E2-4 a)
    int probe_exit = -1;
    int probe_sig = 0;
    int probe_err = 0;
    int probe_rc = JPSpawnPersonaProbe(&probe_exit, &probe_sig, &probe_err);
    if (probe_rc != 0) {
        if (rcOut) *rcOut = probe_rc;
        if (exitOut) *exitOut = -1;
        if (sigOut) *sigOut = 0;
        if (errOut) *errOut = (probe_err != 0) ? probe_err : probe_rc;
        if (reasonOut) *reasonOut = [NSString stringWithFormat:@"带 persona 探测 spawn 失败: %s", strerror(probe_rc)];
        return NO;
    }

    if (probe_err == ETIMEDOUT) {
        if (rcOut) *rcOut = 0;
        if (exitOut) *exitOut = -1;
        if (sigOut) *sigOut = probe_sig;
        if (errOut) *errOut = ETIMEDOUT;
        if (reasonOut) *reasonOut = @"探测超时";
        return NO;
    }

    if (probe_err != 0) {
        if (rcOut) *rcOut = 0;
        if (exitOut) *exitOut = probe_exit;
        if (sigOut) *sigOut = probe_sig;
        if (errOut) *errOut = probe_err;
        if (reasonOut) *reasonOut = [NSString stringWithFormat:@"带 persona 探测 waitpid 失败: %s", strerror(probe_err)];
        return NO;
    }

    if (probe_sig != 0) {
        if (rcOut) *rcOut = 0;
        if (exitOut) *exitOut = -1;
        if (sigOut) *sigOut = probe_sig;
        if (errOut) *errOut = 0;
        if (reasonOut) *reasonOut = [NSString stringWithFormat:@"带 persona 探测被信号杀掉: sig=%d", probe_sig];
        return NO;
    }

    if (probe_exit != 0) {
        if (rcOut) *rcOut = 0;
        if (exitOut) *exitOut = probe_exit;
        if (sigOut) *sigOut = 0;
        if (errOut) *errOut = 0;
        if (reasonOut) *reasonOut = [NSString stringWithFormat:@"带 persona 探测退出码非 0: %d", probe_exit];
        return NO;
    }

    if (rcOut) *rcOut = 0;
    if (exitOut) *exitOut = 0;
    if (sigOut) *sigOut = 0;
    if (errOut) *errOut = 0;
    if (reasonOut) *reasonOut = nil;
    return YES;
}

+ (void)precheckDaemonAsyncWithCompletion:(void (^)(BOOL passed, int rc, int exitCode, int sig, int err, NSString *reason))completion {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int pre_rc = 0, pre_exit = 0, pre_sig = 0, pre_errno = 0;
        NSString *pre_reason = nil;
        BOOL ok = [self precheckDaemonWithRc:&pre_rc exitOut:&pre_exit sigOut:&pre_sig errOut:&pre_errno reason:&pre_reason];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) {
                completion(ok, pre_rc, pre_exit, pre_sig, pre_errno, pre_reason);
            }
        });
    });
}

+ (void)handleSpawnFailure:(int)rc fromViewController:(UIViewController *)vc {
    /*
     * E2-1 第 3 条: spawn 失败时（正常启动/重启路径），弹窗与日志写出：
     * rc 与 strerror、二进制路径、存在与否、mode、大小、App 是否持有 persona-mgmt。
     * 并在日志里加一行结论。
     * 第 4 条约束: 不允许失败后改成不带 persona 再拉一次（那样会以 mobile 身份运行，权限全失，属于静默降级）。
     */
    NSString *bin = [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"jetpilotd"];
    const char *cpath = bin.fileSystemRepresentation;

    struct stat st;
    memset(&st, 0, sizeof(st));
    int stat_rc = stat(cpath, &st);
    BOOL exists = (stat_rc == 0);
    mode_t mode = exists ? st.st_mode : 0;
    off_t size = exists ? st.st_size : 0;
    BOOL persona_ent = JPAppHasPersonaEntitlement();

    NSLog(@"SPAWN_FAIL rc=%d errno=%d bin=%s exists=%d mode=0%o size=%lld persona_ent=%d",
          rc, rc, cpath, (int)exists, (unsigned int)(mode & 07777), (long long)size, (int)(persona_ent ? 1 : 0));
    JPAppLog(@"SPAWN_ERR rc=%d exists=%d mode=0%o size=%lld persona_ent=%d",
             rc, (int)exists, (unsigned int)(mode & 07777), (long long)size, (int)(persona_ent ? 1 : 0));

    if (vc) {
        NSString *msg = [NSString stringWithFormat:
            @"posix_spawn 失败 (rc=%d: %s)\n\n"
            @"二进制路径: %@\n"
            @"文件存在: %@\n"
            @"权限 mode: 0%o\n"
            @"文件大小: %lld 字节\n"
            @"persona-mgmt 权限: %@",
            rc, strerror(rc),
            bin,
            exists ? @"YES" : @"NO",
            (unsigned int)(mode & 07777),
            (long long)size,
            persona_ent ? @"YES" : @"NO"];

        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"启动失败"
                                                                       message:msg
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [vc presentViewController:alert animated:YES completion:nil];
    }
}

@end


#pragma mark - Matching Helpers & Jetsam Models

static BOOL FragmentMatchesProcessName(NSString *frag, NSString *procName) {
    if (frag.length == 0 || procName.length == 0) return NO;
    NSString *clean = frag;
    if ([clean hasSuffix:@"/"]) clean = [clean substringToIndex:clean.length - 1];
    if ([clean.pathExtension caseInsensitiveCompare:@"app"] == NSOrderedSame)
        clean = [clean stringByDeletingPathExtension];
    if (clean.length < 3) return NO;   // 太短的片段不参与匹配，避免误判
    return [procName rangeOfString:clean options:NSCaseInsensitiveSearch].location != NSNotFound;
}

// 真机待测：Reynard 的扩展子进程在 JetsamEvent 里的 name 可能不带 "Reynard"，
// 装好后看一份真实日志，必要时给规则加别名。

NSString *ResolveDisplayNameHelper(NSString *frag, NSArray<JPInstalledApp *> *apps) {
    if (!frag || frag.length == 0) return @"";
    NSString *resolved = nil;
    if ([frag hasPrefix:@"bid:"]) {
        NSString *targetBid = [frag substringFromIndex:4];
        for (JPInstalledApp *app in apps) {
            if (app.bundleId.length > 0 && [app.bundleId isEqualToString:targetBid]) {
                resolved = app.displayName;
                break;
            }
        }
    } else {
        for (JPInstalledApp *app in apps) {
            if ([frag containsString:app.bundleName] || [app.bundleName containsString:frag]) {
                resolved = app.displayName;
                break;
            }
        }
    }
    if (resolved.length > 0) {
        if ([frag containsString:@"PushBundle"]) {
            return [NSString stringWithFormat:@"%@（网页 App 推送）", resolved];
        }
        return resolved;
    }
    return frag;
}

static BOOL RuleMatchesProcess(JPRule *rule, NSString *procName, NSArray<JPInstalledApp *> *apps) {
    if (!rule || !procName || procName.length == 0) return NO;
    if ([rule.pathFragment hasPrefix:@"bid:"]) {
        NSString *targetBid = [rule.pathFragment substringFromIndex:4];
        if (apps) {
            for (JPInstalledApp *app in apps) {
                if (app.bundleId.length > 0 && [app.bundleId isEqualToString:targetBid]) {
                    if ([procName localizedCaseInsensitiveCompare:app.bundleId] == NSOrderedSame) return YES;
                    if (app.displayName.length > 0 && [procName localizedCaseInsensitiveCompare:app.displayName] == NSOrderedSame) return YES;
                    if (FragmentMatchesProcessName(app.bundleName, procName)) return YES;
                    break;
                }
            }
        }
        return NO;
    }
    if (FragmentMatchesProcessName(rule.pathFragment, procName)) return YES;
    if (apps) {
        for (JPInstalledApp *app in apps) {
            if ([rule.pathFragment containsString:app.bundleName] || [app.bundleName containsString:rule.pathFragment]) {
                if (FragmentMatchesProcessName(app.bundleName, procName)) return YES;
                if (app.bundleId.length > 0 && [procName localizedCaseInsensitiveCompare:app.bundleId] == NSOrderedSame) return YES;
                if (app.displayName.length > 0 && [procName localizedCaseInsensitiveCompare:app.displayName] == NSOrderedSame) return YES;
                break;
            }
        }
    }
    return NO;
}


@implementation JPJetsamDaySummary
@end


@implementation JPKilledStatsInfo

+ (JPKilledStatsInfo *)loadStatsForRules:(NSArray<JPRule *> *)rules installedApps:(NSArray<JPInstalledApp *> *)apps {
    JPKilledStatsInfo *result = [JPKilledStatsInfo new];
    result.totalKills = 0;
    result.daySummaries = @[];
    result.skippedFilesCount = 0;
    result.available = NO;

    @try {
        NSFileManager *fm = NSFileManager.defaultManager;
        BOOL isDir = NO;
        if (![fm fileExistsAtPath:kCrashReporterDir isDirectory:&isDir] || !isDir) {
            return result;
        }

        NSError *dirErr = nil;
        NSArray<NSString *> *allFiles = [fm contentsOfDirectoryAtPath:kCrashReporterDir error:&dirErr];
        if (!allFiles) {
            return result;
        }

        result.available = YES;

        if (allFiles.count == 0) {
            return result;
        }

        NSInteger jetsamFilesCount = 0;
        for (NSString *filename in allFiles) {
            if ([filename hasPrefix:@"JetsamEvent-"] && [filename.pathExtension isEqualToString:@"ips"]) {
                jetsamFilesCount++;
            }
        }
        if (jetsamFilesCount == 0) {
            return result;
        }

        NSMutableArray<JPRule *> *protectRules = [NSMutableArray array];
        for (JPRule *r in rules) {
            if (r.type == JPRuleTypeProtect && r.pathFragment.length > 0) {
                [protectRules addObject:r];
            }
        }
        if (protectRules.count == 0) {
            return result;
        }

        NSCalendar *calendar = [NSCalendar currentCalendar];
        NSDate *now = [NSDate date];
        NSDate *startOfToday = nil;
        if (![calendar rangeOfUnit:NSCalendarUnitDay startDate:&startOfToday interval:NULL forDate:now]) {
            startOfToday = now;
        }
        NSDateComponents *sub7Comps = [NSDateComponents new];
        sub7Comps.day = -6;
        NSDate *sevenDaysAgo = [calendar dateByAddingComponents:sub7Comps toDate:startOfToday options:0] ?: [now dateByAddingTimeInterval:-7*86400];

        // Regex for JetsamEvent-YYYY-MM-DD-HHMMSS.ips
        // TODO: [iOS 16.4.1 真机待测] 日志文件名时间提取：文件名通常为 JetsamEvent-YYYY-MM-DD-HHMMSS.ips，部分系统版本可能附带 .synced 或序号后缀。若文件名无法提取时间，跳过并计入 skippedCount；后续可在真机验证后补充从 JSON 头部 timestamp 字段提取备选时间的逻辑。
        static NSRegularExpression *fileRegex = nil;
        static dispatch_once_t onceToken;
        dispatch_once(&onceToken, ^{
            fileRegex = [NSRegularExpression regularExpressionWithPattern:@"^JetsamEvent-(\\d{4})-(\\d{2})-(\\d{2})(?:-(\\d{2})(\\d{2})(\\d{2}))?"
                                                                  options:0
                                                                    error:nil];
        });

        NSArray<NSString *> *weekdayNames = @[@"周日", @"周一", @"周二", @"周三", @"周四", @"周五", @"周六"];

        NSMutableDictionary<NSString *, NSMutableDictionary *> *groups = [NSMutableDictionary dictionary];
        NSInteger totalKills = 0;
        NSInteger skippedCount = 0;

        for (NSString *filename in allFiles) {
            if (![filename hasPrefix:@"JetsamEvent-"] || ![filename.pathExtension isEqualToString:@"ips"]) {
                continue;
            }

            NSTextCheckingResult *match = [fileRegex firstMatchInString:filename options:0 range:NSMakeRange(0, filename.length)];
            NSDate *fileDate = nil;
            NSString *dateKey = nil;
            NSString *dateFormatted = nil;

            if (match && match.numberOfRanges >= 4) {
                NSInteger year = [[filename substringWithRange:[match rangeAtIndex:1]] integerValue];
                NSInteger month = [[filename substringWithRange:[match rangeAtIndex:2]] integerValue];
                NSInteger day = [[filename substringWithRange:[match rangeAtIndex:3]] integerValue];
                NSInteger hour = 0, minute = 0, second = 0;
                if (match.numberOfRanges >= 7 && [match rangeAtIndex:4].location != NSNotFound) {
                    hour = [[filename substringWithRange:[match rangeAtIndex:4]] integerValue];
                    minute = [[filename substringWithRange:[match rangeAtIndex:5]] integerValue];
                    second = [[filename substringWithRange:[match rangeAtIndex:6]] integerValue];
                }

                NSDateComponents *c = [NSDateComponents new];
                c.year = year;
                c.month = month;
                c.day = day;
                c.hour = hour;
                c.minute = minute;
                c.second = second;
                c.timeZone = [NSTimeZone systemTimeZone];
                fileDate = [calendar dateFromComponents:c];

                dateKey = [NSString stringWithFormat:@"%04ld-%02ld-%02ld", (long)year, (long)month, (long)day];

                NSDateComponents *wc = [calendar components:NSCalendarUnitWeekday fromDate:fileDate];
                NSInteger wd = wc.weekday;
                NSString *wdStr = (wd >= 1 && wd <= 7) ? weekdayNames[wd - 1] : @"周日";
                dateFormatted = [NSString stringWithFormat:@"%02ld-%02ld（%@）", (long)month, (long)day, wdStr];
            }

            if (!fileDate || !dateKey) {
                skippedCount++;
                continue;
            }

            if ([fileDate compare:sevenDaysAgo] == NSOrderedAscending) {
                continue;
            }
            if ([fileDate timeIntervalSinceDate:now] > 86400) {
                continue;
            }

            NSString *fullPath = [kCrashReporterDir stringByAppendingPathComponent:filename];
            @try {
                NSError *readErr = nil;
                NSString *fileContent = [NSString stringWithContentsOfFile:fullPath encoding:NSUTF8StringEncoding error:&readErr];
                if (!fileContent || fileContent.length == 0) {
                    skippedCount++;
                    continue;
                }

                NSRange nlRange = [fileContent rangeOfString:@"\n"];
                NSString *jsonBody = nil;
                if (nlRange.location != NSNotFound) {
                    jsonBody = [[fileContent substringFromIndex:nlRange.location + 1] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
                }
                if (!jsonBody || jsonBody.length == 0) {
                    jsonBody = fileContent;
                }

                NSData *jsonData = [jsonBody dataUsingEncoding:NSUTF8StringEncoding];
                if (!jsonData) {
                    skippedCount++;
                    continue;
                }

                NSError *jsonErr = nil;
                id jsonRoot = [NSJSONSerialization JSONObjectWithData:jsonData options:0 error:&jsonErr];
                if (!jsonRoot || ![jsonRoot isKindOfClass:[NSDictionary class]]) {
                    if (jsonBody != fileContent) {
                        jsonRoot = [NSJSONSerialization JSONObjectWithData:[fileContent dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
                    }
                    if (!jsonRoot || ![jsonRoot isKindOfClass:[NSDictionary class]]) {
                        skippedCount++;
                        continue;
                    }
                }

                NSDictionary *rootDict = (NSDictionary *)jsonRoot;

                // TODO: [iOS 16.4.1 真机待测] 进程列表 JSON 键名：标准字段为 "processes"，此处做多字段兼容：依次尝试 "processes"、"processList"、"sortedByResidentSize"、"processes_list"。
                id procs = rootDict[@"processes"];
                if (!procs) procs = rootDict[@"processList"];
                if (!procs) procs = rootDict[@"sortedByResidentSize"];
                if (!procs) procs = rootDict[@"processes_list"];

                if (!procs || ![procs isKindOfClass:[NSArray class]]) {
                    skippedCount++;
                    continue;
                }

                NSArray *procArray = (NSArray *)procs;

                for (id procItem in procArray) {
                    if (![procItem isKindOfClass:[NSDictionary class]]) continue;
                    NSDictionary *pDict = (NSDictionary *)procItem;

                    // TODO: [iOS 16.4.1 真机待测] 进程名称 JSON 键名：标准字段为 "name"，此处做多字段兼容：依次尝试 "name"、"process_name"、"procName"、"proc_name"、"bundleID"、"bundleIdentifier"。
                    NSString *procName = pDict[@"name"];
                    if (![procName isKindOfClass:[NSString class]] || procName.length == 0) procName = pDict[@"process_name"];
                    if (![procName isKindOfClass:[NSString class]] || procName.length == 0) procName = pDict[@"procName"];
                    if (![procName isKindOfClass:[NSString class]] || procName.length == 0) procName = pDict[@"proc_name"];
                    if (![procName isKindOfClass:[NSString class]] || procName.length == 0) procName = pDict[@"bundleID"];
                    if (![procName isKindOfClass:[NSString class]] || procName.length == 0) procName = pDict[@"bundleIdentifier"];

                    if (![procName isKindOfClass:[NSString class]] || procName.length == 0) {
                        continue;
                    }

                    // TODO: [iOS 16.4.1 真机待测] 被杀原因 JSON 键名：iOS Jetsam 日志中仅真正被杀的进程带有 reason 字段（未被杀的存活进程快照无此字段）。此处做多字段兼容：依次尝试 "reason"、"terminationReason"、"exitReason"、"killReason"、"jetsamReason"，并支持字符串或字典类型。
                    id rObj = pDict[@"reason"];
                    if (!rObj) rObj = pDict[@"terminationReason"];
                    if (!rObj) rObj = pDict[@"exitReason"];
                    if (!rObj) rObj = pDict[@"killReason"];
                    if (!rObj) rObj = pDict[@"jetsamReason"];

                    if (!rObj || rObj == [NSNull null]) {
                        continue;
                    }

                    NSString *reasonStr = nil;
                    if ([rObj isKindOfClass:[NSString class]]) {
                        reasonStr = (NSString *)rObj;
                    } else if ([rObj isKindOfClass:[NSDictionary class]]) {
                        reasonStr = rObj[@"type"] ?: rObj[@"name"] ?: [rObj description];
                    } else {
                        reasonStr = [rObj description];
                    }
                    reasonStr = [reasonStr stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
                    if (reasonStr.length == 0) {
                        reasonStr = @"未知原因";
                    }

                    for (JPRule *pRule in protectRules) {
                        if (RuleMatchesProcess(pRule, procName, apps)) {
                            totalKills++;
                            NSString *groupKey = [NSString stringWithFormat:@"%@|%@", dateKey, pRule.pathFragment];
                            NSMutableDictionary *group = groups[groupKey];
                            if (!group) {
                                NSString *dName = pRule.displayName;
                                if (!dName || dName.length == 0) {
                                    dName = ResolveDisplayNameHelper(pRule.pathFragment, apps);
                                }
                                group = [NSMutableDictionary dictionaryWithDictionary:@{
                                    @"dateKey": dateKey,
                                    @"dateFormatted": dateFormatted,
                                    @"pathFragment": pRule.pathFragment,
                                    @"displayName": dName ?: pRule.pathFragment,
                                    @"killCount": @(0),
                                    @"reasons": [NSMutableArray array]
                                }];
                                groups[groupKey] = group;
                            }

                            NSInteger curCount = [group[@"killCount"] integerValue];
                            group[@"killCount"] = @(curCount + 1);
                            [group[@"reasons"] addObject:reasonStr];
                            break;
                        }
                    }
                }
            } @catch (NSException *ex) {
                skippedCount++;
            }
        }

        NSMutableArray<JPJetsamDaySummary *> *summaries = [NSMutableArray array];
        for (NSString *key in groups) {
            NSMutableDictionary *dict = groups[key];
            JPJetsamDaySummary *s = [JPJetsamDaySummary new];
            s.dateKey = dict[@"dateKey"];
            s.dateFormatted = dict[@"dateFormatted"];
            s.pathFragment = dict[@"pathFragment"];
            s.displayName = dict[@"displayName"];
            s.killCount = [dict[@"killCount"] integerValue];

            NSArray<NSString *> *reasons = dict[@"reasons"];
            NSCountedSet *counts = [NSCountedSet setWithArray:reasons];
            NSString *bestReason = @"未知原因";
            NSUInteger maxCount = 0;
            for (NSString *r in counts) {
                NSUInteger c = [counts countForObject:r];
                if (c > maxCount) {
                    maxCount = c;
                    bestReason = r;
                }
            }
            s.primaryReason = bestReason;
            [summaries addObject:s];
        }

        [summaries sortUsingComparator:^NSComparisonResult(JPJetsamDaySummary *a, JPJetsamDaySummary *b) {
            NSComparisonResult r = [b.dateKey compare:a.dateKey];
            if (r != NSOrderedSame) return r;
            if (a.killCount < b.killCount) return NSOrderedDescending;
            if (a.killCount > b.killCount) return NSOrderedAscending;
            return [a.displayName localizedStandardCompare:b.displayName];
        }];

        result.totalKills = totalKills;
        result.daySummaries = [summaries copy];
        result.skippedFilesCount = skippedCount;
    } @catch (NSException *ex) {
        // Complete outer protection
    }
    return result;
}

@end

