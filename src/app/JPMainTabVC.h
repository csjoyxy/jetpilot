/*
 * JPMainTabVC.h — Tab 1 主视图控制器与规则编辑控制器
 */

#import <UIKit/UIKit.h>
#import "JPModels.h"
#import "JPSharedViews.h"

extern BOOL s_restartInProgress;
extern BOOL JPIsPidJetpilotd(pid_t pid);
extern BOOL JPWaitForDaemonExit(pid_t pid);

@protocol JPRuleEditViewControllerDelegate <NSObject>
- (void)ruleEditViewControllerDidSave:(JPRule *)rule;
- (void)ruleEditViewControllerDidDelete:(JPRule *)rule;
@end

@interface JPRuleEditViewController : UIViewController <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, strong) JPRule *rule;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, copy) NSArray<JPRule *> *existingRules;
@property (nonatomic, weak) id<JPRuleEditViewControllerDelegate> delegate;

@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, assign) NSInteger currentBand;
@property (nonatomic, copy) NSString *currentFrag;
@property (nonatomic, copy) NSString *currentDisplayName;
@property (nonatomic, assign) BOOL currentMainOnly;
@property (nonatomic, strong) UILabel *sliderValLabel;
@property (nonatomic, strong) UISlider *slider;
@property (nonatomic, strong) UILabel *auxTipLabel;
@property (nonatomic, strong) JPBandsSnapshot *bandsSnapshot;
@end

@interface MainViewController : UIViewController <JPRuleCardViewDelegate, JPRuleEditViewControllerDelegate>
@property (nonatomic, strong) NSMutableArray<JPRule *> *rules;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, copy) NSString *logLevel;
@property (nonatomic, strong) NSMutableArray<NSString *> *configExtraLines;

@property (nonatomic, strong) UIScrollView *scrollView;
@property (nonatomic, strong) UIStackView *contentStackView;

@property (nonatomic, strong) JPStatusCardView *statusCard;
@property (nonatomic, strong) JPKilledStatsCardView *killedStatsCard;
@property (nonatomic, strong) dispatch_queue_t killStatsQueue;
@property (nonatomic, assign) NSInteger killStatsGeneration;
@property (nonatomic, copy) NSString *killStatsLastSig;
@property (nonatomic, strong) UILabel *rulesSectionHeaderLabel;
@property (nonatomic, strong) UIStackView *rulesStackView;
@property (nonatomic, strong) UIView *addRuleCard;

@property (nonatomic, strong) UIView *saveNoticeToast;
@property (nonatomic, strong) NSTimer *saveNoticeTimer;
@property (nonatomic, strong) NSTimer *pollingTimer;
@property (nonatomic, strong) UIButton *deadBanner;
@property (nonatomic, strong) UIButton *versionWarningBanner;
@property (nonatomic, assign) CFAbsoluteTime lastSpawnTime;
@property (nonatomic, assign) BOOL migrationAttemptedThisSession;
@property (nonatomic, strong) JPStatusInfo *lastLoadedStatus;
@property (nonatomic, assign) BOOL restartInProgress;
@property (nonatomic, assign) BOOL configReadFailed;
@property (nonatomic, strong) UISwitch *slcSwitch;
@property (nonatomic, strong) UILabel *slcStatusLabel;
@property (nonatomic, strong) UIButton *slcSettingsButton;
@property (nonatomic, strong) UIView *jbLaunchdCard;
@property (nonatomic, strong) UISwitch *jbLaunchdSwitch;
@property (nonatomic, strong) UILabel *jbLaunchdStatusLabel;
@property (nonatomic, strong) UIButton *jbLaunchdSyncButton;
@property (nonatomic, assign) BOOL jbOpInProgress;
@end

