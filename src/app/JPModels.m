#import "JPModels.h"
#include "jp_app_log.h"
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

NSString *const kDir        = @"/var/mobile/Library/JetPilot";
NSString *const kConfig     = @"/var/mobile/Library/JetPilot/config.txt";
NSString *const kConfigBackup = @"/var/mobile/Library/JetPilot/config.txt.pre-0.5.6";
NSString *const kMigrationDeclined = @"/var/mobile/Library/JetPilot/migration.declined";
NSString *const kFlag       = @"/var/mobile/Library/JetPilot/running.flag";
NSString *const kStatus     = @"/var/mobile/Library/JetPilot/status.txt";
NSString *const kPidFile    = @"/var/mobile/Library/JetPilot/daemon.pid";
NSString *const kLogFile    = @"/var/mobile/Library/JetPilot/daemon.log";
NSString *const kLogOldFile = @"/var/mobile/Library/JetPilot/daemon.log.1";
NSString *const kAppLogFile    = @"/var/mobile/Library/JetPilot/app.log";
NSString *const kAppLogOldFile = @"/var/mobile/Library/JetPilot/app.log.1";
NSString *const kExportDir  = @"/var/mobile/Library/JetPilot/export";

NSString *const kMemPressureState     = @"/var/mobile/Library/JetPilot/mempressure_state.txt";

NSString *const kRestartConfig        = @"/var/mobile/Library/JetPilot/restart.txt";
NSString *const kRestartState         = @"/var/mobile/Library/JetPilot/restart_state.txt";

NSString *const kPulseConfig          = @"/var/mobile/Library/JetPilot/pulse.txt";
NSString *const kPulseState           = @"/var/mobile/Library/JetPilot/pulse.state";
/* DIAG2: 用户可见「测试模式」配置文件（单行 level=off|basic|detailed|full） */
NSString *const kDiagConfig           = @"/var/mobile/Library/JetPilot/diag.txt";
NSString *const kBgKillConfig         = @"/var/mobile/Library/JetPilot/bgkill.txt";
NSString *const kBandsReqPath    = @"/var/mobile/Library/JetPilot/bands.req";
NSString *const kBandsReqTmpPath = @"/var/mobile/Library/JetPilot/bands.req.tmp";
NSString *const kBandsPath       = @"/var/mobile/Library/JetPilot/bands.txt";

void JPAppLog(NSString *fmt, ...) {
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    NSString *msg = [[NSString alloc] initWithFormat:fmt arguments:ap];
    va_end(ap);
    if (!msg) return;

    static dispatch_queue_t s_appLogQueue = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        s_appLogQueue = dispatch_queue_create("com.lili.jetpilot.applog", DISPATCH_QUEUE_SERIAL);
    });

    dispatch_sync(s_appLogQueue, ^{
        [NSFileManager.defaultManager createDirectoryAtPath:kDir
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:nil];
        const char *cmsg = msg.UTF8String;
        if (cmsg) {
            (void)jp_app_log_append_line(kAppLogFile.fileSystemRepresentation,
                                         kAppLogOldFile.fileSystemRepresentation,
                                         JP_APP_LOG_MAX_BYTES,
                                         cmsg);
        }
    });
}


@implementation JPBandsProcess
- (NSString *)bandDescription {
    if (self.isOurs) {
        if (self.hasOrig) {
            return [NSString stringWithFormat:@"原 %ld → 现 %ld", (long)self.origBand, (long)self.curBand];
        } else {
            return [NSString stringWithFormat:@"%ld · 原档位未知", (long)self.curBand];
        }
    } else {
        if (self.curBand == 100) {
            return @"前台 100";
        } else {
            return [NSString stringWithFormat:@"后台 %ld", (long)self.curBand];
        }
    }
}
@end


@implementation JPBandsSnapshot

+ (JPBandsSnapshot *)parseSnapshotContent:(NSString *)content expectedToken:(NSString *)expectedToken {
    if (!content || content.length == 0) return nil;
    NSArray<NSString *> *lines = [content componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
    if (lines.count < 2) return nil;
    NSString *line0 = lines[0];
    if (![line0 hasPrefix:@"req="]) return nil;
    NSString *token = [line0 substringFromIndex:4];
    if (expectedToken.length > 0 && ![token isEqualToString:expectedToken]) return nil;

    JPBandsSnapshot *snap = [JPBandsSnapshot new];
    snap.reqToken = token;
    NSString *line1 = lines[1];
    if ([line1 hasPrefix:@"updated="]) {
        snap.updatedTime = [line1 substringFromIndex:8];
    }

    NSMutableArray<JPBandsProcess *> *procs = [NSMutableArray array];
    for (NSUInteger i = 2; i < lines.count; i++) {
        NSString *line = lines[i];
        if (line.length == 0) continue;
        NSArray<NSString *> *parts = [line componentsSeparatedByString:@"|"];
        if (parts.count < 7) continue;

        JPBandsProcess *bp = [JPBandsProcess new];
        bp.bundleId = parts[0];
        bp.procLabel = parts[1];
        bp.pid = (pid_t)[parts[2] intValue];
        bp.curBand = [parts[3] integerValue];
        bp.isOurs = ([parts[4] intValue] == 1);
        if ([parts[5] isEqualToString:@"NA"]) {
            bp.hasOrig = NO;
        } else {
            bp.hasOrig = YES;
            bp.origBand = [parts[5] integerValue];
        }
        if ([parts[6] isEqualToString:@"NA"]) {
            bp.hasFp = NO;
        } else {
            bp.hasFp = YES;
            bp.fpMb = [parts[6] integerValue];
        }
        [procs addObject:bp];
    }
    snap.processes = [procs copy];
    return snap;
}

#define JP_BANDS_POLL_TIMEOUT_SEC 15.0
#define JP_BANDS_MAX_STALE_SEC    20.0

+ (void)requestSnapshotWithCompletion:(void (^)(JPBandsSnapshot *snapshot))completion {
    CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
    NSString *token = [NSString stringWithFormat:@"%lld_%u",
        (long long)([[NSDate date] timeIntervalSince1970] * 1000.0),
        arc4random_uniform(100000)];

    NSError *err = nil;
    NSInteger reqErr = 0;
    [token writeToFile:kBandsReqTmpPath atomically:YES encoding:NSUTF8StringEncoding error:&err];
    if (err == nil) {
        if (rename([kBandsReqTmpPath UTF8String], [kBandsReqPath UTF8String]) != 0) {
            reqErr = (NSInteger)errno;
        } else {
            JPPokeDaemon();
        }
    } else {
        reqErr = err.code;
    }

    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        int attempts = 0;
        BOOL staleExpired = NO;
        JPBandsSnapshot *result = nil;
        while (attempts < 150) {
            usleep(100 * 1000);
            attempts++;
            double elapsedSec = CFAbsoluteTimeGetCurrent() - t0;
            if (elapsedSec < 0.0) {
                elapsedSec = (double)attempts * 0.1;
            }
            if (elapsedSec > JP_BANDS_MAX_STALE_SEC) {
                staleExpired = YES;
                result = nil;
                break;
            }
            NSString *content = [NSString stringWithContentsOfFile:kBandsPath encoding:NSUTF8StringEncoding error:nil];
            if (content.length > 0) {
                JPBandsSnapshot *snap = [self parseSnapshotContent:content expectedToken:token];
                if (snap) {
                    double acceptElapsed = CFAbsoluteTimeGetCurrent() - t0;
                    if (acceptElapsed < 0.0) {
                        acceptElapsed = (double)attempts * 0.1;
                    }
                    if (acceptElapsed > JP_BANDS_MAX_STALE_SEC) {
                        staleExpired = YES;
                        result = nil;
                    } else {
                        result = snap;
                    }
                    break;
                }
            }
            if (elapsedSec >= JP_BANDS_POLL_TIMEOUT_SEC) {
                break;
            }
        }
        long long waitMs = (long long)((CFAbsoluteTimeGetCurrent() - t0) * 1000.0);
        if (waitMs < 0) waitMs = 0;
        if (!result) {
            unlink([kBandsReqPath UTF8String]);
            unlink([kBandsReqTmpPath UTF8String]);
            result = [JPBandsSnapshot new];
            result.reqToken = token;
            result.timedOut = YES;
            result.processes = @[];
            JPAppLog(@"BANDS timeout wait_ms=%lld req_err=%ld stale=%d",
                     waitMs, (long)reqErr, staleExpired ? 1 : 0);
        } else {
            JPAppLog(@"BANDS ok wait_ms=%lld procs=%lu", waitMs, (unsigned long)result.processes.count);
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(result);
        });
    });
}

- (JPBandsProcess *)bestProcessForBundleId:(NSString *)bundleId {
    if (!bundleId || bundleId.length == 0 || self.processes.count == 0) return nil;
    JPBandsProcess *firstMatch = nil;
    for (JPBandsProcess *bp in self.processes) {
        if ([bp.bundleId isEqualToString:bundleId]) {
            if ([bp.procLabel isEqualToString:@"main"]) {
                return bp;
            }
            if (!firstMatch) {
                firstMatch = bp;
            }
        }
    }
    return firstMatch;
}

@end


/* 本次开机时间（秒）；取不到返回 0 */
time_t JPBootTime(void) {
    struct timeval bt = {0};
    size_t len = sizeof(bt);
    int mib[2] = {CTL_KERN, KERN_BOOTTIME};
    if (sysctl(mib, 2, &bt, &len, NULL, 0) != 0) return 0;
    return bt.tv_sec;
}

NSString *DefaultConfig(void) {
    return @"# JetPilot 规则（iOS 16 档位：后台 30，前台 100）\n"
           @"# protect <路径片段> <档位，最高 95>\n"
           @"# demote  <路径片段> [档位] （降到指定档位，默认 30）\n"
           @"protect Reynard.app/ 90\n";
}

NSString *BandDescription(NSInteger band) {
    if (band >= 95) return [NSString stringWithFormat:@"%ld · 最高保护", (long)band];
    if (band >= 90) return [NSString stringWithFormat:@"%ld · 接近前台", (long)band];
    if (band >= 80) return [NSString stringWithFormat:@"%ld · 高优先级后台", (long)band];
    if (band >= 60) return [NSString stringWithFormat:@"%ld · 中优先级后台", (long)band];
    if (band >= 40) return [NSString stringWithFormat:@"%ld · 低优先级后台", (long)band];
    if (band > 30)  return [NSString stringWithFormat:@"%ld · 普通后台", (long)band];
    if (band == 30) return @"30 · 系统默认后台";
    if (band >= 20) return [NSString stringWithFormat:@"%ld · 次级后台", (long)band];
    if (band >= 10) return [NSString stringWithFormat:@"%ld · 极低后台", (long)band];
    if (band > 0)   return [NSString stringWithFormat:@"%ld · 濒危后台", (long)band];
    return @"0 · 最先被杀";
}

NSString *FormatShortTimestamp(NSString *raw) {
    if (!raw || raw.length == 0) return @"";
    NSString *trimmed = [raw stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (trimmed.length >= 16 && [trimmed characterAtIndex:4] == '-' && [trimmed characterAtIndex:7] == '-') {
        return [trimmed substringWithRange:NSMakeRange(5, 11)];
    }
    return trimmed;
}

NSString *ErrnoName(int err) {
    switch (err) {
        case 1:  return @"EPERM";
        case 3:  return @"ESRCH";
        case 22: return @"EINVAL";
        default: return nil;
    }
}

NSString *const kCrashReporterDir = @"/var/mobile/Library/Logs/CrashReporter";

#pragma mark - Models



@implementation JPRule
@end


@implementation JPProtectedApp
@end


@implementation JPPulseAppState
@end


@implementation JPBgKillAppState
@end


@implementation JPStatusInfo

+ (JPProtectedApp *)parseProtectedAppLine:(NSString *)line prefix:(NSString *)prefix {
    if (!line || !prefix || ![line hasPrefix:prefix]) return nil;
    NSString *raw = [line substringFromIndex:prefix.length];
    NSArray<NSString *> *parts = [raw componentsSeparatedByString:@"|"];
    if (parts.count != 4) return nil;

    NSString *frag = [parts[0] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (frag.length == 0) return nil;

    NSString *pidStr = [parts[1] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (pidStr.length == 0) return nil;
    NSScanner *pidScanner = [NSScanner scannerWithString:pidStr];
    int pidVal = 0;
    if (![pidScanner scanInt:&pidVal] || ![pidScanner isAtEnd] || pidVal <= 0) {
        return nil;
    }

    NSString *curStr = [parts[2] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (curStr.length == 0) return nil;
    NSScanner *curScanner = [NSScanner scannerWithString:curStr];
    int curVal = 0;
    if (![curScanner scanInt:&curVal] || ![curScanner isAtEnd]) {
        return nil;
    }

    NSString *targetStr = [parts[3] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (targetStr.length == 0) return nil;
    NSScanner *targetScanner = [NSScanner scannerWithString:targetStr];
    int targetVal = 0;
    if (![targetScanner scanInt:&targetVal] || ![targetScanner isAtEnd]) {
        return nil;
    }

    JPProtectedApp *app = [JPProtectedApp new];
    app.pathFragment = frag;
    app.pid = (pid_t)pidVal;
    app.currentBand = curVal;
    app.targetBand = targetVal;
    return app;
}

+ (JPProtectedApp *)parseProtectedAppLine:(NSString *)line {
    return [self parseProtectedAppLine:line prefix:@"protected_app="];
}

+ (JPStatusInfo *)loadCurrentStatus {
    JPStatusInfo *st = [JPStatusInfo new];
    st.updated = @"";
    st.protectedApps = @[];
    st.hasProtectedAppLines = NO;
    st.demotedApps = @[];
    st.hasDemotedAppLines = NO;
    st.bidSupport = NO;
    st.restartSupport = NO;
    st.setFailTotal = 0;
    st.hasSetFailTotal = NO;
    st.lastErrorErrno = 0;
    st.lastErrorText = @"";
    st.lastErrorPid = 0;
    st.lastErrorTarget = 0;
    st.lastErrorTime = @"";
    st.hasLastError = NO;
    st.diagEffective = @"";
    st.diagFallback = NO;
    st.loglevelEffective = @"";
    st.loglevelFallback = NO;
    NSString *raw = [NSString stringWithContentsOfFile:kStatus encoding:NSUTF8StringEncoding error:nil];
    if (!raw || raw.length == 0) return st;

    NSMutableArray<JPProtectedApp *> *apps = [NSMutableArray array];
    NSMutableArray<JPProtectedApp *> *demotedApps = [NSMutableArray array];
    NSMutableDictionary<NSNumber *, NSString *> *labels = [NSMutableDictionary dictionary];
    NSMutableDictionary<NSNumber *, NSString *> *bids = [NSMutableDictionary dictionary];
    NSMutableDictionary<NSString *, JPPulseAppState *> *pulseAppStates = [NSMutableDictionary dictionary];
    NSMutableDictionary<NSString *, JPBgKillAppState *> *bgkillAppStates = [NSMutableDictionary dictionary];
    NSArray<NSString *> *lines = [raw componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
    for (NSString *line in lines) {
        if ([line hasPrefix:@"updated="]) {
            st.updated = [line substringFromIndex:8];
        } else if ([line hasPrefix:@"version="]) {
            st.version = [[line substringFromIndex:8] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        } else if ([line hasPrefix:@"commit="]) {
            st.commit = [[line substringFromIndex:7] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        } else if ([line hasPrefix:@"diag_effective="]) {
            st.diagEffective = [[line substringFromIndex:15] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        } else if ([line hasPrefix:@"diag_fallback="]) {
            st.diagFallback = ([[line substringFromIndex:14] intValue] == 1);
        } else if ([line hasPrefix:@"loglevel_effective="]) {
            st.loglevelEffective = [[line substringFromIndex:19] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        } else if ([line hasPrefix:@"loglevel_fallback="]) {
            st.loglevelFallback = ([[line substringFromIndex:18] intValue] == 1);
        } else if ([line hasPrefix:@"cfg_bad="]) {
            st.cfgBad = [[line substringFromIndex:8] integerValue];
        } else if ([line hasPrefix:@"bid_support="]) {
            st.bidSupport = ([[line substringFromIndex:12] intValue] == 1);
        } else if ([line hasPrefix:@"restart_support="]) {
            st.restartSupport = ([[line substringFromIndex:16] intValue] == 1);
        } else if ([line hasPrefix:@"pulse_support="]) {
            st.pulseSupport = ([[line substringFromIndex:14] intValue] == 1);
        } else if ([line hasPrefix:@"pulse_today="]) {
            st.pulseToday = [[line substringFromIndex:12] integerValue];
        } else if ([line hasPrefix:@"pulse_cfg_bad="]) {
            st.pulseCfgBad = [[line substringFromIndex:14] integerValue];
        } else if ([line hasPrefix:@"pulse_corrupt="]) {
            st.pulseCorrupt = ([[line substringFromIndex:14] intValue] == 1);
        } else if ([line hasPrefix:@"pulse_corrupt_bid="]) {
            st.pulseCorruptBid = [[line substringFromIndex:18] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        } else if ([line hasPrefix:@"pulse_app="]) {
            NSString *val = [line substringFromIndex:10];
            NSArray<NSString *> *parts = [val componentsSeparatedByString:@"|"];
            if (parts.count >= 4) {
                JPPulseAppState *ast = [JPPulseAppState new];
                ast.bid = parts[0];
                ast.dayCount = [parts[1] integerValue];
                ast.trippedToday = ([parts[2] intValue] == 1);
                ast.unresponsive = ([parts[3] intValue] == 1);
                pulseAppStates[ast.bid] = ast;
            }
        } else if ([line hasPrefix:@"bgkill_support="]) {
            st.bgkillSupport = ([[line substringFromIndex:15] intValue] == 1);
        } else if ([line hasPrefix:@"bgkill_master="]) {
            st.bgkillMaster = [[line substringFromIndex:14] isEqualToString:@"on"];
        } else if ([line hasPrefix:@"bgkill_cfg_bad="]) {
            st.bgkillCfgBad = [[line substringFromIndex:15] integerValue];
        } else if ([line hasPrefix:@"bgkill "]) {
            NSString *val = [line substringFromIndex:7];
            NSArray<NSString *> *tokens = [val componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
            if (tokens.count >= 1 && tokens[0].length > 0) {
                JPBgKillAppState *ast = [JPBgKillAppState new];
                ast.bid = tokens[0];
                ast.last = @"-";
                for (NSUInteger k = 1; k < tokens.count; k++) {
                    if ([tokens[k] hasPrefix:@"today="]) {
                        ast.today = [[tokens[k] substringFromIndex:6] integerValue];
                    } else if ([tokens[k] hasPrefix:@"last="]) {
                        ast.last = [tokens[k] substringFromIndex:5];
                    }
                }
                bgkillAppStates[ast.bid] = ast;
            }
        } else if ([line hasPrefix:@"protect_rules="]) {
            st.protectRules = [[line substringFromIndex:14] integerValue];
        } else if ([line hasPrefix:@"demote_rules="]) {
            st.demoteRules = [[line substringFromIndex:13] integerValue];
        } else if ([line hasPrefix:@"protected_pids="]) {
            st.protectedPids = [[line substringFromIndex:15] integerValue];
        } else if ([line hasPrefix:@"demoted_pids="]) {
            st.demotedPids = [[line substringFromIndex:13] integerValue];
        } else if ([line hasPrefix:@"reasserts_total="]) {
            st.reassertsTotal = (unsigned long)[[line substringFromIndex:16] longLongValue];
        } else if ([line hasPrefix:@"protected_app="]) {
            st.hasProtectedAppLines = YES;
            JPProtectedApp *app = [self parseProtectedAppLine:line prefix:@"protected_app="];
            if (app) {
                [apps addObject:app];
            }
        } else if ([line hasPrefix:@"demoted_app="]) {
            st.hasDemotedAppLines = YES;
            JPProtectedApp *app = [self parseProtectedAppLine:line prefix:@"demoted_app="];
            if (app) {
                [demotedApps addObject:app];
            }
        } else if ([line hasPrefix:@"protected_proc="] || [line hasPrefix:@"demoted_proc="]) {
            NSString *prefix = [line hasPrefix:@"protected_proc="] ? @"protected_proc=" : @"demoted_proc=";
            NSString *rest = [line substringFromIndex:prefix.length];
            NSArray<NSString *> *parts = [rest componentsSeparatedByString:@"|"];
            if (parts.count >= 2) {
                int pidVal = [parts[0] intValue];
                NSString *lab = parts[1];
                if (pidVal > 0 && lab.length > 0) labels[@(pidVal)] = lab;
                if (parts.count >= 3) {
                    NSString *bidVal = [parts[2] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
                    if (pidVal > 0 && bidVal.length > 0) bids[@(pidVal)] = bidVal;
                }
            }
        } else if ([line hasPrefix:@"set_fail_total="]) {
            @try {
                st.hasSetFailTotal = YES;
                NSString *valStr = [[line substringFromIndex:15] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
                NSScanner *scanner = [NSScanner scannerWithString:valStr];
                long long val = 0;
                if ([scanner scanLongLong:&val] && [scanner isAtEnd] && val >= 0) {
                    st.setFailTotal = (unsigned long)val;
                }
            } @catch (NSException *ex) {
                // Ignore dirty line, never crash
            }
        } else if ([line hasPrefix:@"last_error="]) {
            @try {
                NSString *rawErr = [line substringFromIndex:11];
                NSArray<NSString *> *parts = [rawErr componentsSeparatedByString:@"|"];
                // 5 字段：errno|errtext|pid|target|time（v0.5.1+ daemon）；4 字段为旧版（无 errtext）
                if (parts.count >= 4) {
                    NSCharacterSet *ws = [NSCharacterSet whitespaceCharacterSet];
                    NSString *eStr = [parts[0] stringByTrimmingCharactersInSet:ws];
                    NSString *errText = @"";
                    NSString *pStr, *tStr, *timeStr;
                    if (parts.count >= 5) {
                        errText = [parts[1] stringByTrimmingCharactersInSet:ws];
                        pStr = [parts[2] stringByTrimmingCharactersInSet:ws];
                        tStr = [parts[3] stringByTrimmingCharactersInSet:ws];
                        timeStr = [parts[4] stringByTrimmingCharactersInSet:ws];
                    } else {
                        pStr = [parts[1] stringByTrimmingCharactersInSet:ws];
                        tStr = [parts[2] stringByTrimmingCharactersInSet:ws];
                        timeStr = [parts[3] stringByTrimmingCharactersInSet:ws];
                    }

                    int eVal = 0, pVal = 0, tVal = 0;
                    NSScanner *s1 = [NSScanner scannerWithString:eStr];
                    NSScanner *s2 = [NSScanner scannerWithString:pStr];
                    NSScanner *s3 = [NSScanner scannerWithString:tStr];

                    if ([s1 scanInt:&eVal] && [s1 isAtEnd] &&
                        [s2 scanInt:&pVal] && [s2 isAtEnd] &&
                        [s3 scanInt:&tVal] && [s3 isAtEnd] &&
                        timeStr.length > 0) {
                        st.hasLastError = YES;
                        st.lastErrorErrno = eVal;
                        st.lastErrorText = errText;
                        st.lastErrorPid = (pid_t)pVal;
                        st.lastErrorTarget = tVal;
                        st.lastErrorTime = timeStr;
                    }
                }
            } @catch (NSException *ex) {
                // Ignore dirty line, never crash
            }
        }
    }
    for (JPProtectedApp *a in apps) {
        a.procLabel = labels[@(a.pid)];
        a.bundleId = bids[@(a.pid)];
    }
    for (JPProtectedApp *a in demotedApps) {
        a.procLabel = labels[@(a.pid)];
        a.bundleId = bids[@(a.pid)];
    }
    st.protectedApps = [apps copy];
    st.demotedApps = [demotedApps copy];
    st.pulseAppStates = [pulseAppStates copy];
    st.bgkillAppStates = [bgkillAppStates copy];
    return st;
}

@end

BOOL JPCheckVersionOrCommitMismatch(JPStatusInfo *st, NSString *appVersion, NSString *appCommit) {
    if (!st || st.version.length == 0) return YES;
    if (![st.version isEqualToString:appVersion]) return YES;

    NSString *tcDaemon = [st.commit stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *tcApp = [appCommit stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];

    if (tcDaemon.length >= 7 && tcApp.length >= 7 && ![tcDaemon isEqualToString:@"dev"] && ![tcApp isEqualToString:@"dev"]) {
        NSString *subDaemon = [[tcDaemon substringToIndex:7] lowercaseString];
        NSString *subApp = [[tcApp substringToIndex:7] lowercaseString];
        if (![subDaemon isEqualToString:subApp]) {
            return YES;
        }
    }
    return NO;
}


@implementation JPInstalledApp

- (UIImage *)icon {
    SEL sel = NSSelectorFromString(@"_applicationIconImageForBundleIdentifier:format:scale:");
    if ([UIImage respondsToSelector:sel]) {
        #pragma clang diagnostic push
        #pragma clang diagnostic ignored "-Warc-performSelector-leaks"
        NSMethodSignature *sig = [UIImage methodSignatureForSelector:sel];
        if (sig) {
            NSInvocation *inv = [NSInvocation invocationWithMethodSignature:sig];
            [inv setSelector:sel];
            [inv setTarget:[UIImage class]];
            NSString *bid = self.bundleId;
            int format = 0;
            double scale = [UIScreen mainScreen].scale;
            [inv setArgument:&bid atIndex:2];
            [inv setArgument:&format atIndex:3];
            [inv setArgument:&scale atIndex:4];
            [inv invoke];
            CFTypeRef result;
            [inv getReturnValue:&result];
            if (result) {
                UIImage *img = (__bridge UIImage *)result;
                if (img && img.size.width > 0) return img;
            }
        }
        #pragma clang diagnostic pop
    }
    if (self.appDirPath.length > 0) {
        NSString *plistPath = [self.appDirPath stringByAppendingPathComponent:@"Info.plist"];
        NSDictionary *plist = [NSDictionary dictionaryWithContentsOfFile:plistPath];
        NSArray *iconFiles = plist[@"CFBundleIcons"][@"CFBundlePrimaryIcon"][@"CFBundleIconFiles"];
        if (iconFiles.count > 0) {
            for (NSString *fn in iconFiles.reverseObjectEnumerator) {
                NSString *imgPath = [self.appDirPath stringByAppendingPathComponent:fn];
                UIImage *img = [UIImage imageWithContentsOfFile:imgPath];
                if (!img) img = [UIImage imageWithContentsOfFile:[imgPath stringByAppendingString:@"@2x.png"]];
                if (!img) img = [UIImage imageWithContentsOfFile:[imgPath stringByAppendingString:@"@3x.png"]];
                if (!img) img = [UIImage imageWithContentsOfFile:[imgPath stringByAppendingPathExtension:@"png"]];
                if (img) return img;
            }
        }
    }
    return [UIImage systemImageNamed:@"app.fill"];
}

+ (NSArray<JPInstalledApp *> *)scanInstalledApps {
    NSMutableArray<JPInstalledApp *> *list = [NSMutableArray array];
    NSString *base = @"/var/containers/Bundle/Application";
    NSFileManager *fm = NSFileManager.defaultManager;
    NSError *err = nil;
    NSArray<NSString *> *uuids = [fm contentsOfDirectoryAtPath:base error:&err];
    if (!uuids) return list;

    for (NSString *uuid in uuids) {
        NSString *uDir = [base stringByAppendingPathComponent:uuid];
        BOOL isDir = NO;
        if (![fm fileExistsAtPath:uDir isDirectory:&isDir] || !isDir) continue;

        NSArray<NSString *> *subs = [fm contentsOfDirectoryAtPath:uDir error:nil];
        for (NSString *sub in subs) {
            if ([sub.pathExtension isEqualToString:@"app"]) {
                NSString *appDir = [uDir stringByAppendingPathComponent:sub];
                NSString *plistPath = [appDir stringByAppendingPathComponent:@"Info.plist"];
                NSDictionary *plist = [NSDictionary dictionaryWithContentsOfFile:plistPath];
                if (!plist) continue;

                NSString *displayName = plist[@"CFBundleDisplayName"];
                if (!displayName || displayName.length == 0) {
                    displayName = plist[@"CFBundleName"];
                }
                if (!displayName || displayName.length == 0) {
                    NSString *zhPath = [appDir stringByAppendingPathComponent:@"zh-Hans.lproj/InfoPlist.strings"];
                    NSDictionary *zh = [NSDictionary dictionaryWithContentsOfFile:zhPath];
                    displayName = zh[@"CFBundleDisplayName"] ?: zh[@"CFBundleName"];
                }
                if (!displayName || displayName.length == 0) {
                    displayName = [sub stringByDeletingPathExtension];
                }

                NSString *bid = plist[@"CFBundleIdentifier"] ?: @"";
                JPInstalledApp *item = [JPInstalledApp new];
                item.displayName = displayName;
                item.bundleName = sub;
                item.bundleId = bid;
                item.pathFragment = [sub stringByAppendingString:@"/"];
                item.appDirPath = appDir;
                [list addObject:item];
            }
        }
    }

    [list sortUsingComparator:^NSComparisonResult(JPInstalledApp *a, JPInstalledApp *b) {
        return [a.displayName localizedStandardCompare:b.displayName];
    }];
    return list;
}
@end

UIImage *JPIconForFragment(NSString *frag, NSArray<JPInstalledApp *> *installedApps) {
    if (!frag || frag.length == 0) return [UIImage systemImageNamed:@"app.fill"];
    if (installedApps) {
        for (JPInstalledApp *app in installedApps) {
            if ([frag hasPrefix:@"bid:"]) {
                NSString *bid = [frag substringFromIndex:4];
                if ([app.bundleId isEqualToString:bid]) return [app icon];
            } else {
                if ([app.pathFragment isEqualToString:frag]) return [app icon];
            }
        }
    }
    return [UIImage systemImageNamed:@"app.fill"];
}

BOOL JPIsAppInstalled(NSString *frag, NSArray<JPInstalledApp *> *installedApps) {
    if (!frag || frag.length == 0 || !installedApps) return NO;
    for (JPInstalledApp *app in installedApps) {
        if ([frag hasPrefix:@"bid:"]) {
            NSString *bid = [frag substringFromIndex:4];
            if ([app.bundleId isEqualToString:bid]) return YES;
        } else {
            if ([app.pathFragment isEqualToString:frag]) return YES;
        }
    }
    return NO;
}

BOOL JPIsRestartBlockedBundleId(NSString *bid) {
    if (!bid || bid.length == 0) return YES;
    if ([bid caseInsensitiveCompare:@"SpringBoard"] == NSOrderedSame ||
        [bid caseInsensitiveCompare:@"com.apple.springboard"] == NSOrderedSame) return YES;
    if ([bid caseInsensitiveCompare:@"backboardd"] == NSOrderedSame ||
        [bid caseInsensitiveCompare:@"com.apple.backboardd"] == NSOrderedSame) return YES;
    if ([bid caseInsensitiveCompare:@"launchd"] == NSOrderedSame) return YES;
    if ([bid isEqualToString:@"com.lili.jetpilot"]) return YES;
    if ([bid containsString:@"/"]) return YES;
    return NO;
}

uint64_t JPGetDeviceMemcapMB(void) {
    uint64_t memsize = 0;
    size_t len = sizeof(memsize);
    if (sysctlbyname("hw.memsize", &memsize, &len, NULL, 0) == 0 && memsize > 0) {
        uint64_t cap = (memsize / 2ULL) / (1024ULL * 1024ULL);
        if (cap > 0) return cap;
    }
    return 2048;
}

#pragma mark - Pulse Models (v0.7.8 C2-7)

const NSInteger kPulseMinTargetMB = 100;
const NSInteger kPulseMaxTargetMB = 1500;
const NSInteger kPulseMinNMin = 0;
const NSInteger kPulseMaxNMin = 60;
const NSInteger kPulseMinDelayS = 0;
const NSInteger kPulseMaxDelayS = 20;
const NSInteger kPulseMaxDelaySWake = 600;


@implementation JPPulseRule
- (instancetype)init {
    self = [super init];
    if (self) {
        _lineIndex = -1;
        _enabled = NO; // 手动新加规则默认关闭 (Q6 / C2-7)
        _target = 550;
        _n = 10;
        _daymax = 30;
        _delay = 10;
        _wake = NO;
    }
    return self;
}
@end


@implementation JPPulseLine
- (BOOL)isCommentOrEmpty {
    if (!self.isUnknownOrComment) return NO;
    NSString *trimmed = [self.rawText stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    return (trimmed.length == 0 || [trimmed hasPrefix:@"#"]);
}
@end


@implementation JPPulseConfig

- (instancetype)init {
    self = [super init];
    if (self) {
        _lines = [NSMutableArray array];
        _rules = [NSMutableArray array];
        _hasTrailingNewline = YES;
    }
    return self;
}

+ (instancetype)loadFromPath:(NSString *)path {
    if (!path || path.length == 0) return nil;

    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm fileExistsAtPath:path]) {
        JPPulseConfig *cfg = [JPPulseConfig new];
        cfg.hasTrailingNewline = YES;
        return cfg;
    }

    NSString *raw = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    if (!raw) return nil;

    JPPulseConfig *cfg = [JPPulseConfig new];
    cfg.hasTrailingNewline = YES;
    if (raw.length == 0) return cfg;

    BOOL hasTrailingNewline = [raw hasSuffix:@"\n"] || [raw hasSuffix:@"\r"];
    NSString *normalized = [raw stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
    normalized = [normalized stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"];
    cfg.hasTrailingNewline = hasTrailingNewline;

    NSString *toSplit = hasTrailingNewline ? [normalized substringToIndex:normalized.length - 1] : normalized;
    NSArray<NSString *> *rawLines = [toSplit componentsSeparatedByString:@"\n"];

    for (NSString *rawLine in rawLines) {
        NSString *trimmed = [rawLine stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if ([trimmed hasSuffix:@"\r"]) {
            trimmed = [trimmed substringToIndex:trimmed.length - 1];
            trimmed = [trimmed stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        }

        if (trimmed.length == 0 || [trimmed hasPrefix:@"#"]) {
            JPPulseLine *l = [JPPulseLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        NSArray<NSString *> *rawTokens = [trimmed componentsSeparatedByCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@" \t\r"]];
        NSMutableArray<NSString *> *tokens = [NSMutableArray array];
        for (NSString *t in rawTokens) {
            if (t.length > 0) [tokens addObject:t];
        }

        // pulse.txt 格式: bid:<bid> on|off target=<MB> n=<分钟> daymax=<次> delay_s=<秒> [wake=0|1] (6 或 7 个 token)
        if ((tokens.count != 6 && tokens.count != 7) || ![tokens[0] hasPrefix:@"bid:"]) {
            JPPulseLine *l = [JPPulseLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        NSString *bid = [tokens[0] substringFromIndex:4];
        if (bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            JPPulseLine *l = [JPPulseLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        NSString *stateTok = tokens[1];
        BOOL isEnabled = NO;
        if ([stateTok isEqualToString:@"on"]) {
            isEnabled = YES;
        } else if ([stateTok isEqualToString:@"off"]) {
            isEnabled = NO;
        } else {
            JPPulseLine *l = [JPPulseLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        BOOL hasTarget = NO, hasN = NO, hasDaymax = NO, hasDelay = NO, hasWake = NO;
        NSInteger valTarget = 0, valN = 0, valDaymax = 0, valDelay = 0;
        BOOL valWake = NO;
        BOOL bad = NO;

        for (NSUInteger k = 2; k < tokens.count; k++) {
            NSString *tok = tokens[k];
            NSRange eq = [tok rangeOfString:@"="];
            if (eq.location == NSNotFound || eq.location == 0 || eq.location == tok.length - 1) {
                bad = YES;
                break;
            }
            NSString *key = [tok substringToIndex:eq.location];
            NSString *valStr = [tok substringFromIndex:eq.location + 1];

            NSScanner *scanner = [NSScanner scannerWithString:valStr];
            long long v = 0;
            if (![scanner scanLongLong:&v] || ![scanner isAtEnd]) {
                bad = YES;
                break;
            }

            if ([key isEqualToString:@"target"]) {
                if (hasTarget || v < kPulseMinTargetMB || v > kPulseMaxTargetMB) { bad = YES; break; }
                valTarget = (NSInteger)v;
                hasTarget = YES;
            } else if ([key isEqualToString:@"n"]) {
                if (hasN || v < kPulseMinNMin || v > kPulseMaxNMin) { bad = YES; break; }
                valN = (NSInteger)v;
                hasN = YES;
            } else if ([key isEqualToString:@"daymax"]) {
                if (hasDaymax || v < 1 || v > 100) { bad = YES; break; }
                valDaymax = (NSInteger)v;
                hasDaymax = YES;
            } else if ([key isEqualToString:@"delay_s"]) {
                if (hasDelay || v < kPulseMinDelayS || v > kPulseMaxDelaySWake) { bad = YES; break; }
                valDelay = (NSInteger)v;
                hasDelay = YES;
            } else if ([key isEqualToString:@"delay"]) {
                if (hasDelay) { bad = YES; break; }
                // 旧的 delay=<分钟> 照样能解析，但数值忽略，按 10 秒执行 (C2-T)
                valDelay = 10;
                hasDelay = YES;
            } else if ([key isEqualToString:@"wake"]) {
                if (hasWake || (v != 0 && v != 1)) { bad = YES; break; }
                valWake = (v == 1);
                hasWake = YES;
            } else {
                bad = YES;
                break;
            }
        }

        if (!bad && hasDelay) {
            NSInteger maxDelay = valWake ? kPulseMaxDelaySWake : kPulseMaxDelayS;
            if (valDelay < kPulseMinDelayS || valDelay > maxDelay) {
                bad = YES;
            }
        }

        if (bad || !hasTarget || !hasN || !hasDaymax || !hasDelay) {
            JPPulseLine *l = [JPPulseLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        JPPulseRule *r = [JPPulseRule new];
        r.bid = bid;
        r.enabled = isEnabled;
        r.target = valTarget;
        r.n = valN;
        r.daymax = valDaymax;
        r.delay = valDelay;
        r.wake = valWake;
        r.lineIndex = (NSInteger)cfg.lines.count;

        JPPulseLine *l = [JPPulseLine new];
        l.rule = r;
        l.rawText = rawLine;
        l.isUnknownOrComment = NO;
        [cfg.lines addObject:l];
        [cfg.rules addObject:r];
    }

    [cfg updateDuplicateRules];
    return cfg;
}

- (void)updateDuplicateRules {
    NSMutableSet<NSString *> *seenBids = [NSMutableSet set];
    for (JPPulseLine *line in self.lines) {
        if (!line.isUnknownOrComment && line.rule) {
            NSString *b = line.rule.bid;
            if ([seenBids containsObject:b]) {
                line.rule.isDuplicate = YES;
            } else {
                line.rule.isDuplicate = NO;
                [seenBids addObject:b];
            }
        }
    }
}

- (JPPulseRule *)ruleForBundleId:(NSString *)bid {
    if (bid.length == 0) return nil;
    for (JPPulseLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            return l.rule;
        }
    }
    return nil;
}

- (void)setRule:(JPPulseRule *)rule forBundleId:(NSString *)bid {
    if (bid.length == 0 || !rule) return;
    rule.bid = bid;

    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPPulseLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule == rule) {
            rule.lineIndex = (NSInteger)i;
            l.rawText = nil;
            [self updateDuplicateRules];
            return;
        }
    }

    if (rule.lineIndex >= 0 && (NSUInteger)rule.lineIndex < self.lines.count) {
        JPPulseLine *l = self.lines[(NSUInteger)rule.lineIndex];
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            NSUInteger idx = [self.rules indexOfObject:l.rule];
            if (idx != NSNotFound) {
                self.rules[idx] = rule;
            }
            l.rule = rule;
            l.rawText = nil;
            [self updateDuplicateRules];
            return;
        }
    }

    JPPulseLine *singleMatch = nil;
    int matchCount = 0;
    for (JPPulseLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            singleMatch = l;
            matchCount++;
        }
    }
    if (matchCount == 1 && singleMatch) {
        NSUInteger idx = [self.rules indexOfObject:singleMatch.rule];
        if (idx != NSNotFound) {
            self.rules[idx] = rule;
        }
        singleMatch.rule = rule;
        singleMatch.rawText = nil;
        rule.lineIndex = (NSInteger)[self.lines indexOfObject:singleMatch];
        [self updateDuplicateRules];
        return;
    }

    // 新建规则行
    JPPulseLine *newLine = [JPPulseLine new];
    newLine.rule = rule;
    newLine.rawText = nil;
    newLine.isUnknownOrComment = NO;
    rule.lineIndex = (NSInteger)self.lines.count;
    [self.lines addObject:newLine];
    [self.rules addObject:rule];
    [self updateDuplicateRules];
}

- (JPPulseLine *)lineForRule:(JPPulseRule *)rule {
    if (!rule) return nil;
    for (JPPulseLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule == rule) return l;
    }
    if (rule.lineIndex >= 0 && (NSUInteger)rule.lineIndex < self.lines.count) {
        JPPulseLine *l = self.lines[(NSUInteger)rule.lineIndex];
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:rule.bid]) {
            return l;
        }
    }
    return nil;
}

- (void)removeLine:(JPPulseLine *)line {
    if (!line) return;
    if (line.rule) {
        [self.rules removeObject:line.rule];
    }
    [self.lines removeObject:line];
    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPPulseLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule) {
            l.rule.lineIndex = (NSInteger)i;
        }
    }
    [self updateDuplicateRules];
}

- (BOOL)saveToPath:(NSString *)path error:(NSError **)error {
    if (!path || path.length == 0) return NO;

    NSMutableArray<NSString *> *outputLines = [NSMutableArray array];
    for (JPPulseLine *l in self.lines) {
        if (l.isUnknownOrComment || !l.rule) {
            [outputLines addObject:l.rawText ?: @""];
        } else {
            JPPulseRule *r = l.rule;
            NSString *rLine = r.wake
                ? [NSString stringWithFormat:@"bid:%@ %@ target=%ld n=%ld daymax=%ld delay_s=%ld wake=1",
                   r.bid, r.enabled ? @"on" : @"off",
                   (long)r.target, (long)r.n, (long)r.daymax, (long)r.delay]
                : [NSString stringWithFormat:@"bid:%@ %@ target=%ld n=%ld daymax=%ld delay_s=%ld",
                   r.bid, r.enabled ? @"on" : @"off",
                   (long)r.target, (long)r.n, (long)r.daymax, (long)r.delay];
            [outputLines addObject:rLine];
            l.rawText = rLine;
        }
    }

    NSMutableString *outStr = [NSMutableString string];
    if (outputLines.count > 0) {
        [outStr appendString:[outputLines componentsJoinedByString:@"\n"]];
        if (self.hasTrailingNewline) {
            [outStr appendString:@"\n"];
        }
    }

    NSError *localErr = nil;
    BOOL ok = [outStr writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:&localErr];
    if (ok) {
        JPPokeDaemon();
    } else {
        int e = errno;
        if (error) *error = localErr;
        JPAppLog(@"CFG_SAVE fail file=%@ code=%ld errno=%d",
                 path.lastPathComponent ?: @"pulse.txt", (long)localErr.code, e);
    }
    return ok;
}

@end


#pragma mark - Background Kill Models (v0.8.0 卡 K)

const NSInteger kBgKillMinMin = 0;
const NSInteger kBgKillMaxMin = 720;
const NSInteger kBgKillMinMax = 1;
const NSInteger kBgKillMaxMax = 30;
const NSInteger kBgKillDefaultMin = 60;
const NSInteger kBgKillDefaultMax = 5;
const NSInteger kBgKillMaxRules = 32;


@implementation JPBgKillRule
- (instancetype)init {
    self = [super init];
    if (self) {
        _lineIndex = -1;
        _enabled = NO; // 新建规则默认关闭
        _min = kBgKillDefaultMin;
        _max = kBgKillDefaultMax;
        _noFreeze = NO;
    }
    return self;
}
@end


@implementation JPBgKillLine
- (BOOL)isCommentOrEmpty {
    if (self.isGlobalLine || self.isBandGateLine || self.isKillFrozenLine) return NO;
    if (!self.isUnknownOrComment) return NO;
    NSString *trimmed = [self.rawText stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    return (trimmed.length == 0 || [trimmed hasPrefix:@"#"]);
}
@end

static BOOL JPIsKillFrozenRawLine(NSString *rawText) {
    if (!rawText) return NO;
    NSString *trimmed = [rawText stringByTrimmingCharactersInSet:
                         [NSCharacterSet characterSetWithCharactersInString:@" \t\r\n"]];
    if (trimmed.length == 0 || [trimmed hasPrefix:@"#"]) return NO;
    return [trimmed hasPrefix:@"kill_frozen="];
}

@implementation JPBgKillConfig

- (instancetype)init {
    self = [super init];
    if (self) {
        _lines = [NSMutableArray array];
        _rules = [NSMutableArray array];
        _isGlobalEnabled = YES;
        _killFrozen = NO;
        _hasTrailingNewline = YES;
    }
    return self;
}

+ (instancetype)loadFromPath:(NSString *)path {
    if (!path || path.length == 0) return nil;

    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm fileExistsAtPath:path]) {
        JPBgKillConfig *cfg = [JPBgKillConfig new];
        cfg.isGlobalEnabled = YES;
        cfg.killFrozen = NO;
        cfg.hasTrailingNewline = YES;
        return cfg;
    }

    NSString *raw = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    if (!raw) return nil;

    JPBgKillConfig *cfg = [JPBgKillConfig new];
    cfg.isGlobalEnabled = YES;
    cfg.killFrozen = NO;
    cfg.hasTrailingNewline = YES;
    if (raw.length == 0) return cfg;

    BOOL hasTrailingNewline = [raw hasSuffix:@"\n"] || [raw hasSuffix:@"\r"];
    NSString *normalized = [raw stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
    normalized = [normalized stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"];
    cfg.hasTrailingNewline = hasTrailingNewline;

    NSString *toSplit = hasTrailingNewline ? [normalized substringToIndex:normalized.length - 1] : normalized;
    NSArray<NSString *> *rawLines = [toSplit componentsSeparatedByString:@"\n"];

    BOOL seenGlobal = NO;
    BOOL seenBandGate = NO;
    BOOL seenKillFrozen = NO;

    for (NSString *rawLine in rawLines) {
        NSString *trimmed = [rawLine stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if ([trimmed hasSuffix:@"\r"]) {
            trimmed = [trimmed substringToIndex:trimmed.length - 1];
            trimmed = [trimmed stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        }

        if (trimmed.length == 0 || [trimmed hasPrefix:@"#"]) {
            JPBgKillLine *l = [JPBgKillLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        NSArray<NSString *> *rawTokens = [trimmed componentsSeparatedByCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@" \t\r"]];
        NSMutableArray<NSString *> *tokens = [NSMutableArray array];
        for (NSString *t in rawTokens) {
            if (t.length > 0) [tokens addObject:t];
        }

        if (tokens.count > 0 && [tokens[0] isEqualToString:@"global"]) {
            if (!seenGlobal && tokens.count == 2 && ([tokens[1] isEqualToString:@"on"] || [tokens[1] isEqualToString:@"off"])) {
                seenGlobal = YES;
                cfg.isGlobalEnabled = [tokens[1] isEqualToString:@"on"];
                JPBgKillLine *l = [JPBgKillLine new];
                l.isGlobalLine = YES;
                l.rawText = rawLine;
                [cfg.lines addObject:l];
                continue;
            } else {
                /* global 写了两次，或值不是 on 和 off，都按坏行处理，总开关保持 on */
                JPBgKillLine *l = [JPBgKillLine new];
                l.isUnknownOrComment = YES;
                l.rawText = rawLine;
                [cfg.lines addObject:l];
                continue;
            }
        }

        /* T3-IMP 3.2: 守护进程支持单行控制字 bandgate=0|1，App 端同步识别并原样保留
         *（与守护进程 bandgate_count++ 对齐：一旦出现过 bandgate= 行即占位，后续重复均按坏行处理） */
        if (tokens.count > 0 && [tokens[0] hasPrefix:@"bandgate="]) {
            BOOL firstBandGate = !seenBandGate;
            seenBandGate = YES;
            if (firstBandGate && tokens.count == 1 &&
                ([tokens[0] isEqualToString:@"bandgate=0"] || [tokens[0] isEqualToString:@"bandgate=1"])) {
                JPBgKillLine *l = [JPBgKillLine new];
                l.isBandGateLine = YES;
                l.rawText = rawLine;
                [cfg.lines addObject:l];
                continue;
            } else {
                JPBgKillLine *l = [JPBgKillLine new];
                l.isUnknownOrComment = YES;
                l.rawText = rawLine;
                [cfg.lines addObject:l];
                continue;
            }
        }

        /* v0.9.4: 守护进程支持单行控制字 kill_frozen=0|1（默认 0 跳过 75 档闲置冻结态）；
         * 与守护进程 kill_frozen_count++ 对齐：一旦出现过 kill_frozen= 行即占位，重复或非法值按坏行处理并回落 NO */
        if (tokens.count > 0 && [tokens[0] hasPrefix:@"kill_frozen="]) {
            BOOL firstKillFrozen = !seenKillFrozen;
            seenKillFrozen = YES;
            if (firstKillFrozen && tokens.count == 1 &&
                ([tokens[0] isEqualToString:@"kill_frozen=0"] || [tokens[0] isEqualToString:@"kill_frozen=1"])) {
                cfg.killFrozen = [tokens[0] isEqualToString:@"kill_frozen=1"];
                JPBgKillLine *l = [JPBgKillLine new];
                l.isKillFrozenLine = YES;
                l.rawText = rawLine;
                [cfg.lines addObject:l];
                continue;
            } else {
                cfg.killFrozen = NO;
                JPBgKillLine *l = [JPBgKillLine new];
                l.isUnknownOrComment = YES;
                l.rawText = rawLine;
                [cfg.lines addObject:l];
                continue;
            }
        }

        /* 规则行格式: bid:<bid> on|off min=<分钟> max=<每天次数> [nofreeze=0|1] (4~5 个 token) */
        if (tokens.count < 4 || tokens.count > 5 || ![tokens[0] hasPrefix:@"bid:"]) {
            JPBgKillLine *l = [JPBgKillLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        NSString *bid = [tokens[0] substringFromIndex:4];
        if (bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            JPBgKillLine *l = [JPBgKillLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        BOOL enabled = NO;
        if ([tokens[1] isEqualToString:@"on"]) {
            enabled = YES;
        } else if ([tokens[1] isEqualToString:@"off"]) {
            enabled = NO;
        } else {
            JPBgKillLine *l = [JPBgKillLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        BOOL bad = NO;
        BOOL hasMin = NO, hasMax = NO, hasNoFreeze = NO;
        NSInteger valMin = 0, valMax = 0;
        BOOL valNoFreeze = NO;

        for (NSUInteger k = 2; k < tokens.count; k++) {
            NSString *tok = tokens[k];
            NSRange eq = [tok rangeOfString:@"="];
            if (eq.location == NSNotFound || eq.location == 0 || eq.location == tok.length - 1) {
                bad = YES;
                break;
            }
            NSString *key = [tok substringToIndex:eq.location];
            NSString *valStr = [tok substringFromIndex:eq.location + 1];
            NSScanner *sc = [NSScanner scannerWithString:valStr];
            NSInteger v = 0;
            if (![sc scanInteger:&v] || ![sc isAtEnd]) {
                bad = YES;
                break;
            }
            if ([key isEqualToString:@"min"]) {
                if (hasMin || v < kBgKillMinMin || v > kBgKillMaxMin) { bad = YES; break; }
                valMin = v;
                hasMin = YES;
            } else if ([key isEqualToString:@"max"]) {
                if (hasMax || v < kBgKillMinMax || v > kBgKillMaxMax) { bad = YES; break; }
                valMax = v;
                hasMax = YES;
            } else if ([key isEqualToString:@"nofreeze"]) {
                if (hasNoFreeze || (v != 0 && v != 1)) { bad = YES; break; }
                valNoFreeze = (v == 1);
                hasNoFreeze = YES;
            } else {
                bad = YES;
                break;
            }
        }

        if (bad || !hasMin || !hasMax) {
            JPBgKillLine *l = [JPBgKillLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        JPBgKillRule *r = [JPBgKillRule new];
        r.bid = bid;
        r.enabled = enabled;
        r.min = valMin;
        r.max = valMax;
        r.noFreeze = valNoFreeze;
        r.lineIndex = (NSInteger)cfg.lines.count;

        JPBgKillLine *l = [JPBgKillLine new];
        l.rule = r;
        l.rawText = rawLine;
        [cfg.lines addObject:l];
        [cfg.rules addObject:r];
    }

    [cfg updateDuplicateRules];
    return cfg;
}

- (BOOL)saveToPath:(NSString *)path error:(NSError **)error {
    if (!path || path.length == 0) return NO;

    NSMutableArray<JPBgKillLine *> *newLines = [NSMutableArray array];
    NSMutableArray<NSString *> *outputLines = [NSMutableArray array];
    NSUInteger globalOutputIdx = NSNotFound;
    BOOL wroteKillFrozen = NO;

    for (JPBgKillLine *l in self.lines) {
        if (l.isGlobalLine) {
            NSString *gLine = [NSString stringWithFormat:@"global %@", self.isGlobalEnabled ? @"on" : @"off"];
            if (globalOutputIdx == NSNotFound) {
                globalOutputIdx = newLines.count;
            }
            [newLines addObject:l];
            [outputLines addObject:gLine];
        } else if (l.isKillFrozenLine) {
            if (self.killFrozen && !wroteKillFrozen) {
                wroteKillFrozen = YES;
                [newLines addObject:l];
                [outputLines addObject:@"kill_frozen=1"];
            }
        } else if ((l.isUnknownOrComment || !l.rule) && !l.isBandGateLine && JPIsKillFrozenRawLine(l.rawText)) {
            /* v0.9.4 P1-2: 保存时接管删除所有重复/非法 kill_frozen= 原始行，防次行晋升或双行并存 */
            continue;
        } else if (l.isBandGateLine || l.isUnknownOrComment || !l.rule) {
            [newLines addObject:l];
            [outputLines addObject:l.rawText ?: @""];
        } else {
            JPBgKillRule *r = l.rule;
            NSString *rLine = r.noFreeze
                ? [NSString stringWithFormat:@"bid:%@ %@ min=%ld max=%ld nofreeze=1",
                   r.bid, r.enabled ? @"on" : @"off", (long)r.min, (long)r.max]
                : [NSString stringWithFormat:@"bid:%@ %@ min=%ld max=%ld",
                   r.bid, r.enabled ? @"on" : @"off", (long)r.min, (long)r.max];
            [newLines addObject:l];
            [outputLines addObject:rLine];
        }
    }

    if (globalOutputIdx == NSNotFound) {
        JPBgKillLine *gl = [JPBgKillLine new];
        gl.isGlobalLine = YES;
        NSString *gLine = [NSString stringWithFormat:@"global %@", self.isGlobalEnabled ? @"on" : @"off"];
        [newLines insertObject:gl atIndex:0];
        [outputLines insertObject:gLine atIndex:0];
        globalOutputIdx = 0;
    }

    if (self.killFrozen && !wroteKillFrozen) {
        JPBgKillLine *kfl = [JPBgKillLine new];
        kfl.isKillFrozenLine = YES;
        [newLines insertObject:kfl atIndex:globalOutputIdx + 1];
        [outputLines insertObject:@"kill_frozen=1" atIndex:globalOutputIdx + 1];
    }

    NSMutableString *outStr = [NSMutableString string];
    if (outputLines.count > 0) {
        [outStr appendString:[outputLines componentsJoinedByString:@"\n"]];
        if (self.hasTrailingNewline) {
            [outStr appendString:@"\n"];
        }
    }

    NSString *tmpPath = [path stringByAppendingString:@".tmp"];
    NSError *localErr = nil;
    BOOL written = [outStr writeToFile:tmpPath atomically:NO encoding:NSUTF8StringEncoding error:&localErr];
    if (!written) {
        int e = errno;
        if (error) *error = localErr;
        JPAppLog(@"CFG_SAVE fail file=%@ code=%ld errno=%d",
                 path.lastPathComponent ?: @"bgkill.txt", (long)localErr.code, e);
        return NO;
    }

    if (rename(tmpPath.fileSystemRepresentation, path.fileSystemRepresentation) != 0) {
        int e = errno;
        if (error) {
            *error = [NSError errorWithDomain:NSPOSIXErrorDomain code:e userInfo:nil];
        }
        unlink(tmpPath.fileSystemRepresentation);
        JPAppLog(@"CFG_SAVE fail file=%@ code=%ld errno=%d",
                 path.lastPathComponent ?: @"bgkill.txt", (long)e, e);
        return NO;
    }
    JPPokeDaemon();

    for (NSUInteger i = 0; i < newLines.count; i++) {
        JPBgKillLine *l = newLines[i];
        l.rawText = outputLines[i];
        if (!l.isUnknownOrComment && l.rule) {
            l.rule.lineIndex = (NSInteger)i;
        }
    }
    self.lines = newLines;

    return YES;
}

- (JPBgKillRule *)ruleForBundleId:(NSString *)bid {
    if (!bid || bid.length == 0) return nil;
    for (JPBgKillLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            return l.rule;
        }
    }
    return nil;
}

- (void)setRule:(JPBgKillRule *)rule forBundleId:(NSString *)bid {
    if (!rule || !bid || bid.length == 0) return;
    rule.bid = bid;

    /* 优先按指针精确匹配（避免重复 bid 规则编辑第 2 条时误覆写第 1 条） */
    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPBgKillLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule == rule) {
            rule.lineIndex = (NSInteger)i;
            if ([self.rules indexOfObjectIdenticalTo:rule] == NSNotFound) {
                [self.rules addObject:rule];
            }
            [self updateDuplicateRules];
            return;
        }
    }

    /* 其次按 lineIndex + 同 bid 定位（与 JPPulseConfig / JPRestartConfig 对齐，避免重复行错位） */
    if (rule.lineIndex >= 0 && (NSUInteger)rule.lineIndex < self.lines.count) {
        JPBgKillLine *l = self.lines[(NSUInteger)rule.lineIndex];
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            JPBgKillRule *oldRule = l.rule;
            l.rule = rule;
            if (oldRule != rule) {
                NSUInteger rIdx = [self.rules indexOfObjectIdenticalTo:oldRule];
                if (rIdx != NSNotFound) {
                    self.rules[rIdx] = rule;
                } else {
                    [self.rules addObject:rule];
                }
            }
            [self updateDuplicateRules];
            return;
        }
    }

    /* 再次仅在单条匹配该 bid 时替换（非重复行场景） */
    JPBgKillLine *singleMatch = nil;
    NSUInteger singleIdx = 0;
    int matchCount = 0;
    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPBgKillLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            singleMatch = l;
            singleIdx = i;
            matchCount++;
        }
    }
    if (matchCount == 1 && singleMatch) {
        JPBgKillRule *oldRule = singleMatch.rule;
        singleMatch.rule = rule;
        rule.lineIndex = (NSInteger)singleIdx;
        if (oldRule != rule) {
            NSUInteger rIdx = [self.rules indexOfObjectIdenticalTo:oldRule];
            if (rIdx != NSNotFound) {
                self.rules[rIdx] = rule;
            } else {
                [self.rules addObject:rule];
            }
        }
        [self updateDuplicateRules];
        return;
    }

    JPBgKillLine *newLine = [JPBgKillLine new];
    newLine.rule = rule;
    rule.lineIndex = (NSInteger)self.lines.count;
    [self.lines addObject:newLine];
    [self.rules addObject:rule];
    [self updateDuplicateRules];
}

- (JPBgKillLine *)lineForRule:(JPBgKillRule *)rule {
    if (!rule) return nil;
    for (JPBgKillLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule == rule) return l;
    }
    if (rule.lineIndex >= 0 && (NSUInteger)rule.lineIndex < self.lines.count) {
        JPBgKillLine *l = self.lines[(NSUInteger)rule.lineIndex];
        if (l.rule == rule) return l;
    }
    return nil;
}

- (void)removeLine:(JPBgKillLine *)line {
    if (!line) return;
    [self.lines removeObject:line];
    if (line.rule) {
        [self.rules removeObject:line.rule];
    }
    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPBgKillLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule) {
            l.rule.lineIndex = (NSInteger)i;
        }
    }
    [self updateDuplicateRules];
}

- (void)updateDuplicateRules {
    NSMutableSet<NSString *> *seenBids = [NSMutableSet set];
    for (JPBgKillLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule) {
            JPBgKillRule *r = l.rule;
            if ([seenBids containsObject:r.bid]) {
                r.isDuplicate = YES;
            } else {
                r.isDuplicate = NO;
                [seenBids addObject:r.bid];
            }
        }
    }
}

@end


#pragma mark - Restart Models

const NSInteger kRestartMinThrMB = 50;
const NSInteger kRestartLowThrWarnMB = 100;


@implementation JPRestartRule
- (instancetype)init {
    self = [super init];
    if (self) {
        _lineIndex = -1;
    }
    return self;
}
@end


@implementation JPRestartLine
- (BOOL)isCommentOrEmpty {
    if (!self.isUnknownOrComment) return NO;
    NSString *trimmed = [self.rawText stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    return (trimmed.length == 0 || ([trimmed hasPrefix:@"#"] && ![trimmed hasPrefix:@"#off "]));
}
@end


@implementation JPRestartConfig

- (instancetype)init {
    self = [super init];
    if (self) {
        _lines = [NSMutableArray array];
        _rules = [NSMutableArray array];
        _hasTrailingNewline = YES;
    }
    return self;
}

+ (instancetype)loadFromPath:(NSString *)path {
    if (!path || path.length == 0) return nil;

    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm fileExistsAtPath:path]) {
        JPRestartConfig *cfg = [JPRestartConfig new];
        cfg.hasTrailingNewline = YES;
        return cfg;
    }

    NSString *raw = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    if (!raw) return nil;

    JPRestartConfig *cfg = [JPRestartConfig new];
    cfg.hasTrailingNewline = YES;
    if (raw.length == 0) return cfg;

    BOOL hasTrailingNewline = [raw hasSuffix:@"\n"] || [raw hasSuffix:@"\r"];
    NSString *normalized = [raw stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
    normalized = [normalized stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"];
    cfg.hasTrailingNewline = hasTrailingNewline;

    NSString *toSplit = hasTrailingNewline ? [normalized substringToIndex:normalized.length - 1] : normalized;
    NSArray<NSString *> *rawLines = [toSplit componentsSeparatedByString:@"\n"];
    uint64_t memcap = JPGetDeviceMemcapMB();

    for (NSString *rawLine in rawLines) {
        NSString *trimmed = [rawLine stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if ([trimmed hasSuffix:@"\r"]) {
            trimmed = [trimmed substringToIndex:trimmed.length - 1];
            trimmed = [trimmed stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        }

        if (trimmed.length == 0 || ([trimmed hasPrefix:@"#"] && ![trimmed hasPrefix:@"#off "])) {
            JPRestartLine *l = [JPRestartLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        BOOL isOff = [trimmed hasPrefix:@"#off "];
        NSString *ruleStr = isOff ? [trimmed substringFromIndex:5] : trimmed;
        ruleStr = [ruleStr stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];

        NSArray<NSString *> *rawTokens = [ruleStr componentsSeparatedByCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@" \t\r"]];
        NSMutableArray<NSString *> *tokens = [NSMutableArray array];
        for (NSString *t in rawTokens) {
            if (t.length > 0) [tokens addObject:t];
        }

        // C1 规范：每行 bid:<bid> thr=<MB> bg=<s> max=<n> relaunch=<0|1> [assert=<0|1>]
        if ((tokens.count != 5 && tokens.count != 6) || ![tokens[0] hasPrefix:@"bid:"]) {
            JPRestartLine *l = [JPRestartLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        NSString *bid = [tokens[0] substringFromIndex:4];
        if (bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            JPRestartLine *l = [JPRestartLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        BOOL hasThr = NO, hasBg = NO, hasMax = NO, hasRelaunch = NO, hasAllowAssert = NO;
        NSInteger valThr = 0, valBg = 0, valMax = 0, valRelaunch = 0, valAllowAssert = 0;
        BOOL bad = NO;

        for (NSUInteger k = 1; k < tokens.count; k++) {
            NSString *tok = tokens[k];
            NSRange eq = [tok rangeOfString:@"="];
            if (eq.location == NSNotFound || eq.location == 0 || eq.location == tok.length - 1) {
                bad = YES;
                break;
            }
            NSString *key = [tok substringToIndex:eq.location];
            NSString *valStr = [tok substringFromIndex:eq.location + 1];

            NSScanner *scanner = [NSScanner scannerWithString:valStr];
            long long v = 0;
            if (![scanner scanLongLong:&v] || ![scanner isAtEnd]) {
                bad = YES;
                break;
            }

            if ([key isEqualToString:@"thr"]) {
                if (hasThr || v < kRestartMinThrMB || (uint64_t)v > memcap) { bad = YES; break; }
                valThr = (NSInteger)v;
                hasThr = YES;
            } else if ([key isEqualToString:@"bg"]) {
                if (hasBg || v < 60 || v > 7200) { bad = YES; break; }
                valBg = (NSInteger)v;
                hasBg = YES;
            } else if ([key isEqualToString:@"max"]) {
                if (hasMax || v < 1 || v > 10) { bad = YES; break; }
                valMax = (NSInteger)v;
                hasMax = YES;
            } else if ([key isEqualToString:@"relaunch"]) {
                if (hasRelaunch || (v != 0 && v != 1)) { bad = YES; break; }
                valRelaunch = (NSInteger)v;
                hasRelaunch = YES;
            } else if ([key isEqualToString:@"assert"]) {
                if (hasAllowAssert || (v != 0 && v != 1)) { bad = YES; break; }
                valAllowAssert = (NSInteger)v;
                hasAllowAssert = YES;
            } else {
                bad = YES;
                break;
            }
        }

        if (bad || !hasThr || !hasBg || !hasMax || !hasRelaunch) {
            JPRestartLine *l = [JPRestartLine new];
            l.isUnknownOrComment = YES;
            l.rawText = rawLine;
            [cfg.lines addObject:l];
            continue;
        }

        JPRestartRule *r = [JPRestartRule new];
        r.bid = bid;
        r.thr = valThr;
        r.bg = valBg;
        r.max = valMax;
        r.relaunch = valRelaunch;
        r.allowAssert = valAllowAssert;
        r.isEnabled = !isOff;
        r.lineIndex = (NSInteger)cfg.lines.count;

        JPRestartLine *l = [JPRestartLine new];
        l.rule = r;
        l.rawText = rawLine;
        l.isUnknownOrComment = NO;
        [cfg.lines addObject:l];
        [cfg.rules addObject:r];
    }

    [cfg updateDuplicateRules];
    return cfg;
}

- (void)updateDuplicateRules {
    NSMutableSet<NSString *> *seenBids = [NSMutableSet set];
    for (JPRestartLine *line in self.lines) {
        if (!line.isUnknownOrComment && line.rule) {
            NSString *b = line.rule.bid;
            if ([seenBids containsObject:b]) {
                line.rule.isDuplicate = YES;
            } else {
                line.rule.isDuplicate = NO;
                [seenBids addObject:b];
            }
        }
    }
}

- (JPRestartRule *)ruleForBundleId:(NSString *)bid {
    if (bid.length == 0) return nil;
    for (JPRestartLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            return l.rule;
        }
    }
    return nil;
}

- (void)setRule:(JPRestartRule *)rule forBundleId:(NSString *)bid {
    if (bid.length == 0 || !rule) return;
    rule.bid = bid;

    // 1. 按行定位：优先按 rule 对象本身匹配所在行
    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPRestartLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule == rule) {
            rule.lineIndex = (NSInteger)i;
            l.rawText = nil;
            [self updateDuplicateRules];
            return;
        }
    }

    // 2. 按行定位：若 rule 指针因重新载入而变更，按记录的 lineIndex 定位
    if (rule.lineIndex >= 0 && (NSUInteger)rule.lineIndex < self.lines.count) {
        JPRestartLine *l = self.lines[(NSUInteger)rule.lineIndex];
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            NSUInteger idx = [self.rules indexOfObject:l.rule];
            if (idx != NSNotFound) {
                self.rules[idx] = rule;
            }
            l.rule = rule;
            l.rawText = nil;
            [self updateDuplicateRules];
            return;
        }
    }

    // 3. 若为单条已有规则更新（非重复行场景）
    JPRestartLine *singleMatch = nil;
    int matchCount = 0;
    for (JPRestartLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:bid]) {
            singleMatch = l;
            matchCount++;
        }
    }
    if (matchCount == 1 && singleMatch) {
        NSUInteger idx = [self.rules indexOfObject:singleMatch.rule];
        if (idx != NSNotFound) {
            self.rules[idx] = rule;
        }
        singleMatch.rule = rule;
        singleMatch.rawText = nil;
        rule.lineIndex = (NSInteger)[self.lines indexOfObject:singleMatch];
        [self updateDuplicateRules];
        return;
    }

    // 4. 新建规则行
    JPRestartLine *newLine = [JPRestartLine new];
    newLine.rule = rule;
    newLine.rawText = nil;
    newLine.isUnknownOrComment = NO;
    rule.lineIndex = (NSInteger)self.lines.count;
    [self.lines addObject:newLine];
    [self.rules addObject:rule];
    [self updateDuplicateRules];
}

- (JPRestartLine *)lineForRule:(JPRestartRule *)rule {
    if (!rule) return nil;

    // 1. 在 self.lines 里找 l.rule == rule 的行（按对象指针）
    for (JPRestartLine *l in self.lines) {
        if (!l.isUnknownOrComment && l.rule == rule) {
            return l;
        }
    }

    // 2. 找不到时，按 rule.lineIndex 取那一行，并核对 bid 一致
    if (rule.lineIndex >= 0 && (NSUInteger)rule.lineIndex < self.lines.count) {
        JPRestartLine *l = self.lines[(NSUInteger)rule.lineIndex];
        if (!l.isUnknownOrComment && l.rule && [l.rule.bid isEqualToString:rule.bid]) {
            return l;
        }
    }

    return nil;
}

- (void)removeLine:(JPRestartLine *)line {
    if (!line) return;
    if (line.rule) {
        [self.rules removeObject:line.rule];
    }
    [self.lines removeObject:line];
    for (NSUInteger i = 0; i < self.lines.count; i++) {
        JPRestartLine *l = self.lines[i];
        if (!l.isUnknownOrComment && l.rule) {
            l.rule.lineIndex = (NSInteger)i;
        }
    }
    [self updateDuplicateRules];
}

- (BOOL)saveToPath:(NSString *)path error:(NSError **)error {
    if (!path || path.length == 0) return NO;

    NSMutableArray<NSString *> *outputLines = [NSMutableArray array];
    for (JPRestartLine *l in self.lines) {
        if (l.isUnknownOrComment || !l.rule) {
            [outputLines addObject:l.rawText ?: @""];
        } else {
            JPRestartRule *r = l.rule;
            NSMutableString *rLine = [NSMutableString string];
            if (!r.isEnabled) {
                [rLine appendString:@"#off "];
            }
            [rLine appendFormat:@"bid:%@ thr=%ld bg=%ld max=%ld relaunch=%ld",
             r.bid, (long)r.thr, (long)r.bg, (long)r.max, (long)r.relaunch];
            if (r.allowAssert == 1) {
                [rLine appendString:@" assert=1"];
            }
            [outputLines addObject:rLine];
            l.rawText = rLine; // 沿用 0.7.3 保存逻辑：更新 rawText
        }
    }

    NSMutableString *outStr = [NSMutableString string];
    if (outputLines.count > 0) {
        [outStr appendString:[outputLines componentsJoinedByString:@"\n"]];
        if (self.hasTrailingNewline) {
            [outStr appendString:@"\n"];
        }
    }

    NSError *localErr = nil;
    BOOL ok = [outStr writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:&localErr];
    if (ok) {
        JPPokeDaemon();
    } else {
        int e = errno;
        if (error) *error = localErr;
        JPAppLog(@"CFG_SAVE fail file=%@ code=%ld errno=%d",
                 path.lastPathComponent ?: @"restart.txt", (long)localErr.code, e);
    }
    return ok;
}

+ (NSDictionary<NSString *, NSNumber *> *)loadAll7DayRestartCounts {
    NSMutableDictionary<NSString *, NSNumber *> *counts = [NSMutableDictionary dictionary];
    NSString *raw = [NSString stringWithContentsOfFile:kRestartState encoding:NSUTF8StringEncoding error:nil];
    if (!raw || raw.length == 0) return counts;

    NSArray<NSString *> *lines = [raw componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
    if (lines.count == 0) return counts;

    NSString *firstLine = [lines[0] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (![firstLine isEqualToString:@"v1"]) {
        return counts;
    }

    time_t now_wall = time(NULL);
    struct tm tm_now;
    localtime_r(&now_wall, &tm_now);
    int y_now = tm_now.tm_year + 1900;
    int m_now = tm_now.tm_mon + 1;
    int d_now = tm_now.tm_mday;

    struct tm cur_tm = {0};
    cur_tm.tm_year = y_now - 1900;
    cur_tm.tm_mon = m_now - 1;
    cur_tm.tm_mday = d_now;
    cur_tm.tm_hour = 12;
    cur_tm.tm_isdst = -1;
    time_t cur_midday = mktime(&cur_tm);

    for (NSUInteger i = 1; i < lines.count; i++) {
        NSString *line = [lines[i] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if (line.length == 0 || [line hasPrefix:@"#"] || [line hasPrefix:@"last "]) continue;
        if (![line hasPrefix:@"bid:"]) continue;

        NSArray<NSString *> *parts = [line componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSMutableArray<NSString *> *tokens = [NSMutableArray array];
        for (NSString *p in parts) {
            if (p.length > 0) [tokens addObject:p];
        }
        if (tokens.count != 3) continue;

        NSString *lineBid = [tokens[0] substringFromIndex:4];
        if (lineBid.length == 0) continue;

        NSString *dateStr = tokens[1];
        int ey = 0, em = 0, ed = 0;
        if (sscanf(dateStr.UTF8String, "%4d-%2d-%2d", &ey, &em, &ed) != 3) continue;

        struct tm e_tm = {0};
        e_tm.tm_year = ey - 1900;
        e_tm.tm_mon = em - 1;
        e_tm.tm_mday = ed;
        e_tm.tm_hour = 12;
        e_tm.tm_isdst = -1;
        time_t e_midday = mktime(&e_tm);

        if (e_midday != (time_t)-1 && cur_midday != (time_t)-1) {
            double sec_diff = difftime(cur_midday, e_midday);
            long diffDays = (long)((sec_diff + 43200.0) / 86400.0);
            if (diffDays >= 0 && diffDays <= 6) {
                NSInteger val = [tokens[2] integerValue];
                NSInteger cur = [counts[lineBid] integerValue];
                counts[lineBid] = @(cur + val);
            }
        }
    }
    return counts;
}

+ (NSInteger)load7DayRestartCountForBundleId:(NSString *)bid {
    if (bid.length == 0) return 0;
    NSDictionary<NSString *, NSNumber *> *counts = [self loadAll7DayRestartCounts];
    return [counts[bid] integerValue];
}

+ (NSInteger)loadWarnThresholdForBundleId:(NSString *)bid pathFragment:(NSString *)frag {
    if (bid.length == 0) return 0;
    JPPulseConfig *pcfg = [JPPulseConfig loadFromPath:kPulseConfig];
    JPPulseRule *pr = [pcfg ruleForBundleId:bid];
    if (pr && pr.enabled) {
        return pr.target;
    }
    return 0;
}

@end

