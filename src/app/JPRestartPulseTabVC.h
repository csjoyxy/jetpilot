/*
 * JPRestartPulseTabVC.h — Tab 2 超内存重启与温和释放视图控制器及卡片
 */

#import <UIKit/UIKit.h>
#import "JPModels.h"

@class JPRestartRuleCardView;
@protocol JPRestartRuleCardViewDelegate <NSObject>
@optional
- (void)restartRuleCardViewDidTap:(JPRestartRuleCardView *)card;
@end

@interface JPRestartRuleCardView : UIView
@property (nonatomic, strong) JPRestartRule *rule;
@property (nonatomic, weak) id<JPRestartRuleCardViewDelegate> delegate;
@property (nonatomic, strong) UIImageView *iconImageView;
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *fragLabel;
@property (nonatomic, strong) UILabel *paramLabel;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UILabel *thrLabel;

- (instancetype)initWithRule:(JPRestartRule *)rule
                    delegate:(id<JPRestartRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)apps;
- (instancetype)initWithRule:(JPRestartRule *)rule
                    delegate:(id<JPRestartRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)apps
            restart7DayCount:(NSInteger)count7;
@end

@protocol JPRestartUnknownLineCardViewDelegate <NSObject>
@optional
- (void)restartUnknownLineCardViewDidRequestDelete:(JPRestartLine *)line;
@end

@interface JPRestartUnknownLineCardView : UIView
@property (nonatomic, strong) JPRestartLine *line;
@property (nonatomic, weak) id<JPRestartUnknownLineCardViewDelegate> delegate;
@property (nonatomic, strong) UIImageView *iconImageView;
@property (nonatomic, strong) UILabel *badgeLabel;
@property (nonatomic, strong) UILabel *rawLabel;
@property (nonatomic, strong) UILabel *tipLabel;
@property (nonatomic, strong) UIButton *deleteButton;

- (instancetype)initWithLine:(JPRestartLine *)line delegate:(id<JPRestartUnknownLineCardViewDelegate>)delegate;
@end

@class JPRestartRuleEditViewController;
@protocol JPRestartRuleEditViewControllerDelegate <NSObject>
- (BOOL)restartRuleEditViewControllerDidSave:(JPRestartRule *)rule error:(NSError **)error;
- (BOOL)restartRuleEditViewControllerDidDelete:(JPRestartRule *)rule error:(NSError **)error;
@end

@interface JPRestartRuleEditViewController : UIViewController <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, strong) JPRestartRule *rule;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, assign) BOOL isNewRule;
@property (nonatomic, weak) id<JPRestartRuleEditViewControllerDelegate> delegate;

@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, assign) NSInteger currentThr;
@property (nonatomic, assign) NSInteger currentBgMinutes;
@property (nonatomic, assign) NSInteger currentBgSeconds;
@property (nonatomic, assign) BOOL bgEdited;
@property (nonatomic, assign) NSInteger currentMax;
@property (nonatomic, assign) BOOL relaunch;
@property (nonatomic, assign) BOOL allowAssert;
@property (nonatomic, assign) BOOL isEnabled;
@property (nonatomic, copy) NSString *currentDisplayName;
@property (nonatomic, assign) uint64_t memcapMB;
@property (nonatomic, assign) NSInteger appWarnThr;
@property (nonatomic, assign) NSInteger restart7DayCount;
@end

@class JPPulseRuleCardView;
@protocol JPPulseRuleCardViewDelegate <NSObject>
@optional
- (void)pulseRuleCardViewDidTap:(JPPulseRuleCardView *)card;
- (void)pulseRuleCardViewDidToggle:(JPPulseRuleCardView *)card enabled:(BOOL)enabled;
@end

@interface JPPulseSwitch : UISwitch
@end

@interface JPPulseRuleCardView : UIView <UIGestureRecognizerDelegate>
@property (nonatomic, strong) JPPulseRule *rule;
@property (nonatomic, weak) id<JPPulseRuleCardViewDelegate> delegate;
@property (nonatomic, strong) UIImageView *iconImageView;
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *fragLabel;
@property (nonatomic, strong) UILabel *paramLabel;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UILabel *thrLabel;
@property (nonatomic, strong) UISwitch *toggleSwitch;
@property (nonatomic, strong) JPPulseAppState *appState;

- (instancetype)initWithRule:(JPPulseRule *)rule
                    delegate:(id<JPPulseRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)apps
                    appState:(JPPulseAppState *)appState;
- (void)updateStatus;
- (void)updateStatusWithStatusInfo:(JPStatusInfo *)statusInfo restartConfig:(JPRestartConfig *)restartCfg;
@end

@class JPPulseUnknownLineCardView;
@protocol JPPulseUnknownLineCardViewDelegate <NSObject>
@optional
- (void)pulseUnknownLineCardViewDidRequestDelete:(JPPulseLine *)line;
@end

@interface JPPulseUnknownLineCardView : UIView
@property (nonatomic, strong) JPPulseLine *line;
@property (nonatomic, weak) id<JPPulseUnknownLineCardViewDelegate> delegate;
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *contentLabel;
@property (nonatomic, strong) UIButton *deleteButton;
- (instancetype)initWithLine:(JPPulseLine *)line delegate:(id<JPPulseUnknownLineCardViewDelegate>)delegate;
@end

@class JPPulseRuleEditViewController;
@protocol JPPulseRuleEditViewControllerDelegate <NSObject>
- (BOOL)pulseRuleEditViewControllerDidSave:(JPPulseRule *)rule error:(NSError **)error;
- (BOOL)pulseRuleEditViewControllerDidDelete:(JPPulseRule *)rule error:(NSError **)error;
@end

@interface JPPulseRuleEditViewController : UIViewController <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, strong) JPPulseRule *rule;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, assign) BOOL isNewRule;
@property (nonatomic, weak) id<JPPulseRuleEditViewControllerDelegate> delegate;

@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, assign) NSInteger currentTarget;
@property (nonatomic, assign) BOOL currentWake;
@property (nonatomic, assign) NSInteger currentDelay;
@property (nonatomic, assign) NSInteger savedNormalDelay;
@property (nonatomic, assign) NSInteger savedWakeDelay;
@property (nonatomic, assign) NSInteger currentN;
@property (nonatomic, assign) NSInteger currentDaymax;
@property (nonatomic, assign) BOOL isEnabled;
@property (nonatomic, copy) NSString *currentDisplayName;
@end

@interface JPRestartViewController : UIViewController <JPRestartRuleCardViewDelegate, JPRestartRuleEditViewControllerDelegate, JPRestartUnknownLineCardViewDelegate, JPPulseRuleCardViewDelegate, JPPulseRuleEditViewControllerDelegate, JPPulseUnknownLineCardViewDelegate>
@property (nonatomic, strong) JPRestartConfig *config;
@property (nonatomic, strong) JPPulseConfig *pulseConfig;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;

@property (nonatomic, strong) UIScrollView *scrollView;
@property (nonatomic, strong) UIStackView *contentStackView;

@property (nonatomic, strong) UIButton *deadBanner;
@property (nonatomic, strong) UIButton *versionWarningBanner;
@property (nonatomic, strong) UIView *pulseCorruptBanner;
@property (nonatomic, strong) UILabel *pulseCorruptLabel;
@property (nonatomic, strong) UILabel *moduleStatusLabel;
@property (nonatomic, strong) UILabel *rulesSectionHeaderLabel;
@property (nonatomic, strong) UIStackView *rulesStackView;
@property (nonatomic, strong) UIView *addRuleCard;

@property (nonatomic, strong) UILabel *pulseSectionHeaderLabel;
@property (nonatomic, strong) UIStackView *pulseRulesStackView;
@property (nonatomic, strong) UIView *addPulseRuleCard;

/* DIAG2: 「测试模式」选择器（off/basic/detailed/full） */
@property (nonatomic, strong) UIButton *diagLevelButton;
@property (nonatomic, strong) UILabel *diagFallbackLabel;
@property (nonatomic, copy) NSString *lastDiagLevel;
@property (nonatomic, assign) CFAbsoluteTime lastDiagSelectTime;

@property (nonatomic, strong) UIView *saveNoticeToast;
@property (nonatomic, strong) NSTimer *saveNoticeTimer;
@property (nonatomic, strong) NSTimer *pollingTimer;
@property (nonatomic, assign) CFAbsoluteTime lastSpawnTime;
@property (nonatomic, assign) BOOL restartSupport;
@property (nonatomic, assign) BOOL pulseSupport;
@property (nonatomic, assign) BOOL restartInProgress;
@end

