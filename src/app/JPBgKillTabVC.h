/*
 * JPBgKillTabVC.h — Tab 3 后台定时清理视图控制器及卡片
 */

#import <UIKit/UIKit.h>
#import "JPModels.h"

@interface JPBgKillSwitch : UISwitch
@end

@class JPBgKillRuleCardView;
@protocol JPBgKillRuleCardViewDelegate <NSObject>
@optional
- (void)bgKillRuleCardViewDidToggle:(JPBgKillRuleCardView *)card enabled:(BOOL)enabled;
- (void)bgKillRuleCardViewDidTap:(JPBgKillRuleCardView *)card;
@end

@interface JPBgKillRuleCardView : UIView
@property (nonatomic, strong) JPBgKillRule *rule;
@property (nonatomic, weak) id<JPBgKillRuleCardViewDelegate> delegate;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, strong) JPBgKillAppState *appState;

@property (nonatomic, strong) UIImageView *iconImageView;
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *subtitleLabel;
@property (nonatomic, strong) UILabel *paramLabel;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) JPBgKillSwitch *ruleSwitch;

- (instancetype)initWithRule:(JPBgKillRule *)rule
                    delegate:(id<JPBgKillRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)installedApps
                    appState:(JPBgKillAppState *)appState;
- (void)updateStatus;
- (void)updateStatusWithAppState:(JPBgKillAppState *)appState;
@end

@class JPBgKillUnknownLineCardView;
@protocol JPBgKillUnknownLineCardViewDelegate <NSObject>
@optional
- (void)bgKillUnknownLineCardViewDidRequestDelete:(JPBgKillLine *)line;
@end

@interface JPBgKillUnknownLineCardView : UIView
@property (nonatomic, strong) JPBgKillLine *line;
@property (nonatomic, weak) id<JPBgKillUnknownLineCardViewDelegate> delegate;
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *contentLabel;
@property (nonatomic, strong) UIButton *deleteButton;
- (instancetype)initWithLine:(JPBgKillLine *)line delegate:(id<JPBgKillUnknownLineCardViewDelegate>)delegate;
@end

@class JPBgKillRuleEditViewController;
@protocol JPBgKillRuleEditViewControllerDelegate <NSObject>
- (BOOL)bgKillRuleEditViewControllerDidSave:(JPBgKillRule *)rule error:(NSError **)error;
- (BOOL)bgKillRuleEditViewControllerDidDelete:(JPBgKillRule *)rule error:(NSError **)error;
@end

@interface JPBgKillRuleEditViewController : UIViewController <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, strong) JPBgKillRule *rule;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, assign) BOOL isNewRule;
@property (nonatomic, weak) id<JPBgKillRuleEditViewControllerDelegate> delegate;

@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, assign) NSInteger currentMin;
@property (nonatomic, assign) NSInteger currentMax;
@property (nonatomic, assign) BOOL isEnabled;
@property (nonatomic, assign) BOOL currentNoFreeze;
@property (nonatomic, copy) NSString *currentDisplayName;
@property (nonatomic, assign) NSInteger todayCount;
@property (nonatomic, assign) BOOL hasRelaunchRestartRule;
@end

@interface JPBgKillViewController : UIViewController <JPBgKillRuleCardViewDelegate, JPBgKillRuleEditViewControllerDelegate, JPBgKillUnknownLineCardViewDelegate>
@property (nonatomic, strong) JPBgKillConfig *config;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;

@property (nonatomic, strong) UIScrollView *scrollView;
@property (nonatomic, strong) UIStackView *contentStackView;

@property (nonatomic, strong) UIButton *deadBanner;
@property (nonatomic, strong) UIButton *versionWarningBanner;
@property (nonatomic, strong) UIView *masterSwitchCard;
@property (nonatomic, strong) UISwitch *masterSwitch;
@property (nonatomic, strong) UIView *killFrozenCard;
@property (nonatomic, strong) UISwitch *killFrozenSwitch;
@property (nonatomic, strong) UILabel *rulesSectionHeaderLabel;
@property (nonatomic, strong) UIStackView *rulesStackView;
@property (nonatomic, strong) UIView *addRuleCard;

@property (nonatomic, strong) UIView *saveNoticeToast;
@property (nonatomic, strong) NSTimer *saveNoticeTimer;
@property (nonatomic, strong) NSTimer *pollingTimer;
@property (nonatomic, assign) CFAbsoluteTime lastSpawnTime;
@property (nonatomic, assign) BOOL bgkillSupport;
@property (nonatomic, assign) BOOL restartInProgress;
@end

