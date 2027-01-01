/*
 * JPSLCManager.m — CoreLocation Significant Location Changes (SLC) 静默自启实现
 */

#import "JPSLCManager.h"
#import "JPDaemonManager.h"

NSString *const kJPSLCAutostartEnabledKey = @"jp_slc_autostart_enabled";
NSString *const JPSLCManagerStateDidChangeNotification = @"JPSLCManagerStateDidChangeNotification";

static const CFAbsoluteTime kJPSLCSpawnThrottleSec = 30.0;

@interface JPSLCManager ()
@property (nonatomic, strong) CLLocationManager *locationManager;
@property (nonatomic, assign) BOOL monitoringActive;
@property (nonatomic, assign) BOOL pendingUpgradeToAlways;
@property (nonatomic, assign) CFAbsoluteTime lastSpawnAttemptTime;
@end

@implementation JPSLCManager

+ (instancetype)sharedManager {
    static JPSLCManager *instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        instance = [JPSLCManager new];
    });
    return instance;
}

- (BOOL)isEnabled {
    return [[NSUserDefaults standardUserDefaults] boolForKey:kJPSLCAutostartEnabledKey];
}

- (CLLocationManager *)ensureLocationManager {
    if (!self.locationManager) {
        CLLocationManager *mgr = [CLLocationManager new];
        mgr.delegate = self;
        mgr.pausesLocationUpdatesAutomatically = NO;
        self.locationManager = mgr;
    }
    return self.locationManager;
}

- (CLAuthorizationStatus)currentAuthorizationStatus {
    if (self.locationManager) {
        return self.locationManager.authorizationStatus;
    }
    /* 未启用开关时不创建 CLLocationManager，避免无谓触发定位栈初始化 */
    if (![self isEnabled]) {
        return kCLAuthorizationStatusNotDetermined;
    }
    return [self ensureLocationManager].authorizationStatus;
}

- (BOOL)needsAlwaysPermissionPrompt {
    if (![self isEnabled]) return NO;
    CLAuthorizationStatus st = [self currentAuthorizationStatus];
    return (st != kCLAuthorizationStatusAuthorizedAlways);
}

- (NSString *)statusSummaryText {
    if (![self isEnabled]) {
        return @"已关闭 · 不注册定位监听，零后台开销";
    }
    if (![CLLocationManager significantLocationChangeMonitoringAvailable]) {
        return @"当前设备不支持重大位置变更监听";
    }
    CLAuthorizationStatus st = [self currentAuthorizationStatus];
    switch (st) {
        case kCLAuthorizationStatusAuthorizedAlways:
            return @"已开启 · 仅在重启或守护进程意外退出时静默拉起（复用基站切换，不开 GPS）";
        case kCLAuthorizationStatusAuthorizedWhenInUse:
            return @"当前仅允许「使用期间」定位，需在系统设置改为「始终」才能后台静默拉起";
        case kCLAuthorizationStatusDenied:
        case kCLAuthorizationStatusRestricted:
            return @"定位权限未开启，请在系统设置中将 JetPilot 定位权限改为「始终」";
        case kCLAuthorizationStatusNotDetermined:
        default:
            return @"等待授予「始终」定位权限以启用后台静默拉起";
    }
}

- (UIColor *)statusSummaryColor {
    if (![self isEnabled]) {
        return UIColor.secondaryLabelColor;
    }
    CLAuthorizationStatus st = [self currentAuthorizationStatus];
    if (st == kCLAuthorizationStatusAuthorizedAlways &&
        [CLLocationManager significantLocationChangeMonitoringAvailable]) {
        return UIColor.systemGreenColor;
    }
    return UIColor.systemOrangeColor;
}

- (void)postStateChangedNotification {
    dispatch_block_t block = ^{
        [[NSNotificationCenter defaultCenter] postNotificationName:JPSLCManagerStateDidChangeNotification object:self];
    };
    if ([NSThread isMainThread]) {
        block();
    } else {
        dispatch_async(dispatch_get_main_queue(), block);
    }
}

- (void)startMonitoringIfAuthorized {
    if (![self isEnabled]) return;
    if (![CLLocationManager significantLocationChangeMonitoringAvailable]) return;
    CLLocationManager *mgr = [self ensureLocationManager];
    CLAuthorizationStatus st = mgr.authorizationStatus;
    /* iOS 16 下 SLC 跨终止/重启冷启唤醒需要「始终」定位权限；
     * 仅「使用期间」不提前挂后台监听，避免多余蓝色定位条且仍无法冷启。 */
    if (st == kCLAuthorizationStatusAuthorizedAlways) {
        mgr.allowsBackgroundLocationUpdates = YES;
        mgr.pausesLocationUpdatesAutomatically = NO;
        if (!self.monitoringActive) {
            [mgr startMonitoringSignificantLocationChanges];
            self.monitoringActive = YES;
        }
    } else if (self.monitoringActive) {
        [mgr stopMonitoringSignificantLocationChanges];
        mgr.allowsBackgroundLocationUpdates = NO;
        self.monitoringActive = NO;
    }
}

- (void)stopMonitoringAndTearDown {
    if (self.locationManager) {
        [self.locationManager stopMonitoringSignificantLocationChanges];
        self.locationManager.allowsBackgroundLocationUpdates = NO;
        self.locationManager.delegate = nil;
        self.locationManager = nil;
    }
    self.monitoringActive = NO;
    self.pendingUpgradeToAlways = NO;
}

- (void)setEnabled:(BOOL)enabled
fromViewController:(UIViewController *)vc
        completion:(void (^)(BOOL effectiveEnabled))completion {
    if (!enabled) {
        [[NSUserDefaults standardUserDefaults] setBool:NO forKey:kJPSLCAutostartEnabledKey];
        [self stopMonitoringAndTearDown];
        [self postStateChangedNotification];
        if (completion) completion(NO);
        return;
    }

    if (![CLLocationManager significantLocationChangeMonitoringAvailable]) {
        [[NSUserDefaults standardUserDefaults] setBool:NO forKey:kJPSLCAutostartEnabledKey];
        [self stopMonitoringAndTearDown];
        [self postStateChangedNotification];
        if (vc && !vc.presentedViewController) {
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"无法启用自动拉起"
                                                                           message:@"当前设备不支持 CoreLocation 重大位置变更（SLC）监听。"
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [vc presentViewController:alert animated:YES completion:nil];
        }
        if (completion) completion(NO);
        return;
    }

    [[NSUserDefaults standardUserDefaults] setBool:YES forKey:kJPSLCAutostartEnabledKey];

    CLLocationManager *mgr = [self ensureLocationManager];
    CLAuthorizationStatus st = mgr.authorizationStatus;
    if (st == kCLAuthorizationStatusNotDetermined) {
        self.pendingUpgradeToAlways = YES;
        [mgr requestWhenInUseAuthorization];
    } else if (st == kCLAuthorizationStatusAuthorizedWhenInUse) {
        self.pendingUpgradeToAlways = NO;
        [mgr requestAlwaysAuthorization];
    } else if (st == kCLAuthorizationStatusAuthorizedAlways) {
        self.pendingUpgradeToAlways = NO;
        [self startMonitoringIfAuthorized];
    } else if ((st == kCLAuthorizationStatusDenied || st == kCLAuthorizationStatusRestricted) &&
               vc && !vc.presentedViewController) {
        __weak typeof(self) weakSelf = self;
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"需要「始终」定位权限"
                                                                       message:@"请在系统设置 → JetPilot → 位置 中选择「始终」。仅用于系统基站切换时后台静默恢复守护进程，不开 GPS、不采集位置。"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"前往设置" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
            [weakSelf openSystemSettings];
        }]];
        [alert addAction:[UIAlertAction actionWithTitle:@"稍后" style:UIAlertActionStyleCancel handler:nil]];
        [vc presentViewController:alert animated:YES completion:nil];
    }

    [self postStateChangedNotification];
    if (completion) completion(YES);
}

- (void)reconcileMonitoringState {
    if (![self isEnabled]) {
        [self stopMonitoringAndTearDown];
        return;
    }
    [self startMonitoringIfAuthorized];
    [self postStateChangedNotification];
}

- (BOOL)ensureDaemonAliveIfDeadWithReason:(NSString *)reason {
    if (![self isEnabled]) {
        JPAppLog(@"SLC_SKIP reason=%@ enabled=0 state=na throttled=0", reason ?: @"slc");
        return NO;
    }

    /* 30 秒内存节流，防止短时间多次定位回调并发尝试拉起 */
    CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    if (self.lastSpawnAttemptTime > 0 && (now - self.lastSpawnAttemptTime) < kJPSLCSpawnThrottleSec) {
        JPAppLog(@"SLC_SKIP reason=%@ enabled=1 state=na throttled=1", reason ?: @"slc");
        return NO;
    }

    /* 仅当 running.flag 存在但进程已死/开机未启（JPDaemonStateDead）才静默拉起；
     * JPDaemonStateStopped（用户手动停止）与 JPDaemonStateRunning 一律直接返回。 */
    JPDaemonState state = [JPDaemonManager daemonStateWithLastSpawnTime:0];
    if (state != JPDaemonStateDead) {
        const char *stStr = (state == JPDaemonStateRunning) ? "running" : "stopped";
        JPAppLog(@"SLC_SKIP reason=%@ enabled=1 state=%s throttled=0", reason ?: @"slc", stStr);
        return NO;
    }

    self.lastSpawnAttemptTime = now;
    [NSFileManager.defaultManager removeItemAtPath:kPidFile error:nil];
    int rc = [JPDaemonManager startDaemonWithLastSpawnTime:NULL];
    JPAppLog(@"SLC_RELAUNCH reason=%@ rc=%d", reason ?: @"slc", rc);
    if (rc == 0) {
        NSLog(@"[JetPilot SLC] silent relaunch succeeded (reason=%@)", reason ?: @"slc");
        return YES;
    } else {
        NSLog(@"[JetPilot SLC] silent relaunch failed rc=%d (reason=%@)", rc, reason ?: @"slc");
        return NO;
    }
}

- (BOOL)handleBackgroundLocationLaunch {
    if (![self isEnabled]) {
        JPAppLog(@"SLC_SKIP reason=launch_location enabled=0 state=na throttled=0");
        [self stopMonitoringAndTearDown];
        return NO;
    }
    [self startMonitoringIfAuthorized];
    return [self ensureDaemonAliveIfDeadWithReason:@"launch_location"];
}

- (void)openSystemSettings {
    NSURL *url = [NSURL URLWithString:UIApplicationOpenSettingsURLString];
    if (url) {
        [[UIApplication sharedApplication] openURL:url options:@{} completionHandler:nil];
    }
}

#pragma mark - CLLocationManagerDelegate

- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)manager {
    if (![self isEnabled]) {
        [self stopMonitoringAndTearDown];
        [self postStateChangedNotification];
        return;
    }

    CLAuthorizationStatus st = manager.authorizationStatus;
    if (st == kCLAuthorizationStatusAuthorizedWhenInUse) {
        [self startMonitoringIfAuthorized];
        if (self.pendingUpgradeToAlways) {
            self.pendingUpgradeToAlways = NO;
            [manager requestAlwaysAuthorization];
        }
    } else if (st == kCLAuthorizationStatusAuthorizedAlways) {
        self.pendingUpgradeToAlways = NO;
        [self startMonitoringIfAuthorized];
    } else if (st == kCLAuthorizationStatusDenied || st == kCLAuthorizationStatusRestricted) {
        self.pendingUpgradeToAlways = NO;
        if (self.monitoringActive) {
            [manager stopMonitoringSignificantLocationChanges];
            manager.allowsBackgroundLocationUpdates = NO;
            self.monitoringActive = NO;
        }
    }
    [self postStateChangedNotification];
}

- (void)locationManager:(CLLocationManager *)manager didUpdateLocations:(NSArray<CLLocation *> *)locations {
    (void)manager;
    (void)locations;
    /* 不读取、不存储、不上传任何坐标，仅借系统唤醒检查守护进程存活 */
    [self ensureDaemonAliveIfDeadWithReason:@"didUpdateLocations"];
}

- (void)locationManager:(CLLocationManager *)manager didFailWithError:(NSError *)error {
    (void)manager;
    NSLog(@"[JetPilot SLC] locationManager error domain=%@ code=%ld", error.domain, (long)error.code);
}

@end
