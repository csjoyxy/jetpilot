/*
 * JPModels.h — 共享路径常量、范围常量、通用 C 辅助函数与数据/配置模型
 */

#import <UIKit/UIKit.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

extern NSString *const kDir;
extern NSString *const kConfig;
extern NSString *const kConfigBackup;
extern NSString *const kMigrationDeclined;
extern NSString *const kFlag;
extern NSString *const kStatus;
extern NSString *const kPidFile;
extern NSString *const kLogFile;
extern NSString *const kLogOldFile;
extern NSString *const kAppLogFile;
extern NSString *const kAppLogOldFile;
extern NSString *const kExportDir;

extern NSString *const kMemPressureState;

extern NSString *const kRestartConfig;
extern NSString *const kRestartState;

extern NSString *const kPulseConfig;
extern NSString *const kPulseState;
/* DIAG2: 用户可见「测试模式」配置文件（单行 level=off|basic|detailed|full） */
extern NSString *const kDiagConfig;
extern NSString *const kBgKillConfig;
extern NSString *const kBandsReqPath;
extern NSString *const kBandsReqTmpPath;
extern NSString *const kBandsPath;
extern NSString *const kCrashReporterDir;

extern const NSInteger kPulseMinTargetMB;
extern const NSInteger kPulseMaxTargetMB;
extern const NSInteger kPulseMinNMin;
extern const NSInteger kPulseMaxNMin;
extern const NSInteger kPulseMinDelayS;
extern const NSInteger kPulseMaxDelayS;
extern const NSInteger kPulseMaxDelaySWake;

extern const NSInteger kBgKillMinMin;
extern const NSInteger kBgKillMaxMin;
extern const NSInteger kBgKillMinMax;
extern const NSInteger kBgKillMaxMax;
extern const NSInteger kBgKillDefaultMin;
extern const NSInteger kBgKillDefaultMax;
extern const NSInteger kBgKillMaxRules;

extern const NSInteger kRestartMinThrMB;
extern const NSInteger kRestartLowThrWarnMB;

@interface JPBandsProcess : NSObject
@property (nonatomic, copy) NSString *bundleId;
@property (nonatomic, copy) NSString *procLabel;
@property (nonatomic, assign) pid_t pid;
@property (nonatomic, assign) NSInteger curBand;
@property (nonatomic, assign) BOOL isOurs;
@property (nonatomic, assign) BOOL hasOrig;
@property (nonatomic, assign) NSInteger origBand;
@property (nonatomic, assign) BOOL hasFp;
@property (nonatomic, assign) NSInteger fpMb;
- (NSString *)bandDescription;
@end

@interface JPBandsSnapshot : NSObject
@property (nonatomic, copy) NSString *reqToken;
@property (nonatomic, copy) NSString *updatedTime;
@property (nonatomic, copy) NSArray<JPBandsProcess *> *processes;
@property (nonatomic, assign) BOOL timedOut;
+ (void)requestSnapshotWithCompletion:(void (^)(JPBandsSnapshot *snapshot))completion;
+ (JPBandsSnapshot *)parseSnapshotContent:(NSString *)content expectedToken:(NSString *)expectedToken;
- (JPBandsProcess *)bestProcessForBundleId:(NSString *)bundleId;
@end

typedef NS_ENUM(NSInteger, JPDaemonState) {
    JPDaemonStateRunning,
    JPDaemonStateStopped,   /* 用户主动停止：running.flag 不在 */
    JPDaemonStateDead,      /* flag 在，但开机后没跑过 / 进程已退出 */
};

extern time_t JPBootTime(void);

extern NSString *DefaultConfig(void);

extern NSString *BandDescription(NSInteger band);

extern NSString *FormatShortTimestamp(NSString *raw);

extern NSString *ErrnoName(int err);

extern void JPAppLog(NSString *fmt, ...) NS_FORMAT_FUNCTION(1, 2);
extern BOOL JPIsPidJetpilotdEx(pid_t pid, int *ppRcOut, int *ppErrnoOut);

typedef NS_ENUM(NSInteger, JPPidCheckResult) {
    JPPidCheckMatch   = 1,   /* proc_pidpath 成功且进程名为 jetpilotd */
    JPPidCheckNoMatch = 0,   /* pid<=0、ESRCH 或进程名明确非 jetpilotd */
    JPPidCheckUnknown = -1,  /* EPERM 等权限未知错误：不得误判已退、不得删 pid 文件 */
};
extern JPPidCheckResult JPCheckPidJetpilotd(pid_t pid, int *ppRcOut, int *ppErrnoOut);

extern void JPPokeDaemon(void);
extern BOOL JPWriteConfigAndPoke(NSString *content, NSError **errorOut);

typedef NS_ENUM(NSInteger, JPRuleType) {
    JPRuleTypeProtect,
    JPRuleTypeDemote
};

@interface JPRule : NSObject
@property (nonatomic, assign) JPRuleType type;
@property (nonatomic, copy) NSString *pathFragment;
@property (nonatomic, assign) NSInteger targetBand;
@property (nonatomic, assign) BOOL mainOnly;
@property (nonatomic, copy) NSString *displayName;
@property (nonatomic, assign) BOOL isConflict;
@property (nonatomic, copy) NSArray<NSString *> *conflictAppNames;
@property (nonatomic, assign) BOOL isDuplicate;
@property (nonatomic, assign) BOOL isConflictWithDemote;
@property (nonatomic, assign) BOOL hasSameBand;
@end

@interface JPProtectedApp : NSObject
@property (nonatomic, copy) NSString *pathFragment;
@property (nonatomic, assign) pid_t pid;
@property (nonatomic, assign) NSInteger currentBand;
@property (nonatomic, assign) NSInteger targetBand;
@property (nonatomic, copy) NSString *procLabel;   /* nil = 旧守护进程未提供 */
@property (nonatomic, copy) NSString *bundleId;    /* 主 App Bundle ID，nil = 读失败或旧 daemon */
@end

@interface JPPulseAppState : NSObject
@property (nonatomic, copy) NSString *bid;
@property (nonatomic, assign) NSInteger dayCount;
@property (nonatomic, assign) BOOL trippedToday;
@property (nonatomic, assign) BOOL unresponsive;
@end

@interface JPBgKillAppState : NSObject
@property (nonatomic, copy) NSString *bid;
@property (nonatomic, assign) NSInteger today;
@property (nonatomic, copy) NSString *last;
@end

@interface JPStatusInfo : NSObject
@property (nonatomic, copy) NSString *updated;
@property (nonatomic, assign) NSInteger protectRules;
@property (nonatomic, assign) NSInteger demoteRules;
@property (nonatomic, assign) NSInteger protectedPids;
@property (nonatomic, assign) NSInteger demotedPids;
@property (nonatomic, assign) unsigned long reassertsTotal;
@property (nonatomic, copy) NSArray<JPProtectedApp *> *protectedApps;
@property (nonatomic, assign) BOOL hasProtectedAppLines;
@property (nonatomic, copy) NSArray<JPProtectedApp *> *demotedApps;
@property (nonatomic, assign) BOOL hasDemotedAppLines;
@property (nonatomic, assign) BOOL bidSupport;      /* 守护进程是否支持 bid: 规则 */
@property (nonatomic, assign) BOOL restartSupport;  /* 守护进程是否支持超内存重启 (restart.txt) */
@property (nonatomic, assign) BOOL pulseSupport;    /* 守护进程是否支持后台释放 (pulse.txt) */
@property (nonatomic, assign) NSInteger pulseToday; /* 当天全局 pulse 次数 (v0.7.8 C2-7) */
@property (nonatomic, assign) NSInteger pulseCfgBad;/* pulse.txt 无效行数 (v0.7.8 C2-7) */
@property (nonatomic, assign) BOOL pulseCorrupt;    /* pulse 状态文件恢复异常 (v0.7.8 C2-5/Q5) */
@property (nonatomic, copy) NSString *pulseCorruptBid;
@property (nonatomic, copy) NSDictionary<NSString *, JPPulseAppState *> *pulseAppStates;
@property (nonatomic, assign) BOOL bgkillSupport;   /* 守护进程是否支持后台定时清理 (bgkill.txt) */
@property (nonatomic, assign) BOOL bgkillMaster;    /* 守护进程后台定时清理总开关 */
@property (nonatomic, assign) NSInteger bgkillCfgBad;/* bgkill.txt 无效行数 */
@property (nonatomic, copy) NSDictionary<NSString *, JPBgKillAppState *> *bgkillAppStates;
@property (nonatomic, copy) NSString *version;       /* 守护进程版本号 (v0.7.8 C1-V) */
@property (nonatomic, copy) NSString *commit;        /* 守护进程 commit 哈希 (v0.7.8 C1-V) */
@property (nonatomic, assign) NSInteger cfgBad;      /* restart.txt 无效行数 (v0.7.8 C1-N6) */
@property (nonatomic, assign) unsigned long setFailTotal;
@property (nonatomic, assign) BOOL hasSetFailTotal;
@property (nonatomic, assign) int lastErrorErrno;
@property (nonatomic, copy) NSString *lastErrorText;
@property (nonatomic, assign) pid_t lastErrorPid;
@property (nonatomic, assign) int lastErrorTarget;
@property (nonatomic, copy) NSString *lastErrorTime;
@property (nonatomic, assign) BOOL hasLastError;
@property (nonatomic, copy) NSString *diagEffective;       /* 守护进程实际生效测试模式 (v0.9.3) */
@property (nonatomic, assign) BOOL diagFallback;           /* 是否满 24h 自动回落为 off (v0.9.3) */
@property (nonatomic, copy) NSString *loglevelEffective;   /* 守护进程实际生效日志等级 (v0.9.3) */
@property (nonatomic, assign) BOOL loglevelFallback;       /* 是否满 24h 自动回落为 info (v0.9.3) */
+ (JPStatusInfo *)loadCurrentStatus;
+ (JPProtectedApp *)parseProtectedAppLine:(NSString *)line;
+ (JPProtectedApp *)parseProtectedAppLine:(NSString *)line prefix:(NSString *)prefix;
@end

extern BOOL JPCheckVersionOrCommitMismatch(JPStatusInfo *st, NSString *appVersion, NSString *appCommit);

@interface JPInstalledApp : NSObject
@property (nonatomic, copy) NSString *displayName;
@property (nonatomic, copy) NSString *bundleName;
@property (nonatomic, copy) NSString *bundleId;
@property (nonatomic, copy) NSString *pathFragment;
@property (nonatomic, copy) NSString *appDirPath;
- (UIImage *)icon;
+ (NSArray<JPInstalledApp *> *)scanInstalledApps;
@end

extern UIImage *JPIconForFragment(NSString *frag, NSArray<JPInstalledApp *> *installedApps);

extern BOOL JPIsAppInstalled(NSString *frag, NSArray<JPInstalledApp *> *installedApps);

extern BOOL JPIsRestartBlockedBundleId(NSString *bid);

extern uint64_t JPGetDeviceMemcapMB(void);

@interface JPPulseRule : NSObject
@property (nonatomic, copy) NSString *bid;
@property (nonatomic, assign) BOOL enabled;      // YES: on, NO: off
@property (nonatomic, assign) NSInteger target;  // MB: 100 ~ 1500
@property (nonatomic, assign) NSInteger n;       // min: 0 ~ 60
@property (nonatomic, assign) NSInteger daymax;  // times: 1 ~ 100
@property (nonatomic, assign) NSInteger delay;   // 秒: 0 ~ 20 (默认 10；wake=1 时 0 ~ 600)
@property (nonatomic, assign) BOOL wake;         // YES: 延时唤醒释放 (wake=1)
@property (nonatomic, copy) NSString *displayName;
@property (nonatomic, assign) NSInteger lineIndex;
@property (nonatomic, assign) BOOL isDuplicate;     // 重复规则标记
@end

@interface JPPulseLine : NSObject
@property (nonatomic, copy) NSString *rawText;
@property (nonatomic, strong) JPPulseRule *rule;
@property (nonatomic, assign) BOOL isUnknownOrComment;
- (BOOL)isCommentOrEmpty;
@end

@interface JPPulseConfig : NSObject
@property (nonatomic, assign) BOOL hasTrailingNewline;
@property (nonatomic, strong) NSMutableArray<JPPulseLine *> *lines;
@property (nonatomic, strong) NSMutableArray<JPPulseRule *> *rules;
+ (instancetype)loadFromPath:(NSString *)path;
- (BOOL)saveToPath:(NSString *)path error:(NSError **)error;
- (JPPulseRule *)ruleForBundleId:(NSString *)bid;
- (void)setRule:(JPPulseRule *)rule forBundleId:(NSString *)bid;
- (JPPulseLine *)lineForRule:(JPPulseRule *)rule;
- (void)removeLine:(JPPulseLine *)line;
- (void)updateDuplicateRules;
@end

@interface JPBgKillRule : NSObject
@property (nonatomic, copy) NSString *bid;
@property (nonatomic, assign, getter=isEnabled) BOOL enabled;
@property (nonatomic, assign) NSInteger min;                      // 分钟: 0 ~ 720
@property (nonatomic, assign) NSInteger max;                      // 每天次数: 1 ~ 30
@property (nonatomic, assign) BOOL noFreeze;                      // 禁止系统冻结 (nofreeze=1)
@property (nonatomic, copy) NSString *displayName;
@property (nonatomic, assign) NSInteger lineIndex;
@property (nonatomic, assign) BOOL isDuplicate;
@end

@interface JPBgKillLine : NSObject
@property (nonatomic, copy) NSString *rawText;
@property (nonatomic, strong) JPBgKillRule *rule;
@property (nonatomic, assign) BOOL isGlobalLine;
@property (nonatomic, assign) BOOL isBandGateLine;
@property (nonatomic, assign) BOOL isKillFrozenLine;
@property (nonatomic, assign) BOOL isUnknownOrComment;
- (BOOL)isCommentOrEmpty;
@end

@interface JPBgKillConfig : NSObject
@property (nonatomic, assign) BOOL isGlobalEnabled;
@property (nonatomic, assign) BOOL killFrozen;
@property (nonatomic, assign) BOOL hasTrailingNewline;
@property (nonatomic, strong) NSMutableArray<JPBgKillLine *> *lines;
@property (nonatomic, strong) NSMutableArray<JPBgKillRule *> *rules;
+ (instancetype)loadFromPath:(NSString *)path;
- (BOOL)saveToPath:(NSString *)path error:(NSError **)error;
- (JPBgKillRule *)ruleForBundleId:(NSString *)bid;
- (void)setRule:(JPBgKillRule *)rule forBundleId:(NSString *)bid;
- (JPBgKillLine *)lineForRule:(JPBgKillRule *)rule;
- (void)removeLine:(JPBgKillLine *)line;
- (void)updateDuplicateRules;
@end

@interface JPRestartRule : NSObject
@property (nonatomic, copy) NSString *bid;
@property (nonatomic, assign) NSInteger thr;        // MB, 50 ~ memcap
@property (nonatomic, assign) NSInteger bg;         // 秒, 60 ~ 7200
@property (nonatomic, assign) NSInteger max;        // 每天最多几次, 1 ~ 10
@property (nonatomic, assign) NSInteger relaunch;   // 0 或 1
@property (nonatomic, assign) NSInteger allowAssert;// 0 或 1（允许后台断言态如蓝牙 40/75 档重启）
@property (nonatomic, assign) BOOL isEnabled;       // YES=生效, NO=#off
@property (nonatomic, assign) BOOL isDuplicate;     // 重复规则标记
@property (nonatomic, copy) NSString *displayName;  // App 显示名称
@property (nonatomic, assign) NSInteger lineIndex;  // 行定位 (M1')
@end

@interface JPRestartLine : NSObject
@property (nonatomic, copy) NSString *rawText;
@property (nonatomic, strong) JPRestartRule *rule;
@property (nonatomic, assign) BOOL isUnknownOrComment;
- (BOOL)isCommentOrEmpty;
@end

@interface JPRestartConfig : NSObject
@property (nonatomic, assign) BOOL hasTrailingNewline;
@property (nonatomic, strong) NSMutableArray<JPRestartLine *> *lines;
@property (nonatomic, strong) NSMutableArray<JPRestartRule *> *rules;
+ (instancetype)loadFromPath:(NSString *)path;
- (BOOL)saveToPath:(NSString *)path error:(NSError **)error;
- (JPRestartRule *)ruleForBundleId:(NSString *)bid;
- (void)setRule:(JPRestartRule *)rule forBundleId:(NSString *)bid;
- (JPRestartLine *)lineForRule:(JPRestartRule *)rule;
- (void)removeLine:(JPRestartLine *)line;
- (void)updateDuplicateRules;
+ (NSDictionary<NSString *, NSNumber *> *)loadAll7DayRestartCounts;
+ (NSInteger)load7DayRestartCountForBundleId:(NSString *)bid;
+ (NSInteger)loadWarnThresholdForBundleId:(NSString *)bid pathFragment:(NSString *)frag;
@end

