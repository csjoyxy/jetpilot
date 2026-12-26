/*
 * JPSharedViews.h — 共享状态/统计/规则卡片与通用列表/日志/档位视图控制器
 */

#import <UIKit/UIKit.h>
#import "JPModels.h"
#import "JPDaemonManager.h"

@interface JPExpandHitButton : UIButton
@property (nonatomic, assign) CGSize jpMinHitSize;
+ (instancetype)systemButtonWithMinHitSize:(CGSize)minSize;
+ (instancetype)systemButton44;
- (CGRect)jpExpandedHitBounds;
@end

@interface JPStatusCardView : UIView
@property (nonatomic, strong) UIView *statusDot;
@property (nonatomic, strong) UILabel *statusTitleLabel;
@property (nonatomic, strong) UILabel *updatedLabel;
@property (nonatomic, strong) UILabel *protectedCountLabel;
@property (nonatomic, strong) UILabel *demotedCountLabel;
@property (nonatomic, strong) UILabel *reassertCountLabel;
@property (nonatomic, strong) UIButton *actionButton;
@property (nonatomic, strong) UIView *protectedColumn;
@property (nonatomic, copy) void (^onActionToggle)(void);
@property (nonatomic, copy) void (^onTapProtected)(void);
@property (nonatomic, strong) UIStackView *metricsAndErrorStack;
@property (nonatomic, strong) UIView *errorContainerView;
@property (nonatomic, strong) UILabel *failureCountLabel;
@property (nonatomic, strong) UILabel *failureDetailLabel;
@property (nonatomic, strong) UIButton *killedStatsEntryButton;
@property (nonatomic, copy) void (^onTapKilledStats)(void);

- (void)updateWithStatus:(JPStatusInfo *)status isRunning:(BOOL)isRunning;
- (void)updateKilledCount:(NSInteger)totalKills available:(BOOL)available;
- (void)updateKilledCount:(NSInteger)totalKills;
@end

@interface JPKilledStatsCardView : UIView
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *subtitleLabel;
@property (nonatomic, strong) UIView *div1;
@property (nonatomic, strong) UILabel *summaryLabel;
@property (nonatomic, strong) UIView *div2;
@property (nonatomic, strong) UIStackView *rowsStackView;
@property (nonatomic, strong) UILabel *footnoteLabel;
@property (nonatomic, strong) UIStackView *bodyStackView;

- (void)updateWithStats:(JPKilledStatsInfo *)stats;
@end

@class JPRuleCardView;
@protocol JPRuleCardViewDelegate <NSObject>
@optional
- (void)ruleCardViewDidRequestDelete:(JPRuleCardView *)card;
- (void)ruleCardViewDidTap:(JPRuleCardView *)card;
@end

@interface JPRuleCardView : UIView
@property (nonatomic, strong) JPRule *rule;
@property (nonatomic, weak) id<JPRuleCardViewDelegate> delegate;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, strong) UIImageView *iconImageView;
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *pathLabel;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UILabel *bandLabel;
@property (nonatomic, strong) UIButton *deleteButton;

- (instancetype)initWithRule:(JPRule *)rule delegate:(id<JPRuleCardViewDelegate>)delegate;
- (instancetype)initWithRule:(JPRule *)rule delegate:(id<JPRuleCardViewDelegate>)delegate installedApps:(NSArray<JPInstalledApp *> *)installedApps;
- (void)updateStatusWithInfo:(JPStatusInfo *)status daemonRunning:(BOOL)daemonRunning;
@end

@interface JPAppPickerViewController : UIViewController <UITableViewDataSource, UITableViewDelegate, UISearchResultsUpdating>
@property (nonatomic, copy) NSArray<JPInstalledApp *> *allApps;
@property (nonatomic, strong) NSMutableArray<JPInstalledApp *> *filteredApps;
@property (nonatomic, copy) NSArray<JPRule *> *existingRules;
@property (nonatomic, assign) BOOL userAppsOnly;
@property (nonatomic, assign) BOOL isRestartPicker;
@property (nonatomic, assign) BOOL isPulsePicker;
@property (nonatomic, assign) BOOL isBgKillPicker;
@property (nonatomic, copy) BOOL (^isAppExistingBlock)(JPInstalledApp *app);
@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, strong) UISearchController *searchController;
@property (nonatomic, strong) UIView *emptyView;
@property (nonatomic, strong) JPBandsSnapshot *bandsSnapshot;
@property (nonatomic, copy) void (^onSelectApp)(NSString *pathFragment, NSString *displayName);
@property (nonatomic, copy) void (^onSelectRestartBid)(NSString *bid, NSString *displayName);
@property (nonatomic, copy) void (^onSelectPulseBid)(NSString *bid, NSString *displayName);
@property (nonatomic, copy) void (^onSelectBgKillBid)(NSString *bid, NSString *displayName);
@property (nonatomic, copy) void (^onManualAdd)(NSString *pathFragment, JPRuleType type, NSInteger band);
@end

@interface JPProtectedListViewController : UIViewController <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, strong) UIView *emptyView;
@property (nonatomic, strong) UIImageView *emptyIconView;
@property (nonatomic, strong) UILabel *emptyLabel;
@property (nonatomic, strong) NSTimer *pollingTimer;
@property (nonatomic, strong) JPStatusInfo *status;
@property (nonatomic, copy) NSArray<JPInstalledApp *> *installedApps;
@property (nonatomic, copy) NSString * (^nameResolver)(NSString *frag);
@end

@interface JPLogViewController : UIViewController
@property (nonatomic, strong) UITextView *textView;
@property (nonatomic, strong) UIBarButtonItem *exportItem;
@property (nonatomic, strong) UIBarButtonItem *clearItem;
@property (nonatomic, copy) NSString *logLevel;
@property (nonatomic, copy) void (^onLogLevelChanged)(NSString *newLevel);
@property (nonatomic, strong) UIButton *levelButton;
@property (nonatomic, strong) UILabel *fallbackLabel;
@property (nonatomic, assign) CFAbsoluteTime lastLevelSelectTime;
@property (nonatomic, assign) BOOL isExporting;
- (void)updateLevelMenu;
@end

@interface JPProcessBandsViewController : UIViewController <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, copy) NSString *targetBundleId;
@property (nonatomic, copy) NSString *appName;
@property (nonatomic, strong) JPBandsSnapshot *snapshot;
@property (nonatomic, copy) NSArray<JPBandsProcess *> *processes;
@property (nonatomic, strong) UITableView *tableView;
@end

