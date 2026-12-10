/*
 * JPSLCManager.h — 基于 CoreLocation 重大位置变更（SLC）的开机/异常静默自启管理器
 *
 * 设计约束（v0.9.3）：
 *   1. 默认关闭（jp_slc_autostart_enabled = NO），未开启时不创建 CLLocationManager、零后台开销。
 *   2. 后台唤醒仅在守护进程状态为 JPDaemonStateDead（running.flag 仍在但进程未运行）时静默拉起，
 *      严格尊重用户手动停止（JPDaemonStateStopped），绝不误拉、绝不弹窗。
 *   3. 后台冷启路径不做 UI 初始化与 App 列表扫描，仅做毫秒级守护进程存活检查与按需 spawn。
 */

#import <UIKit/UIKit.h>
#import <CoreLocation/CoreLocation.h>

extern NSString *const kJPSLCAutostartEnabledKey;
extern NSString *const JPSLCManagerStateDidChangeNotification;

@interface JPSLCManager : NSObject <CLLocationManagerDelegate>

+ (instancetype)sharedManager;

/* 持久化开关状态（默认 NO） */
- (BOOL)isEnabled;

/* 当前系统定位授权状态（未启用时读取静态/惰性状态，避免无谓创建 manager） */
- (CLAuthorizationStatus)currentAuthorizationStatus;

/* 是否已开启开关但尚未获得「始终」定位权限 */
- (BOOL)needsAlwaysPermissionPrompt;

/* 面向 Tab 1 卡片的状态摘要文案与颜色 */
- (NSString *)statusSummaryText;
- (UIColor *)statusSummaryColor;

/* 用户切换开关时调用（带可用性检查与分层权限引导） */
- (void)setEnabled:(BOOL)enabled
fromViewController:(UIViewController *)vc
        completion:(void (^)(BOOL effectiveEnabled))completion;

/* 前台启动 / 返回前台时同步监听状态（关闭态绝不启动监听） */
- (void)reconcileMonitoringState;

/* 收到 UIApplicationLaunchOptionsLocationKey 后台唤醒时执行极简检查与按需静默拉起 */
- (BOOL)handleBackgroundLocationLaunch;

/* 跳转到系统设置中的 JetPilot 权限页 */
- (void)openSystemSettings;

@end
