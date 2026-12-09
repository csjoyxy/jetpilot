/*
 * JPDaemonManager.h — 守护进程启停探测、Matching 辅助与 Jetsam 统计模型
 */

#import "JPModels.h"

@interface JPDaemonManager : NSObject
+ (JPDaemonState)daemonStateWithLastSpawnTime:(CFAbsoluteTime)lastSpawnTime;
+ (int)startDaemonWithLastSpawnTime:(CFAbsoluteTime *)lastSpawnTimeOut;
+ (void)stopDaemon;
+ (void)runProbeDiagnosticsFromViewController:(UIViewController *)vc;
+ (BOOL)precheckDaemonWithRc:(int *)rcOut exitOut:(int *)exitOut sigOut:(int *)sigOut errOut:(int *)errOut reason:(NSString **)reasonOut;
+ (void)precheckDaemonAsyncWithCompletion:(void (^)(BOOL passed, int rc, int exitCode, int sig, int err, NSString *reason))completion;
+ (void)handleSpawnFailure:(int)rc fromViewController:(UIViewController *)vc;
@end

extern NSString *ResolveDisplayNameHelper(NSString *frag, NSArray<JPInstalledApp *> *apps);

@interface JPJetsamDaySummary : NSObject
@property (nonatomic, copy) NSString *dateKey;
@property (nonatomic, copy) NSString *dateFormatted;
@property (nonatomic, copy) NSString *displayName;
@property (nonatomic, copy) NSString *pathFragment;
@property (nonatomic, assign) NSInteger killCount;
@property (nonatomic, copy) NSString *primaryReason;
@end

@interface JPKilledStatsInfo : NSObject
@property (nonatomic, assign) NSInteger totalKills;
@property (nonatomic, copy) NSArray<JPJetsamDaySummary *> *daySummaries;
@property (nonatomic, assign) NSInteger skippedFilesCount;
@property (nonatomic, assign) BOOL available;
+ (JPKilledStatsInfo *)loadStatsForRules:(NSArray<JPRule *> *)rules installedApps:(NSArray<JPInstalledApp *> *)apps;
@end

