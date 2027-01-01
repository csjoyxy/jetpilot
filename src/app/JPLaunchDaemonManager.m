/*
 * JPLaunchDaemonManager.m — 越狱 LaunchDaemon 伴侣控制层实现
 *
 * 严格零 dylib 注入、零 shell 拼接，所有外部工具均经 posix_spawn + persona(uid=0) 执行。
 */

#import "JPLaunchDaemonManager.h"
#import "JPModels.h"
#import "JPDaemonManager.h"
#include "jp_jb_launchd.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define POSIX_SPAWN_PERSONA_FLAGS_OVERRIDE 1
extern int posix_spawnattr_set_persona_np(const posix_spawnattr_t *, uid_t, uint32_t);
extern int posix_spawnattr_set_persona_uid_np(const posix_spawnattr_t *, uid_t);
extern int posix_spawnattr_set_persona_gid_np(const posix_spawnattr_t *, uid_t);
extern char **environ;
extern BOOL JPWaitForDaemonExit(pid_t pid);

NSString *const JPLaunchDaemonStateDidChangeNotification = @"JPLaunchDaemonStateDidChangeNotification";

static const char *const kJPJBServiceTarget = "system/" JP_JB_PLIST_LABEL;
static const double kJPJBProbeTTLSec = 10.0;

static double JPJBMonoNowSec(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static const char *JPJBPlistStateName(JPJBPlistState st) {
    switch (st) {
        case JPJBPlistNotInstalled: return "none";
        case JPJBPlistSynced:       return "synced";
        case JPJBPlistStalePath:    return "stale";
        case JPJBPlistCorrupt:      return "corrupt";
    }
    return "unknown";
}

static const char *JPJBEnvStateName(JPJBEnvState st) {
    switch (st) {
        case JPJBEnvNone:     return "none";
        case JPJBEnvInactive: return "inactive";
        case JPJBEnvActive:   return "active";
    }
    return "unknown";
}

static int JPRunRootTool(const char *path, const char *const argv[],
                         int timeoutMs, int *exitOut, int *sigOut, int *errOut) {
    int exitCode = -1;
    int sig = 0;
    int err = 0;

    if (!path || !path[0] || !argv || !argv[0]) {
        if (exitOut) *exitOut = -1;
        if (sigOut) *sigOut = 0;
        if (errOut) *errOut = EINVAL;
        return EINVAL;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    posix_spawnattr_set_persona_np(&attr, 99, POSIX_SPAWN_PERSONA_FLAGS_OVERRIDE);
    posix_spawnattr_set_persona_uid_np(&attr, 0);
    posix_spawnattr_set_persona_gid_np(&attr, 0);

    pid_t pid = 0;
    int rc = posix_spawn(&pid, path, &actions, &attr, (char *const *)argv, environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);

    if (rc != 0) {
        err = rc;
    } else if (pid > 0) {
        int status = 0;
        BOOL finished = NO;
        int steps = timeoutMs / 50;
        if (steps < 1) steps = 1;
        for (int i = 0; i < steps; i++) {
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
            usleep(50000);
        }

        if (!finished) {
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

    if (exitOut) *exitOut = exitCode;
    if (sigOut) *sigOut = sig;
    if (errOut) *errOut = err;
    return rc;
}

static BOOL JPQueryJobLoaded(const char *launchctlPath) {
    if (!launchctlPath || !launchctlPath[0]) return NO;
    const char *argv[] = { launchctlPath, "print", kJPJBServiceTarget, NULL };
    int ex = -1, sig = 0, err = 0;
    int rc = JPRunRootTool(launchctlPath, argv, 3000, &ex, &sig, &err);
    return (rc == 0 && err == 0 && sig == 0 && ex == 0);
}

static int JPBootoutAndWaitUnloaded(const char *launchctlPath,
                                    int *exitOut, int *sigOut, int *errOut) {
    const char *argv[] = { launchctlPath, "bootout", kJPJBServiceTarget, NULL };
    int ex = -1, sig = 0, err = 0;
    int rc = JPRunRootTool(launchctlPath, argv, 3000, &ex, &sig, &err);
    if (rc == 0 && err == 0 && sig == 0 && ex == 0) {
        /* 轮询最多 1.5s（15 × 100ms）确认服务已彻底注销，避免紧随 bootstrap 报瞬态冲突 */
        for (int i = 0; i < 15; i++) {
            if (!JPQueryJobLoaded(launchctlPath)) break;
            usleep(100000);
        }
    }
    if (exitOut) *exitOut = ex;
    if (sigOut) *sigOut = sig;
    if (errOut) *errOut = err;
    return rc;
}

static int JPBootstrapWithRetry(const char *launchctlPath, const char *plistPath,
                                int *exitOut, int *sigOut, int *errOut) {
    const char *argv[] = { launchctlPath, "bootstrap", "system", plistPath, NULL };
    int ex = -1, sig = 0, err = 0;
    int rc = JPRunRootTool(launchctlPath, argv, 3000, &ex, &sig, &err);
    if (rc == 0 && err == 0 && sig == 0 && ex != 0) {
        if (JPQueryJobLoaded(launchctlPath)) {
            const char *kickArgv[] = { launchctlPath, "kickstart", "-k", kJPJBServiceTarget, NULL };
            ex = -1;
            sig = 0;
            err = 0;
            rc = JPRunRootTool(launchctlPath, kickArgv, 3000, &ex, &sig, &err);
        } else {
            usleep(250000);
            ex = -1;
            sig = 0;
            err = 0;
            rc = JPRunRootTool(launchctlPath, argv, 3000, &ex, &sig, &err);
        }
    }
    if (exitOut) *exitOut = ex;
    if (sigOut) *sigOut = sig;
    if (errOut) *errOut = err;
    return rc;
}

static NSString *JPCurrentDaemonBinaryPath(void) {
    return [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"jetpilotd"];
}

@implementation JPJBLaunchdSnapshot
@end

@interface JPLaunchDaemonManager ()
@property (nonatomic, strong) dispatch_queue_t serialQueue;
@property (nonatomic, strong) JPJBLaunchdSnapshot *snapshotStore;
@property (nonatomic, assign) double lastProbeMono;
@property (nonatomic, assign) BOOL hasLoggedEnvOnce;
@property (nonatomic, assign) JPJBEnvState lastLoggedEnvState;
@end

@implementation JPLaunchDaemonManager

+ (instancetype)sharedManager {
    static JPLaunchDaemonManager *instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        instance = [JPLaunchDaemonManager new];
    });
    return instance;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _serialQueue = dispatch_queue_create("com.lili.jetpilot.jb.launchd", DISPATCH_QUEUE_SERIAL);
        _snapshotStore = [JPJBLaunchdSnapshot new];
        _snapshotStore.envState = JPJBEnvNone;
        _snapshotStore.plistState = JPJBPlistNotInstalled;
        _lastProbeMono = 0.0;
        _hasLoggedEnvOnce = NO;
        _lastLoggedEnvState = JPJBEnvNone;
    }
    return self;
}

- (JPJBLaunchdSnapshot *)cachedSnapshot {
    @synchronized(self) {
        return self.snapshotStore;
    }
}

- (BOOL)snapshot:(JPJBLaunchdSnapshot *)a equalsSnapshot:(JPJBLaunchdSnapshot *)b {
    if (a == b) return YES;
    if (!a || !b) return NO;
    if (a.envState != b.envState) return NO;
    if (a.plistState != b.plistState) return NO;
    if (a.jobLoaded != b.jobLoaded) return NO;
    if (a.isRootHide != b.isRootHide) return NO;
    if (![(a.jbrootPath ?: @"") isEqualToString:(b.jbrootPath ?: @"")]) return NO;
    if (![(a.plistPath ?: @"") isEqualToString:(b.plistPath ?: @"")]) return NO;
    if (![(a.plistProgramPath ?: @"") isEqualToString:(b.plistProgramPath ?: @"")]) return NO;
    return YES;
}

- (void)postStateChangedOnMain {
    dispatch_async(dispatch_get_main_queue(), ^{
        [[NSNotificationCenter defaultCenter] postNotificationName:JPLaunchDaemonStateDidChangeNotification
                                                            object:self];
    });
}

- (void)logAbnormalPlistIfNeeded:(JPJBLaunchdSnapshot *)snap expectedBin:(NSString *)binPath {
    if (!snap) return;
    if (snap.plistState == JPJBPlistStalePath || snap.plistState == JPJBPlistCorrupt) {
        JPAppLog(@"JB_LAUNCHD_PLIST state=%s prog=%@ expect=%@",
                 JPJBPlistStateName(snap.plistState),
                 snap.plistProgramPath ?: @"(none)",
                 binPath ?: @"(none)");
    }
}

/* 必须在 serialQueue 内调用，严禁重入或 dispatch_sync 回主线程 */
- (JPJBLaunchdSnapshot *)probeLockedForce:(BOOL)force currentBin:(NSString *)daemonBin {
    double nowMono = JPJBMonoNowSec();
    JPJBLaunchdSnapshot *prev = [self cachedSnapshot];
    if (!force && self.lastProbeMono > 0.0 && (nowMono - self.lastProbeMono) < kJPJBProbeTTLSec && prev) {
        return prev;
    }

    NSString *binPath = daemonBin.length > 0 ? daemonBin : JPCurrentDaemonBinaryPath();
    jp_jb_layout_t layout;
    int found = (jp_jb_discover_layout(&layout) == 0 && layout.found) ? 1 : 0;

    JPJBLaunchdSnapshot *next = [JPJBLaunchdSnapshot new];
    if (!found) {
        next.envState = JPJBEnvNone;
        next.plistState = JPJBPlistNotInstalled;
        next.jobLoaded = NO;
        next.isRootHide = NO;
    } else {
        next.isRootHide = layout.is_roothide ? YES : NO;
        next.jbrootPath = [NSString stringWithUTF8String:layout.jbroot];
        next.launchctlPath = [NSString stringWithUTF8String:layout.launchctl_path];
        next.plistPath = [NSString stringWithUTF8String:layout.plist_path];

        const char *listArgv[] = { layout.launchctl_path, "list", NULL };
        int pExit = -1, pSig = 0, pErr = 0;
        int pRc = JPRunRootTool(layout.launchctl_path, listArgv, 3000, &pExit, &pSig, &pErr);
        if (pRc == 0 && pErr == 0 && pSig == 0 && pExit == 0) {
            next.envState = JPJBEnvActive;
            next.jobLoaded = JPQueryJobLoaded(layout.launchctl_path);
            char progBuf[1024];
            progBuf[0] = '\0';
            jp_jb_plist_state_t pst = jp_jb_inspect_plist(layout.plist_path,
                                                          binPath.fileSystemRepresentation,
                                                          progBuf, sizeof(progBuf));
            next.plistState = (JPJBPlistState)pst;
            if (progBuf[0] != '\0') {
                next.plistProgramPath = [NSString stringWithUTF8String:progBuf];
            }
        } else {
            next.envState = JPJBEnvInactive;
            next.jobLoaded = NO;
            char progBuf[1024];
            progBuf[0] = '\0';
            jp_jb_plist_state_t pst = jp_jb_inspect_plist(layout.plist_path,
                                                          binPath.fileSystemRepresentation,
                                                          progBuf, sizeof(progBuf));
            next.plistState = (JPJBPlistState)pst;
            if (progBuf[0] != '\0') {
                next.plistProgramPath = [NSString stringWithUTF8String:progBuf];
            }
            if (!self.hasLoggedEnvOnce || self.lastLoggedEnvState != JPJBEnvInactive) {
                JPAppLog(@"JB_LAUNCHD_OP op=probe ok=0 rc=%d exit=%d sig=%d err=%d plist=%s",
                         pRc, pExit, pSig, pErr, JPJBPlistStateName(next.plistState));
            }
        }
    }

    if (!self.hasLoggedEnvOnce || self.lastLoggedEnvState != next.envState) {
        self.hasLoggedEnvOnce = YES;
        self.lastLoggedEnvState = next.envState;
        if (next.envState != JPJBEnvNone) {
            JPAppLog(@"JB_LAUNCHD_ENV state=%s roothide=%d plist=%s loaded=%d",
                     JPJBEnvStateName(next.envState),
                     next.isRootHide ? 1 : 0,
                     JPJBPlistStateName(next.plistState),
                     next.jobLoaded ? 1 : 0);
            [self logAbnormalPlistIfNeeded:next expectedBin:binPath];
        }
    }

    BOOL changed = ![self snapshot:prev equalsSnapshot:next];
    @synchronized(self) {
        self.snapshotStore = next;
    }
    self.lastProbeMono = JPJBMonoNowSec();

    if (changed) {
        [self postStateChangedOnMain];
    }
    return next;
}

- (void)refreshStatusAsyncWithCompletion:(void (^)(JPJBLaunchdSnapshot *snapshot))completion {
    dispatch_async(self.serialQueue, ^{
        JPJBLaunchdSnapshot *snap = [self probeLockedForce:YES currentBin:nil];
        if (completion) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(snap);
            });
        }
    });
}

- (void)installOrSyncAndStart:(BOOL)shouldStart
                   completion:(void (^)(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot))completion {
    dispatch_async(self.serialQueue, ^{
        NSString *bin = JPCurrentDaemonBinaryPath();
        const char *binC = bin.fileSystemRepresentation;
        JPJBLaunchdSnapshot *snap = [self probeLockedForce:YES currentBin:bin];

        void (^finish)(BOOL, NSString *, JPJBLaunchdSnapshot *) = ^(BOOL ok, NSString *errMsg, JPJBLaunchdSnapshot *finalSnap) {
            if (completion) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    completion(ok, errMsg, finalSnap);
                });
            }
        };

        if (snap.envState != JPJBEnvActive || snap.launchctlPath.length == 0 || snap.plistPath.length == 0) {
            NSString *msg = (snap.envState == JPJBEnvInactive)
                ? @"当前未处于越狱激活态，请先激活越狱后再启用或同步 LaunchDaemon 托管。"
                : @"未检测到可用的越狱环境（无 .jbroot-* 或 /var/jb）。";
            finish(NO, msg, snap);
            return;
        }

        const char *launchctlC = snap.launchctlPath.fileSystemRepresentation;
        const char *plistC = snap.plistPath.fileSystemRepresentation;

        if (shouldStart) {
            int preRc = 0, preExit = -1, preSig = 0, preErr = 0;
            NSString *preReason = nil;
            BOOL passed = [JPDaemonManager precheckDaemonWithRc:&preRc
                                                        exitOut:&preExit
                                                         sigOut:&preSig
                                                         errOut:&preErr
                                                         reason:&preReason];
            if (!passed) {
                JPAppLog(@"JB_LAUNCHD_OP op=install ok=0 rc=%d exit=%d sig=%d err=%d plist=%s",
                         preRc, preExit, preSig, preErr, JPJBPlistStateName(snap.plistState));
                NSString *msg = [NSString stringWithFormat:@"守护进程预检未通过，未修改现有运行状态：%@ (rc=%d, exit=%d, sig=%d, err=%d)",
                                 preReason ?: @"未知错误", preRc, preExit, preSig, preErr];
                finish(NO, msg, snap);
                return;
            }
        }

        const char *writeArgv[] = { binC, "--jb-write-plist", plistC, binC, NULL };
        int wExit = -1, wSig = 0, wErr = 0;
        int wRc = JPRunRootTool(binC, writeArgv, 5000, &wExit, &wSig, &wErr);
        BOOL writeOk = (wRc == 0 && wErr == 0 && wSig == 0 && wExit == 0);
        const char *writeOp = shouldStart ? "install" : "sync";

        JPJBLaunchdSnapshot *postWrite = [self probeLockedForce:YES currentBin:bin];
        JPAppLog(@"JB_LAUNCHD_OP op=%s ok=%d rc=%d exit=%d sig=%d err=%d plist=%s",
                 writeOp, writeOk ? 1 : 0, wRc, wExit, wSig, wErr,
                 JPJBPlistStateName(postWrite.plistState));

        if (!writeOk) {
            NSString *msg = [NSString stringWithFormat:@"写入 LaunchDaemon plist 失败 (rc=%d, exit=%d, sig=%d, err=%d)",
                             wRc, wExit, wSig, wErr];
            finish(NO, msg, postWrite);
            return;
        }

        if (!shouldStart) {
            finish(YES, nil, postWrite);
            return;
        }

        if ([JPDaemonManager daemonStateWithLastSpawnTime:0] == JPDaemonStateRunning) {
            NSString *pidStr = [NSString stringWithContentsOfFile:kPidFile encoding:NSUTF8StringEncoding error:nil];
            pid_t oldPid = (pid_t)[pidStr intValue];
            [NSFileManager.defaultManager removeItemAtPath:kFlag error:nil];
            JPPokeDaemon();
            (void)JPBootoutAndWaitUnloaded(launchctlC, NULL, NULL, NULL);
            if (oldPid > 0 && JPCheckPidJetpilotd(oldPid, NULL, NULL) == JPPidCheckMatch) {
                kill(oldPid, SIGTERM);
            }
            BOOL exited = JPWaitForDaemonExit(oldPid);
            if (!exited) {
                [@"run" writeToFile:kFlag atomically:YES encoding:NSUTF8StringEncoding error:nil];
                JPJBLaunchdSnapshot *afterFail = [self probeLockedForce:YES currentBin:bin];
                finish(NO, @"旧守护进程未在超时内退出，已恢复运行标记并保留原进程运行。", afterFail);
                return;
            }
            [NSFileManager.defaultManager removeItemAtPath:kPidFile error:nil];
        }

        [@"run" writeToFile:kFlag atomically:YES encoding:NSUTF8StringEncoding error:nil];
        (void)JPBootoutAndWaitUnloaded(launchctlC, NULL, NULL, NULL);

        int bExit = -1, bSig = 0, bErr = 0;
        int bRc = JPBootstrapWithRetry(launchctlC, plistC, &bExit, &bSig, &bErr);
        BOOL bootOk = (bRc == 0 && bErr == 0 && bSig == 0 && bExit == 0);

        JPJBLaunchdSnapshot *finalSnap = [self probeLockedForce:YES currentBin:bin];
        JPAppLog(@"JB_LAUNCHD_OP op=start ok=%d rc=%d exit=%d sig=%d err=%d plist=%s",
                 bootOk ? 1 : 0, bRc, bExit, bSig, bErr, JPJBPlistStateName(finalSnap.plistState));
        [self logAbnormalPlistIfNeeded:finalSnap expectedBin:bin];

        if (!bootOk) {
            NSString *msg = [NSString stringWithFormat:@"launchctl bootstrap 失败 (rc=%d, exit=%d, sig=%d, err=%d)",
                             bRc, bExit, bSig, bErr];
            finish(NO, msg, finalSnap);
            return;
        }

        [self postStateChangedOnMain];
        finish(YES, nil, finalSnap);
    });
}

- (void)uninstallWithCompletion:(void (^)(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot))completion {
    dispatch_async(self.serialQueue, ^{
        NSString *bin = JPCurrentDaemonBinaryPath();
        const char *binC = bin.fileSystemRepresentation;
        JPJBLaunchdSnapshot *snap = [self probeLockedForce:YES currentBin:bin];

        void (^finish)(BOOL, NSString *, JPJBLaunchdSnapshot *) = ^(BOOL ok, NSString *errMsg, JPJBLaunchdSnapshot *finalSnap) {
            if (completion) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    completion(ok, errMsg, finalSnap);
                });
            }
        };

        if (snap.envState != JPJBEnvActive || snap.launchctlPath.length == 0 || snap.plistPath.length == 0) {
            NSString *msg = (snap.envState == JPJBEnvInactive)
                ? @"请先激活越狱后再卸载 LaunchDaemon 配置。"
                : @"未检测到可用的越狱环境。";
            finish(NO, msg, snap);
            return;
        }

        const char *launchctlC = snap.launchctlPath.fileSystemRepresentation;
        const char *plistC = snap.plistPath.fileSystemRepresentation;

        if (snap.jobLoaded || [JPDaemonManager daemonStateWithLastSpawnTime:0] != JPDaemonStateStopped) {
            [NSFileManager.defaultManager removeItemAtPath:kFlag error:nil];
            JPPokeDaemon();
            (void)JPBootoutAndWaitUnloaded(launchctlC, NULL, NULL, NULL);
        }

        const char *rmArgv[] = { binC, "--jb-remove-plist", plistC, NULL };
        int rExit = -1, rSig = 0, rErr = 0;
        int rRc = JPRunRootTool(binC, rmArgv, 5000, &rExit, &rSig, &rErr);
        BOOL rmOk = (rRc == 0 && rErr == 0 && rSig == 0 && rExit == 0);

        JPJBLaunchdSnapshot *finalSnap = [self probeLockedForce:YES currentBin:bin];
        JPAppLog(@"JB_LAUNCHD_OP op=uninstall ok=%d rc=%d exit=%d sig=%d err=%d plist=%s",
                 rmOk ? 1 : 0, rRc, rExit, rSig, rErr, JPJBPlistStateName(finalSnap.plistState));

        if (!rmOk) {
            NSString *msg = [NSString stringWithFormat:@"卸载 LaunchDaemon plist 失败 (rc=%d, exit=%d, sig=%d, err=%d)",
                             rRc, rExit, rSig, rErr];
            finish(NO, msg, finalSnap);
            return;
        }

        [self postStateChangedOnMain];
        finish(YES, nil, finalSnap);
    });
}

- (int)startManagedDaemonWithBinaryPath:(NSString *)daemonBin
                       lastSpawnTimeOut:(CFAbsoluteTime *)lastSpawnTimeOut
                             handledOut:(BOOL *)handledOut {
    if (handledOut) *handledOut = NO;
    __block BOOL handled = NO;
    __block int outRc = 0;
    __block CFAbsoluteTime spawnT = 0;

    dispatch_sync(self.serialQueue, ^{
        NSString *bin = daemonBin.length > 0 ? daemonBin : JPCurrentDaemonBinaryPath();
        const char *binC = bin.fileSystemRepresentation;
        JPJBLaunchdSnapshot *snap = [self probeLockedForce:YES currentBin:bin];
        if (snap.envState != JPJBEnvActive ||
            snap.plistState == JPJBPlistNotInstalled ||
            snap.launchctlPath.length == 0 ||
            snap.plistPath.length == 0) {
            handled = NO;
            return;
        }

        const char *launchctlC = snap.launchctlPath.fileSystemRepresentation;
        const char *plistC = snap.plistPath.fileSystemRepresentation;

        [@"run" writeToFile:kFlag atomically:YES encoding:NSUTF8StringEncoding error:nil];

        if (snap.plistState == JPJBPlistStalePath || snap.plistState == JPJBPlistCorrupt) {
            const char *writeArgv[] = { binC, "--jb-write-plist", plistC, binC, NULL };
            int wExit = -1, wSig = 0, wErr = 0;
            int wRc = JPRunRootTool(binC, writeArgv, 5000, &wExit, &wSig, &wErr);
            BOOL wOk = (wRc == 0 && wErr == 0 && wSig == 0 && wExit == 0);
            JPJBLaunchdSnapshot *afterSync = [self probeLockedForce:YES currentBin:bin];
            JPAppLog(@"JB_LAUNCHD_OP op=sync ok=%d rc=%d exit=%d sig=%d err=%d plist=%s",
                     wOk ? 1 : 0, wRc, wExit, wSig, wErr, JPJBPlistStateName(afterSync.plistState));
            if (!wOk) {
                handled = NO;
                return;
            }
        }

        (void)JPBootoutAndWaitUnloaded(launchctlC, NULL, NULL, NULL);

        int bExit = -1, bSig = 0, bErr = 0;
        int bRc = JPBootstrapWithRetry(launchctlC, plistC, &bExit, &bSig, &bErr);
        BOOL bootOk = (bRc == 0 && bErr == 0 && bSig == 0 && bExit == 0);

        JPJBLaunchdSnapshot *finalSnap = [self probeLockedForce:YES currentBin:bin];
        JPAppLog(@"JB_LAUNCHD_OP op=start ok=%d rc=%d exit=%d sig=%d err=%d plist=%s",
                 bootOk ? 1 : 0, bRc, bExit, bSig, bErr, JPJBPlistStateName(finalSnap.plistState));
        [self logAbnormalPlistIfNeeded:finalSnap expectedBin:bin];

        if (bootOk) {
            handled = YES;
            outRc = 0;
            spawnT = CFAbsoluteTimeGetCurrent();
        } else {
            handled = NO;
        }
    });

    if (handledOut) *handledOut = handled;
    if (handled && outRc == 0 && lastSpawnTimeOut) {
        *lastSpawnTimeOut = spawnT;
    }
    return outRc;
}

- (void)bootoutIfActiveAsync {
    dispatch_async(self.serialQueue, ^{
        JPJBLaunchdSnapshot *snap = [self probeLockedForce:NO currentBin:nil];
        if (snap.envState != JPJBEnvActive || snap.launchctlPath.length == 0) {
            return;
        }
        if (!snap.jobLoaded && snap.plistState == JPJBPlistNotInstalled) {
            return;
        }
        const char *launchctlC = snap.launchctlPath.fileSystemRepresentation;
        int bExit = -1, bSig = 0, bErr = 0;
        int bRc = JPBootoutAndWaitUnloaded(launchctlC, &bExit, &bSig, &bErr);
        BOOL ok = (bRc == 0 && bErr == 0 && bSig == 0 && (bExit == 0 || !JPQueryJobLoaded(launchctlC)));
        JPJBLaunchdSnapshot *afterSnap = [self probeLockedForce:YES currentBin:nil];
        JPAppLog(@"JB_LAUNCHD_OP op=stop ok=%d rc=%d exit=%d sig=%d err=%d plist=%s",
                 ok ? 1 : 0, bRc, bExit, bSig, bErr, JPJBPlistStateName(afterSnap.plistState));
    });
}

@end
