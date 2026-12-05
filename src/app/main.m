/*
 * JetPilot — iOS 15+ TrollStore 守护进程管理与规则编辑入口
 */

#import <UIKit/UIKit.h>
#import "JPMainTabVC.h"
#import "JPRestartPulseTabVC.h"
#import "JPBgKillTabVC.h"

#pragma mark - App Delegate & Main

@interface AppDelegate : UIResponder <UIApplicationDelegate, UITabBarControllerDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)opts {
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

    return YES;
}

@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class));
    }
}
