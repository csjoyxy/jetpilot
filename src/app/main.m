/*
 * JetPilot — iOS 15+ TrollStore 守护进程管理与规则编辑入口
 */

#import <UIKit/UIKit.h>
#import "JPMainTabVC.h"
#import "JPRestartPulseTabVC.h"
#import "JPBgKillTabVC.h"
#import "JPSLCManager.h"
#include <errno.h>
#include <signal.h>

#ifndef JP_COMMIT
#define JP_COMMIT "dev"
#endif

#pragma mark - App Delegate & Main

@interface AppDelegate : UIResponder <UIApplicationDelegate, UITabBarControllerDelegate>
@property (nonatomic, strong) UIWindow *window;
@property (nonatomic, assign) BOOL uiInitialized;
@end

@implementation AppDelegate

- (void)setupMainUI {
    if (self.uiInitialized) return;
    self.uiInitialized = YES;

    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];

    MainViewController *vc1 = [MainViewController new];
    UINavigationController *nav1 = [[UINavigationController alloc] initWithRootViewController:vc1];
    nav1.tabBarItem = [[UITabBarItem alloc] initWithTitle:@"进程优先级"
                                                    image:[UIImage systemImageNamed:@"slider.horizontal.3"]
                                                      tag:0];

    JPRestartViewController *vc2 = [JPRestartViewController new];
    UINavigationController *nav2 = [[UINavigationController alloc] initWithRootViewController:vc2];
    nav2.tabBarItem = [[UITabBarItem alloc] initWithTitle:@"超内存重启"
                                                    image:[UIImage systemImageNamed:@"arrow.clockwise"]
                                                      tag:1];

    JPBgKillViewController *vc3 = [JPBgKillViewController new];
    UINavigationController *nav3 = [[UINavigationController alloc] initWithRootViewController:vc3];
    nav3.tabBarItem = [[UITabBarItem alloc] initWithTitle:@"后台定时清理"
                                                    image:[UIImage systemImageNamed:@"timer"]
                                                      tag:2];

    UITabBarController *tabBar = [UITabBarController new];
    tabBar.viewControllers = @[nav1, nav2, nav3];
    tabBar.delegate = self;

    self.window.rootViewController = tabBar;
    [self.window makeKeyAndVisible];
}

- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)opts {
    BOOL launchedByLocation = (opts[UIApplicationLaunchOptionsLocationKey] != nil);
    BOOL isBackgroundLaunch = (app.applicationState == UIApplicationStateBackground);

    NSBundle *mb = NSBundle.mainBundle;
    NSString *ver = [mb objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"unknown";
    NSString *build = [mb objectForInfoDictionaryKey:@"CFBundleVersion"] ?: @"0";
    NSString *plistCommit = [mb objectForInfoDictionaryKey:@"JPGitCommit"];
    NSString *commit = (plistCommit.length > 0) ? plistCommit : @JP_COMMIT;
    NSString *iosVer = UIDevice.currentDevice.systemVersion ?: @"unknown";
    JPAppLog(@"APP_START ver=%@ build=%@ commit=%@ ios=%@ bg_loc=%d",
             ver, build, commit, iosVer, (launchedByLocation && isBackgroundLaunch) ? 1 : 0);

    if (!(launchedByLocation && isBackgroundLaunch)) {
        NSString *pidStr = [NSString stringWithContentsOfFile:kPidFile encoding:NSUTF8StringEncoding error:nil];
        pid_t pid = (pid_t)[pidStr intValue];
        if (pid > 0) {
            int ppRc = 0, ppErr = 0;
            BOOL matched = JPIsPidJetpilotdEx(pid, &ppRc, &ppErr);
            errno = 0;
            int k0Rc = kill(pid, 0);
            int k0Err = (k0Rc == 0) ? 0 : errno;
            JPAppLog(@"DAEMON_OP op=probe_pid pid=%d pidpath_rc=%d pidpath_errno=%d match=%d kill0_rc=%d kill0_errno=%d",
                     (int)pid, ppRc, ppErr, matched ? 1 : 0, k0Rc, k0Err);
        }
    }

    if (launchedByLocation) {
        [[JPSLCManager sharedManager] handleBackgroundLocationLaunch];
        if (isBackgroundLaunch) {
            /* 后台 SLC 静默拉起极简路径：不初始化 Tab UI、不扫描已安装 App 列表、不启前台轮询定时器 */
            return YES;
        }
    } else {
        [[JPSLCManager sharedManager] reconcileMonitoringState];
    }

    [self setupMainUI];
    return YES;
}

- (void)applicationWillEnterForeground:(UIApplication *)application {
    (void)application;
    [self setupMainUI];
}

- (void)applicationDidBecomeActive:(UIApplication *)application {
    (void)application;
    [self setupMainUI];
    [[JPSLCManager sharedManager] reconcileMonitoringState];
}

@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class));
    }
}
