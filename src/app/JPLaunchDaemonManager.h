/*
 * JPLaunchDaemonManager.h — 越狱 LaunchDaemon 伴侣控制层接口（零 dylib 注入）
 */

#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>

typedef NS_ENUM(NSInteger, JPJBEnvState) {
    JPJBEnvNone     = 0,  /* 无 .jbroot-* 且无 /var/jb（纯非越狱 TrollStore 设备） */
    JPJBEnvInactive = 1,  /* 盘上有越狱目录，但 launchctl 不可执行（当前处于未越狱态） */
    JPJBEnvActive   = 2,  /* 越狱已激活，persona(uid=0) 执行 launchctl list 成功 */
};

typedef NS_ENUM(NSInteger, JPJBPlistState) {
    JPJBPlistNotInstalled = 0,
    JPJBPlistSynced       = 1,
    JPJBPlistStalePath    = 2,
    JPJBPlistCorrupt      = 3,
};

extern NSString *const JPLaunchDaemonStateDidChangeNotification;

@interface JPJBLaunchdSnapshot : NSObject
@property (nonatomic, assign) JPJBEnvState envState;
@property (nonatomic, assign) JPJBPlistState plistState;
@property (nonatomic, assign) BOOL jobLoaded;       /* launchctl print system/com.lili.jetpilotd == 0 */
@property (nonatomic, assign) BOOL isRootHide;
@property (nonatomic, copy) NSString *jbrootPath;
@property (nonatomic, copy) NSString *launchctlPath;
@property (nonatomic, copy) NSString *plistPath;
@property (nonatomic, copy) NSString *plistProgramPath;
@end

@interface JPLaunchDaemonManager : NSObject
+ (instancetype)sharedManager;
- (JPJBLaunchdSnapshot *)cachedSnapshot; /* 零 spawn！供 3 秒 refreshStatus 安全读取 */
- (void)refreshStatusAsyncWithCompletion:(void (^)(JPJBLaunchdSnapshot *snapshot))completion;

/* 安装/启用或同步升级 plist + 接管运行（内部先 precheckDaemon，若已有非 launchd 进程先平滑停净再 bootstrap） */
- (void)installOrSyncAndStart:(BOOL)shouldStart
                   completion:(void (^)(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot))completion;

/* 卸载：bootout + jetpilotd --jb-remove-plist（不删规则配置，不影响 TrollStore 使用） */
- (void)uninstallWithCompletion:(void (^)(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot))completion;

/* 供 JPDaemonManager 桥接 */
- (int)startManagedDaemonWithBinaryPath:(NSString *)daemonBin
                       lastSpawnTimeOut:(CFAbsoluteTime *)lastSpawnTimeOut
                             handledOut:(BOOL *)handledOut;
- (void)bootoutIfActiveAsync;
@end
