#import "JPRestartPulseTabVC.h"
#import "JPDaemonManager.h"
#import "JPSharedViews.h"
#import "JPMainTabVC.h"
#include <signal.h>
#include <string.h>
#include <errno.h>

#pragma mark - Views: Restart Rule Card




@implementation JPRestartRuleCardView

- (instancetype)initWithRule:(JPRestartRule *)rule
                    delegate:(id<JPRestartRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)apps {
    return [self initWithRule:rule delegate:delegate installedApps:apps restart7DayCount:-1];
}

- (instancetype)initWithRule:(JPRestartRule *)rule
                    delegate:(id<JPRestartRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)apps
            restart7DayCount:(NSInteger)count7 {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _rule = rule;
        _delegate = delegate;
        [self setupUIWithApps:apps restart7DayCount:count7];
    }
    return self;
}

- (void)setupUIWithApps:(NSArray<JPInstalledApp *> *)apps restart7DayCount:(NSInteger)providedCount {
    self.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    self.layer.cornerRadius = 14;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.clipsToBounds = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;

    self.iconImageView = [UIImageView new];
    self.iconImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconImageView.layer.cornerRadius = 8;
    self.iconImageView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconImageView.clipsToBounds = YES;
    self.iconImageView.contentMode = UIViewContentModeScaleAspectFit;
    self.iconImageView.image = JPIconForFragment([NSString stringWithFormat:@"bid:%@", self.rule.bid], apps);
    [self addSubview:self.iconImageView];

    NSString *name = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], apps);
    if (name.length == 0) name = self.rule.displayName.length > 0 ? self.rule.displayName : self.rule.bid;

    self.titleLabel = [UILabel new];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.labelColor;
    self.titleLabel.text = name;
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.titleLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.titleLabel];

    self.fragLabel = [UILabel new];
    self.fragLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.fragLabel.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
    self.fragLabel.textColor = UIColor.secondaryLabelColor;
    self.fragLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    self.fragLabel.text = self.rule.bid;
    [self.fragLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.fragLabel];

    self.paramLabel = [UILabel new];
    self.paramLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.paramLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    self.paramLabel.textColor = UIColor.secondaryLabelColor;
    self.paramLabel.numberOfLines = 0;
    self.paramLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.paramLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self.paramLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];

    NSString *bgStr = (self.rule.bg % 60 == 0) ?
        [NSString stringWithFormat:@"%ld 分", (long)(self.rule.bg / 60)] :
        [NSString stringWithFormat:@"%ld 秒", (long)self.rule.bg];
    NSString *relaunchStr = (self.rule.relaunch == 1) ? @"自动拉起" : @"不拉起";
    NSString *assertStr = (self.rule.allowAssert == 1) ? @" · 含后台断言" : @"";
    self.paramLabel.text = [NSString stringWithFormat:@"%ld MB · 后台 %@\n每天 %ld 次 · %@%@",
                            (long)self.rule.thr, bgStr, (long)self.rule.max, relaunchStr, assertStr];
    [self addSubview:self.paramLabel];

    self.statusLabel = [UILabel new];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];
    [self addSubview:self.statusLabel];

    self.thrLabel = [UILabel new];
    self.thrLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.thrLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightBold];
    self.thrLabel.textAlignment = NSTextAlignmentRight;
    self.thrLabel.text = [NSString stringWithFormat:@"%ld MB", (long)self.rule.thr];
    [self.thrLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.thrLabel];

    UIImageView *chevron = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"chevron.right"]];
    chevron.translatesAutoresizingMaskIntoConstraints = NO;
    chevron.tintColor = UIColor.tertiaryLabelColor;
    chevron.contentMode = UIViewContentModeScaleAspectFit;
    [chevron setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:chevron];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconImageView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:14],
        [self.iconImageView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.iconImageView.topAnchor constraintGreaterThanOrEqualToAnchor:self.topAnchor constant:12],
        [self.iconImageView.bottomAnchor constraintLessThanOrEqualToAnchor:self.bottomAnchor constant:-12],
        [self.iconImageView.widthAnchor constraintEqualToConstant:40],
        [self.iconImageView.heightAnchor constraintEqualToConstant:40],

        [chevron.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-14],
        [chevron.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [chevron.widthAnchor constraintEqualToConstant:8],
        [chevron.heightAnchor constraintEqualToConstant:13],

        [self.thrLabel.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-8],
        [self.thrLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.thrLabel.widthAnchor constraintGreaterThanOrEqualToConstant:60],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.thrLabel.leadingAnchor constant:-8],

        [self.fragLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2],
        [self.fragLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.fragLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.thrLabel.leadingAnchor constant:-8],

        [self.paramLabel.topAnchor constraintEqualToAnchor:self.fragLabel.bottomAnchor constant:3],
        [self.paramLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.paramLabel.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-8],

        [self.statusLabel.topAnchor constraintEqualToAnchor:self.paramLabel.bottomAnchor constant:3],
        [self.statusLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.statusLabel.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-8],
        [self.statusLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12]
    ]];

    BOOL installed = NO;
    for (JPInstalledApp *app in apps) {
        if ([app.bundleId isEqualToString:self.rule.bid]) {
            installed = YES;
            break;
        }
    }

    NSInteger count7 = (providedCount >= 0) ? providedCount : [JPRestartConfig load7DayRestartCountForBundleId:self.rule.bid];
    if (!installed) {
        self.statusLabel.text = [NSString stringWithFormat:@"未安装 · 近 7 天 %ld 次", (long)count7];
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 0.65;
        self.thrLabel.textColor = UIColor.secondaryLabelColor;
    } else if (!self.rule.isEnabled) {
        self.statusLabel.text = [NSString stringWithFormat:@"已停用 · 近 7 天 %ld 次", (long)count7];
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 0.75;
        self.thrLabel.textColor = UIColor.secondaryLabelColor;
    } else if (self.rule.isDuplicate) {
        self.statusLabel.text = [NSString stringWithFormat:@"⚠️ 重复，只有第一条生效 · 近 7 天 %ld 次", (long)count7];
        self.statusLabel.textColor = UIColor.systemRedColor;
        self.alpha = 1.0;
        self.thrLabel.textColor = UIColor.systemBlueColor;
    } else {
        self.statusLabel.text = [NSString stringWithFormat:@"已开启 · 近 7 天 %ld 次", (long)count7];
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 1.0;
        self.thrLabel.textColor = UIColor.systemBlueColor;
    }

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(cardTapped:)];
    tap.cancelsTouchesInView = NO;
    [self addGestureRecognizer:tap];
}

- (void)cardTapped:(UITapGestureRecognizer *)gesture {
    if ([self.delegate respondsToSelector:@selector(restartRuleCardViewDidTap:)]) {
        [self.delegate restartRuleCardViewDidTap:self];
    }
}

@end



#pragma mark - Views: Restart Unknown Line Card



@interface JPRestartUnknownLineCardView () <UIGestureRecognizerDelegate>
@end

@implementation JPRestartUnknownLineCardView

- (instancetype)initWithLine:(JPRestartLine *)line delegate:(id<JPRestartUnknownLineCardViewDelegate>)delegate {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _line = line;
        _delegate = delegate;
        [self setupUI];
    }
    return self;
}

- (void)setupUI {
    self.backgroundColor = [UIColor.systemRedColor colorWithAlphaComponent:0.08];
    self.layer.borderColor = [UIColor.systemRedColor colorWithAlphaComponent:0.35].CGColor;
    self.layer.borderWidth = 1.0;
    self.layer.cornerRadius = 14;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.clipsToBounds = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;

    self.iconImageView = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"exclamationmark.triangle.fill"]];
    self.iconImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconImageView.tintColor = UIColor.systemRedColor;
    self.iconImageView.contentMode = UIViewContentModeScaleAspectFit;
    [self addSubview:self.iconImageView];

    self.badgeLabel = [UILabel new];
    self.badgeLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.badgeLabel.font = [UIFont systemFontOfSize:11 weight:UIFontWeightBold];
    self.badgeLabel.textColor = UIColor.systemRedColor;
    self.badgeLabel.text = @"无效/未知配置行（已忽略）";
    [self addSubview:self.badgeLabel];

    self.rawLabel = [UILabel new];
    self.rawLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.rawLabel.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
    self.rawLabel.textColor = UIColor.labelColor;
    self.rawLabel.numberOfLines = 2;
    self.rawLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.rawLabel.text = self.line.rawText ?: @"";
    [self addSubview:self.rawLabel];

    self.tipLabel = [UILabel new];
    self.tipLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.tipLabel.font = [UIFont systemFontOfSize:11 weight:UIFontWeightRegular];
    self.tipLabel.textColor = UIColor.secondaryLabelColor;
    self.tipLabel.text = @"语法不符合规范，不可编辑，原样保留；可点击右侧删除";
    [self addSubview:self.tipLabel];

    self.deleteButton = [JPExpandHitButton systemButton44];
    self.deleteButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.deleteButton setImage:[UIImage systemImageNamed:@"trash"] forState:UIControlStateNormal];
    self.deleteButton.tintColor = UIColor.systemRedColor;
    [self.deleteButton addTarget:self action:@selector(deleteTapped) forControlEvents:UIControlEventTouchUpInside];
    [self addSubview:self.deleteButton];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconImageView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:14],
        [self.iconImageView.topAnchor constraintEqualToAnchor:self.topAnchor constant:14],
        [self.iconImageView.widthAnchor constraintEqualToConstant:24],
        [self.iconImageView.heightAnchor constraintEqualToConstant:24],

        [self.deleteButton.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-14],
        [self.deleteButton.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.deleteButton.widthAnchor constraintEqualToConstant:32],
        [self.deleteButton.heightAnchor constraintEqualToConstant:32],

        [self.badgeLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.badgeLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:10],
        [self.badgeLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.deleteButton.leadingAnchor constant:-8],

        [self.rawLabel.topAnchor constraintEqualToAnchor:self.badgeLabel.bottomAnchor constant:3],
        [self.rawLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:10],
        [self.rawLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.deleteButton.leadingAnchor constant:-8],

        [self.tipLabel.topAnchor constraintEqualToAnchor:self.rawLabel.bottomAnchor constant:3],
        [self.tipLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:10],
        [self.tipLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.deleteButton.leadingAnchor constant:-8],
        [self.tipLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12],
    ]];

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(cardTapped:)];
    tap.delegate = self;
    [self addGestureRecognizer:tap];
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer shouldReceiveTouch:(UITouch *)touch {
    (void)gestureRecognizer;
    if ([touch.view isDescendantOfView:self.deleteButton]) {
        return NO;
    }
    CGPoint ptInDelete = [touch locationInView:self.deleteButton];
    if ([self.deleteButton pointInside:ptInDelete withEvent:nil]) {
        return NO;
    }
    return YES;
}

- (void)cardTapped:(UITapGestureRecognizer *)g {
    CGPoint ptInDelete = [g locationInView:self.deleteButton];
    if ([self.deleteButton pointInside:ptInDelete withEvent:nil]) return;
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"无法识别的配置行"
                                                                   message:[NSString stringWithFormat:@"该行内容：\n\n%@\n\n该行不符合语法规范，守护进程已忽略并不生效。App 默认原样保留；若不需要，可点击删除。", self.line.rawText ?: @""]
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
    UIResponder *resp = self.nextResponder;
    while (resp && ![resp isKindOfClass:[UIViewController class]]) {
        resp = resp.nextResponder;
    }
    if (resp) {
        [(UIViewController *)resp presentViewController:alert animated:YES completion:nil];
    }
}

- (void)deleteTapped {
    if ([self.delegate respondsToSelector:@selector(restartUnknownLineCardViewDidRequestDelete:)]) {
        [self.delegate restartUnknownLineCardViewDidRequestDelete:self.line];
    }
}

@end



#pragma mark - Controllers: Restart Rule Edit




@implementation JPRestartRuleEditViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = self.isNewRule ? @"添加重启规则" : @"编辑重启规则";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.memcapMB = JPGetDeviceMemcapMB();
    self.currentThr = (self.rule.thr >= kRestartMinThrMB) ? self.rule.thr : 800;
    if ((uint64_t)self.currentThr > self.memcapMB) self.currentThr = (NSInteger)self.memcapMB;

    self.currentBgSeconds = (self.rule.bg >= 60 && self.rule.bg <= 7200) ? self.rule.bg : 600;
    self.currentBgMinutes = (self.currentBgSeconds >= 60) ? (self.currentBgSeconds / 60) : 10;
    if (self.currentBgMinutes < 1) self.currentBgMinutes = 1;
    if (self.currentBgMinutes > 120) self.currentBgMinutes = 120;
    self.bgEdited = NO;

    self.currentMax = (self.rule.max >= 1 && self.rule.max <= 10) ? self.rule.max : 3;
    self.relaunch = (self.rule.relaunch == 1);
    self.allowAssert = (self.rule.allowAssert == 1);
    self.isEnabled = self.rule.isEnabled;
    self.currentDisplayName = self.rule.displayName ?: @"";

    self.appWarnThr = [JPRestartConfig loadWarnThresholdForBundleId:self.rule.bid pathFragment:nil];
    self.restart7DayCount = [JPRestartConfig load7DayRestartCountForBundleId:self.rule.bid];

    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"取消"
                                                                             style:UIBarButtonItemStylePlain
                                                                            target:self
                                                                            action:@selector(cancelTapped)];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"保存"
                                                                              style:UIBarButtonItemStyleDone
                                                                             target:self
                                                                             action:@selector(saveTapped)];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    self.tableView.estimatedSectionFooterHeight = 44.0;
    self.tableView.sectionFooterHeight = UITableViewAutomaticDimension;
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];
}

- (void)cancelTapped {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)saveTapped {
    if (self.isEnabled) {
        if (self.currentThr < kRestartMinThrMB || (uint64_t)self.currentThr > self.memcapMB) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"阈值超出范围"
                                                                         message:[NSString stringWithFormat:@"重启阈值必须在 %ld 到 %llu MB 之间", (long)kRestartMinThrMB, self.memcapMB]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
        if (self.currentBgSeconds < 60 || self.currentBgSeconds > 7200 || (self.bgEdited && (self.currentBgMinutes < 1 || self.currentBgMinutes > 120))) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"后台时长超出范围"
                                                                         message:@"后台判定时长必须在 1 到 120 分钟之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
        if (self.currentMax < 1 || self.currentMax > 10) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"次数超出范围"
                                                                         message:@"每天重启上限必须在 1 到 10 次之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }

    }

    self.rule.thr = self.currentThr;
    if (self.bgEdited) {
        self.rule.bg = self.currentBgMinutes * 60;
    }
    self.rule.max = self.currentMax;
    self.rule.relaunch = self.relaunch ? 1 : 0;
    self.rule.allowAssert = self.allowAssert ? 1 : 0;
    self.rule.isEnabled = self.isEnabled;
    self.rule.displayName = self.currentDisplayName;

    NSError *error = nil;
    BOOL ok = YES;
    if ([self.delegate respondsToSelector:@selector(restartRuleEditViewControllerDidSave:error:)]) {
        ok = [self.delegate restartRuleEditViewControllerDidSave:self.rule error:&error];
    }
    if (!ok) {
        NSString *errMsg = error ? error.localizedDescription : @"未知错误";
        UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"保存配置失败"
                                                                         message:[NSString stringWithFormat:@"写入 restart.txt 失败：%@", errMsg]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
        [errAlert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:errAlert animated:YES completion:nil];
        return;
    }
    [self dismissViewControllerAnimated:YES completion:nil];
}

#pragma mark - Table View

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
    return self.isNewRule ? 3 : 4;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    if (section == 0) return 3;
    if (section == 1) return 1;
    if (section == 2) return 5;
    if (section == 3) return 1;
    return 0;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
    if (section == 0) return @"应用信息";
    if (section == 2) return @"参数设置";
    return nil;
}

- (UIView *)tableView:(UITableView *)tableView viewForFooterInSection:(NSInteger)section {
    if (section == 2) {
        BOOL showWarn = self.isEnabled && (self.appWarnThr > 0) && (self.currentThr <= self.appWarnThr);
        BOOL lowThr = self.isEnabled && (self.currentThr < kRestartLowThrWarnMB);
        UIView *footer = [UIView new];
        UILabel *label = [UILabel new];
        label.translatesAutoresizingMaskIntoConstraints = NO;
        label.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        label.numberOfLines = 0;
        if (showWarn || lowThr) {
            label.textColor = UIColor.systemOrangeColor;
            NSString *warnText = [NSString stringWithFormat:@"⚠️ 建议重启阈值高于释放阈值（当前释放阈值 %ld MB）", (long)self.appWarnThr];
            NSString *lowText = @"⚠️ 阈值低于 100 MB：App 刚启动的内存就可能超过阈值，可能频繁重启";
            if (showWarn && lowThr) {
                label.text = [NSString stringWithFormat:@"%@\n%@", warnText, lowText];
            } else if (showWarn) {
                label.text = warnText;
            } else {
                label.text = lowText;
            }
        } else {
            label.textColor = UIColor.secondaryLabelColor;
            label.text = @"守护进程在后台定时检测内存；满足后台驻留时长且超限时将触发终止与拉起。开启「允许后台断言态重启」后，含后台保活/蓝牙断言的进程也将触发重启（前台绝不触碰）。";
        }
        [footer addSubview:label];
        [NSLayoutConstraint activateConstraints:@[
            [label.topAnchor constraintEqualToAnchor:footer.topAnchor constant:6],
            [label.leadingAnchor constraintEqualToAnchor:footer.leadingAnchor constant:16],
            [label.trailingAnchor constraintEqualToAnchor:footer.trailingAnchor constant:-16],
            [label.bottomAnchor constraintEqualToAnchor:footer.bottomAnchor constant:-6]
        ]];
        return footer;
    }
    return nil;
}

- (CGFloat)tableView:(UITableView *)tableView heightForFooterInSection:(NSInteger)section {
    return UITableViewAutomaticDimension;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    if (indexPath.section == 0) {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        if (indexPath.row == 0) {
            cell.textLabel.text = @"App 名称";
            NSString *dName = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
            if (dName.length == 0) dName = self.currentDisplayName.length > 0 ? self.currentDisplayName : self.rule.bid;
            cell.detailTextLabel.text = dName;
            cell.imageView.image = JPIconForFragment([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
        } else if (indexPath.row == 1) {
            cell.textLabel.text = @"Bundle ID";
            cell.detailTextLabel.text = self.rule.bid;
            cell.detailTextLabel.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
        } else if (indexPath.row == 2) {
            cell.textLabel.text = @"近 7 天自动重启";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld 次", (long)self.restart7DayCount];
        }
        return cell;
    } else if (indexPath.section == 1) {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.textLabel.text = @"启用超内存重启";
        UISwitch *sw = [UISwitch new];
        sw.on = self.isEnabled;
        [sw addTarget:self action:@selector(masterSwitchToggled:) forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = sw;
        return cell;
    } else if (indexPath.section == 2) {
        if (indexPath.row == 0) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"重启阈值";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld MB", (long)self.currentThr];
            BOOL showWarn = self.isEnabled && (self.appWarnThr > 0) && (self.currentThr <= self.appWarnThr);
            BOOL lowThr = self.isEnabled && (self.currentThr < kRestartLowThrWarnMB);
            if (!self.isEnabled) {
                cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
                cell.accessoryType = UITableViewCellAccessoryNone;
                cell.selectionStyle = UITableViewCellSelectionStyleNone;
            } else {
                cell.detailTextLabel.textColor = (showWarn || lowThr) ? UIColor.systemOrangeColor : UIColor.systemBlueColor;
                cell.textLabel.textColor = UIColor.labelColor;
                cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
                cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            }
            return cell;
        } else if (indexPath.row == 1) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"后台驻留时间";
            NSString *bgText = (self.currentBgSeconds % 60 == 0) ?
                [NSString stringWithFormat:@"%ld 分钟", (long)(self.currentBgSeconds / 60)] :
                [NSString stringWithFormat:@"%ld 秒", (long)self.currentBgSeconds];
            cell.detailTextLabel.text = bgText;
            if (!self.isEnabled) {
                cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
                cell.accessoryType = UITableViewCellAccessoryNone;
                cell.selectionStyle = UITableViewCellSelectionStyleNone;
            } else {
                cell.detailTextLabel.textColor = UIColor.labelColor;
                cell.textLabel.textColor = UIColor.labelColor;
                cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
                cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            }
            return cell;
        } else if (indexPath.row == 2) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"每日最大重启次数";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld 次", (long)self.currentMax];
            if (!self.isEnabled) {
                cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
                cell.accessoryType = UITableViewCellAccessoryNone;
                cell.selectionStyle = UITableViewCellSelectionStyleNone;
            } else {
                cell.detailTextLabel.textColor = UIColor.labelColor;
                cell.textLabel.textColor = UIColor.labelColor;
                cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
                cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            }
            return cell;
        } else if (indexPath.row == 3) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.textLabel.text = @"终止后自动拉起";
            if (!self.isEnabled) {
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
            } else {
                cell.textLabel.textColor = UIColor.labelColor;
            }
            UISwitch *sw = [UISwitch new];
            sw.on = self.relaunch;
            sw.enabled = self.isEnabled;
            [sw addTarget:self action:@selector(relaunchSwitchToggled:) forControlEvents:UIControlEventValueChanged];
            cell.accessoryView = sw;
            return cell;
        } else {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.textLabel.text = @"允许后台断言态重启";
            if (!self.isEnabled) {
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
            } else {
                cell.textLabel.textColor = UIColor.labelColor;
            }
            UISwitch *sw = [UISwitch new];
            sw.on = self.allowAssert;
            sw.enabled = self.isEnabled;
            [sw addTarget:self action:@selector(allowAssertSwitchToggled:) forControlEvents:UIControlEventValueChanged];
            cell.accessoryView = sw;
            return cell;
        }
    } else {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.textLabel.text = @"删除规则";
        cell.textLabel.textColor = UIColor.systemRedColor;
        cell.textLabel.textAlignment = NSTextAlignmentCenter;
        return cell;
    }
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 2) {
        if (!self.isEnabled) return;
        if (indexPath.row == 0) {
            [self promptEditThreshold];
        } else if (indexPath.row == 1) {
            [self promptEditBgMinutes];
        } else if (indexPath.row == 2) {
            [self promptEditMax];
        }
    } else if (indexPath.section == 3) {
        [self confirmDelete];
    }
}

- (void)masterSwitchToggled:(UISwitch *)sender {
    self.isEnabled = sender.isOn;
    [self.tableView reloadData];
}

- (void)relaunchSwitchToggled:(UISwitch *)sender {
    self.relaunch = sender.isOn;
}

- (void)allowAssertSwitchToggled:(UISwitch *)sender {
    self.allowAssert = sender.isOn;
}

- (void)promptEditThreshold {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置重启阈值"
                                                                   message:[NSString stringWithFormat:@"请输入 %ld 到 %llu MB 之间的数值", (long)kRestartMinThrMB, self.memcapMB]
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = [NSString stringWithFormat:@"MB (%ld - memcap)", (long)kRestartMinThrMB];
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentThr];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < kRestartMinThrMB || (uint64_t)val > weakSelf.memcapMB) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"重启阈值必须在 %ld 到 %llu MB 之间", (long)kRestartMinThrMB, weakSelf.memcapMB]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentThr = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptEditBgMinutes {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置后台驻留时间"
                                                                   message:@"请输入 1 到 120 之间的分钟数"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = @"分钟 (1 - 120)";
        NSInteger defaultMin = (self.currentBgSeconds >= 60) ? (self.currentBgSeconds / 60) : 10;
        textField.text = [NSString stringWithFormat:@"%ld", (long)defaultMin];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < 1 || val > 120) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:@"后台判定时长必须在 1 到 120 分钟之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentBgMinutes = val;
        weakSelf.currentBgSeconds = val * 60;
        weakSelf.bgEdited = YES;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptEditMax {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置每日最大重启次数"
                                                                   message:@"请输入 1 到 10 之间的次数"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = @"次数 (1 - 10)";
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentMax];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < 1 || val > 10) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:@"每天重启上限必须在 1 到 10 次之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentMax = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)confirmDelete {
    NSString *dName = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
    if (dName.length == 0) dName = self.currentDisplayName.length > 0 ? self.currentDisplayName : self.rule.bid;

    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"移除规则"
                                                                   message:[NSString stringWithFormat:@"确定要移除对「%@」的超内存重启规则吗？", dName]
                                                            preferredStyle:UIAlertControllerStyleActionSheet];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"删除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        NSError *error = nil;
        BOOL ok = YES;
        if ([strongSelf.delegate respondsToSelector:@selector(restartRuleEditViewControllerDidDelete:error:)]) {
            ok = [strongSelf.delegate restartRuleEditViewControllerDidDelete:strongSelf.rule error:&error];
        }
        if (!ok) {
            NSString *title = @"删除配置失败";
            NSString *msg = [NSString stringWithFormat:@"写入 restart.txt 失败：%@", error ? error.localizedDescription : @"未知错误"];
            if ([error.domain isEqualToString:@"JetPilot"] && error.code == 1001) {
                title = @"提示";
                msg = error.localizedDescription;
            }
            UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:title
                                                                             message:msg
                                                                      preferredStyle:UIAlertControllerStyleAlert];
            [errAlert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
            dispatch_async(dispatch_get_main_queue(), ^{
                [strongSelf presentViewController:errAlert animated:YES completion:nil];
            });
            return;
        }
        [strongSelf dismissViewControllerAnimated:YES completion:nil];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMidY(self.view.bounds), 1, 1);
        alert.popoverPresentationController.permittedArrowDirections = 0;
    }
    [self presentViewController:alert animated:YES completion:nil];
}

@end



#pragma mark - Views: Pulse Rule Card (v0.7.8 C2-7)




@implementation JPPulseSwitch

- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    CGRect hitBounds = CGRectInset(self.bounds, -8, -12);
    return CGRectContainsPoint(hitBounds, point);
}

- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
    if (!self.userInteractionEnabled || self.hidden || self.alpha < 0.01) {
        return nil;
    }
    CGRect hitBounds = CGRectInset(self.bounds, -8, -12);
    if (!CGRectContainsPoint(hitBounds, point)) {
        return nil;
    }
    if (CGRectContainsPoint(self.bounds, point)) {
        UIView *hit = [super hitTest:point withEvent:event];
        if (hit && hit != self) {
            return hit;
        }
    }
    CGSize sz = self.bounds.size;
    if (sz.width <= 0 || sz.height <= 0) {
        return nil;
    }
    CGFloat clampedX = MAX(0.0, MIN(sz.width - 1.0, point.x));
    CGFloat clampedY = MAX(0.0, MIN(sz.height - 1.0, point.y));
    UIView *clampedHit = [super hitTest:CGPointMake(clampedX, clampedY) withEvent:event];
    if (clampedHit && clampedHit != self) {
        return clampedHit;
    }
    if (self.subviews.count > 0) {
        return self.subviews.firstObject;
    }
    return self;
}

@end



@implementation JPPulseRuleCardView

- (instancetype)initWithRule:(JPPulseRule *)rule
                    delegate:(id<JPPulseRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)apps
                    appState:(JPPulseAppState *)appState {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _rule = rule;
        _delegate = delegate;
        _appState = appState;
        [self setupUIWithApps:apps appState:appState];
    }
    return self;
}

- (void)setupUIWithApps:(NSArray<JPInstalledApp *> *)apps appState:(JPPulseAppState *)appState {
    self.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    self.layer.cornerRadius = 14;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.clipsToBounds = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;

    self.iconImageView = [UIImageView new];
    self.iconImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconImageView.layer.cornerRadius = 8;
    self.iconImageView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconImageView.clipsToBounds = YES;
    self.iconImageView.contentMode = UIViewContentModeScaleAspectFit;
    self.iconImageView.image = JPIconForFragment([NSString stringWithFormat:@"bid:%@", self.rule.bid], apps);
    [self addSubview:self.iconImageView];

    NSString *name = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], apps);
    if (name.length == 0) name = self.rule.displayName.length > 0 ? self.rule.displayName : self.rule.bid;

    self.titleLabel = [UILabel new];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.labelColor;
    self.titleLabel.text = name;
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.titleLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.titleLabel];

    self.fragLabel = [UILabel new];
    self.fragLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.fragLabel.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
    self.fragLabel.textColor = UIColor.secondaryLabelColor;
    self.fragLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    self.fragLabel.text = self.rule.bid;
    [self.fragLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.fragLabel];

    self.paramLabel = [UILabel new];
    self.paramLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.paramLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    self.paramLabel.textColor = UIColor.secondaryLabelColor;
    self.paramLabel.numberOfLines = 0;
    self.paramLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.paramLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self.paramLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];
    NSString *nStr = (self.rule.n == 0) ? @"间隔 不限" : [NSString stringWithFormat:@"间隔 %ld 分", (long)self.rule.n];
    self.paramLabel.text = self.rule.wake
        ? [NSString stringWithFormat:@"目标 %ld MB · 等待 %ld 秒 · 延时唤醒\n%@ · 每天 %ld 次",
           (long)self.rule.target, (long)self.rule.delay, nStr, (long)self.rule.daymax]
        : [NSString stringWithFormat:@"目标 %ld MB · 等待 %ld 秒\n%@ · 每天 %ld 次",
           (long)self.rule.target, (long)self.rule.delay, nStr, (long)self.rule.daymax];
    [self addSubview:self.paramLabel];

    self.statusLabel = [UILabel new];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];
    [self updateStatus];
    [self addSubview:self.statusLabel];

    self.thrLabel = [UILabel new];
    self.thrLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.thrLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightBold];
    self.thrLabel.textAlignment = NSTextAlignmentRight;
    self.thrLabel.text = [NSString stringWithFormat:@"%ld MB", (long)self.rule.target];
    [self.thrLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.thrLabel];

    self.toggleSwitch = [JPPulseSwitch new];
    self.toggleSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    self.toggleSwitch.on = self.rule.enabled;
    [self.toggleSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self.toggleSwitch addTarget:self action:@selector(switchToggled:) forControlEvents:UIControlEventValueChanged];
    [self addSubview:self.toggleSwitch];

    UIImageView *chevron = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"chevron.right"]];
    chevron.translatesAutoresizingMaskIntoConstraints = NO;
    chevron.tintColor = UIColor.tertiaryLabelColor;
    chevron.contentMode = UIViewContentModeScaleAspectFit;
    [chevron setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:chevron];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconImageView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:14],
        [self.iconImageView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.iconImageView.topAnchor constraintGreaterThanOrEqualToAnchor:self.topAnchor constant:12],
        [self.iconImageView.bottomAnchor constraintLessThanOrEqualToAnchor:self.bottomAnchor constant:-12],
        [self.iconImageView.widthAnchor constraintEqualToConstant:40],
        [self.iconImageView.heightAnchor constraintEqualToConstant:40],

        [chevron.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-14],
        [chevron.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [chevron.widthAnchor constraintEqualToConstant:8],
        [chevron.heightAnchor constraintEqualToConstant:13],

        [self.toggleSwitch.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-10],
        [self.toggleSwitch.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.toggleSwitch.widthAnchor constraintEqualToConstant:51],
        [self.toggleSwitch.heightAnchor constraintEqualToConstant:31],

        [self.thrLabel.trailingAnchor constraintEqualToAnchor:self.toggleSwitch.leadingAnchor constant:-10],
        [self.thrLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.thrLabel.widthAnchor constraintGreaterThanOrEqualToConstant:60],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.thrLabel.leadingAnchor constant:-8],

        [self.fragLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2],
        [self.fragLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.fragLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.thrLabel.leadingAnchor constant:-8],

        [self.paramLabel.topAnchor constraintEqualToAnchor:self.fragLabel.bottomAnchor constant:3],
        [self.paramLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.paramLabel.trailingAnchor constraintEqualToAnchor:self.toggleSwitch.leadingAnchor constant:-10],

        [self.statusLabel.topAnchor constraintEqualToAnchor:self.paramLabel.bottomAnchor constant:3],
        [self.statusLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.statusLabel.trailingAnchor constraintEqualToAnchor:self.toggleSwitch.leadingAnchor constant:-10],
        [self.statusLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12]
    ]];

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(cardTapped:)];
    tap.delegate = self;
    tap.cancelsTouchesInView = NO;
    [self addGestureRecognizer:tap];
    self.userInteractionEnabled = YES;
}

- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
    if (!self.userInteractionEnabled || self.hidden || self.alpha < 0.01) {
        return [super hitTest:point withEvent:event];
    }
    CGRect switchHitRect = CGRectInset(self.toggleSwitch.frame, -8, -12);
    if (CGRectContainsPoint(switchHitRect, point)) {
        CGPoint switchPt = [self convertPoint:point toView:self.toggleSwitch];
        UIView *hit = [self.toggleSwitch hitTest:switchPt withEvent:event];
        if (hit) {
            return hit;
        }
    }
    return [super hitTest:point withEvent:event];
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer shouldReceiveTouch:(UITouch *)touch {
    if ([touch.view isDescendantOfView:self.toggleSwitch]) {
        return NO;
    }
    CGPoint pt = [touch locationInView:self];
    CGFloat switchLeft = CGRectGetMinX(self.toggleSwitch.frame);
    if (switchLeft > 0 && pt.x >= (switchLeft - 10.0)) {
        return NO;
    }
    return YES;
}

- (void)cardTapped:(UITapGestureRecognizer *)sender {
    CGPoint pt = [sender locationInView:self];
    CGFloat switchLeft = CGRectGetMinX(self.toggleSwitch.frame);
    if (switchLeft > 0 && pt.x >= (switchLeft - 10.0)) {
        return;
    }
    if ([self.delegate respondsToSelector:@selector(pulseRuleCardViewDidTap:)]) {
        [self.delegate pulseRuleCardViewDidTap:self];
    }
}

- (void)updateStatus {
    [self updateStatusWithStatusInfo:nil restartConfig:nil];
}

- (void)updateStatusWithStatusInfo:(JPStatusInfo *)statusInfo restartConfig:(JPRestartConfig *)restartCfg {
    JPRestartConfig *effectiveRestartCfg = restartCfg ?: [JPRestartConfig loadFromPath:kRestartConfig];
    JPRestartRule *rst = [effectiveRestartCfg ruleForBundleId:self.rule.bid];
    BOOL rstActive = (self.rule.enabled && rst && rst.isEnabled && rst.thr > 0);
    BOOL targetBlocked = rstActive && (self.rule.target >= rst.thr);
    BOOL targetNear = rstActive && (!targetBlocked) && (rst.thr - self.rule.target < 200);

    JPStatusInfo *st = statusInfo ?: [JPStatusInfo loadCurrentStatus];
    JPPulseAppState *ast = nil;
    if (st) {
        ast = (self.rule.bid.length > 0) ? st.pulseAppStates[self.rule.bid] : nil;
        self.appState = ast;
    } else {
        ast = self.appState;
    }

    if (!self.rule.enabled) {
        self.statusLabel.text = @"规则已关闭";
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 0.65;
    } else if (self.rule.isDuplicate) {
        self.statusLabel.text = @"⚠️ 重复，只有第一条生效";
        self.statusLabel.textColor = UIColor.systemRedColor;
        self.alpha = 1.0;
    } else if (ast.trippedToday) {
        self.statusLabel.text = @"⚠️ 熔断保护中：后台异常退出后约 2 小时不释放；再次触发将持续到今日结束";
        self.statusLabel.textColor = UIColor.systemRedColor;
        self.alpha = 1.0;
    } else if (targetBlocked) {
        self.statusLabel.text = @"⚠️ 目标不低于重启阈值（将先尝试释放，仍由重启兜底）";
        self.statusLabel.textColor = UIColor.systemOrangeColor;
        self.alpha = 1.0;
    } else if (targetNear) {
        self.statusLabel.text = @"目标离重启阈值不到 200 MB，释放可能来不及";
        self.statusLabel.textColor = UIColor.systemOrangeColor;
        self.alpha = 1.0;
    } else if (ast.unresponsive) {
        self.statusLabel.text = @"⚠️ 此 App 对释放无响应";
        self.statusLabel.textColor = UIColor.systemOrangeColor;
        self.alpha = 1.0;
    } else if (ast.dayCount > 0) {
        self.statusLabel.text = [NSString stringWithFormat:@"今日已释放 %ld 次", (long)ast.dayCount];
        self.statusLabel.textColor = UIColor.systemGreenColor;
        self.alpha = 1.0;
    } else {
        self.statusLabel.text = @"后台满足条件时自动释放";
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 1.0;
    }
}

- (void)switchToggled:(UISwitch *)sender {
    self.rule.enabled = sender.isOn;
    [self updateStatus];
    if ([self.delegate respondsToSelector:@selector(pulseRuleCardViewDidToggle:enabled:)]) {
        [self.delegate pulseRuleCardViewDidToggle:self enabled:sender.isOn];
    }
}

@end


#pragma mark - Views: Pulse Unknown Line Card (v0.7.8 C2-7)




@implementation JPPulseUnknownLineCardView

- (instancetype)initWithLine:(JPPulseLine *)line delegate:(id<JPPulseUnknownLineCardViewDelegate>)delegate {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _line = line;
        _delegate = delegate;
        [self setupUI];
    }
    return self;
}

- (void)setupUI {
    self.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    self.layer.cornerRadius = 14;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.clipsToBounds = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;

    self.titleLabel = [UILabel new];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightMedium];
    self.titleLabel.textColor = UIColor.systemOrangeColor;
    self.titleLabel.text = @"无效配置行（点击右侧删除）";
    [self addSubview:self.titleLabel];

    self.contentLabel = [UILabel new];
    self.contentLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.contentLabel.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
    self.contentLabel.textColor = UIColor.secondaryLabelColor;
    self.contentLabel.numberOfLines = 0;
    self.contentLabel.text = self.line.rawText ?: @"";
    [self addSubview:self.contentLabel];

    self.deleteButton = [JPExpandHitButton systemButton44];
    self.deleteButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.deleteButton setImage:[UIImage systemImageNamed:@"trash"] forState:UIControlStateNormal];
    self.deleteButton.tintColor = UIColor.systemRedColor;
    [self.deleteButton addTarget:self action:@selector(deleteTapped) forControlEvents:UIControlEventTouchUpInside];
    [self addSubview:self.deleteButton];

    [NSLayoutConstraint activateConstraints:@[
        [self.deleteButton.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-14],
        [self.deleteButton.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.deleteButton.widthAnchor constraintEqualToConstant:32],
        [self.deleteButton.heightAnchor constraintEqualToConstant:32],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:14],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.deleteButton.leadingAnchor constant:-8],

        [self.contentLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:4],
        [self.contentLabel.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:14],
        [self.contentLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.deleteButton.leadingAnchor constant:-8],
        [self.contentLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12]
    ]];
}

- (void)deleteTapped {
    if ([self.delegate respondsToSelector:@selector(pulseUnknownLineCardViewDidRequestDelete:)]) {
        [self.delegate pulseUnknownLineCardViewDidRequestDelete:self.line];
    }
}

@end


#pragma mark - Controllers: Pulse Rule Edit (v0.7.8 C2-7)




@implementation JPPulseRuleEditViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = self.isNewRule ? @"添加释放规则" : @"编辑释放规则";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.currentTarget = (self.rule.target >= kPulseMinTargetMB && self.rule.target <= kPulseMaxTargetMB) ? self.rule.target : 550;
    self.currentWake = self.rule.wake;
    NSInteger maxDelay = self.currentWake ? kPulseMaxDelaySWake : kPulseMaxDelayS;
    self.currentDelay = (self.rule.delay >= kPulseMinDelayS && self.rule.delay <= maxDelay)
                        ? self.rule.delay
                        : (self.currentWake ? 60 : 10);
    self.savedNormalDelay = self.currentWake ? 10 : self.currentDelay;
    self.savedWakeDelay = self.currentWake ? self.currentDelay : 60;
    self.currentN = (self.rule.n >= kPulseMinNMin && self.rule.n <= kPulseMaxNMin) ? self.rule.n : 10;
    self.currentDaymax = (self.rule.daymax >= 1 && self.rule.daymax <= 100) ? self.rule.daymax : 30;
    self.isEnabled = self.rule.enabled;
    self.currentDisplayName = self.rule.displayName ?: @"";

    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"取消"
                                                                             style:UIBarButtonItemStylePlain
                                                                            target:self
                                                                            action:@selector(cancelTapped)];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"保存"
                                                                              style:UIBarButtonItemStyleDone
                                                                             target:self
                                                                             action:@selector(saveTapped)];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    self.tableView.estimatedSectionFooterHeight = 44.0;
    self.tableView.sectionFooterHeight = UITableViewAutomaticDimension;
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];
}

- (void)cancelTapped {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)saveTapped {
    if (self.isEnabled) {
        if (self.currentTarget < kPulseMinTargetMB || self.currentTarget > kPulseMaxTargetMB) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"目标值超出范围"
                                                                         message:[NSString stringWithFormat:@"目标内存必须在 %ld 到 %ld MB 之间", (long)kPulseMinTargetMB, (long)kPulseMaxTargetMB]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
        NSInteger maxDelay = self.currentWake ? kPulseMaxDelaySWake : kPulseMaxDelayS;
        if (self.currentDelay < kPulseMinDelayS || self.currentDelay > maxDelay) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"等待时间超出范围"
                                                                         message:[NSString stringWithFormat:@"后台等待时间必须在 0 到 %ld 秒之间（0 = 一进后台就判定）", (long)maxDelay]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
        if (self.currentN < kPulseMinNMin || self.currentN > kPulseMaxNMin) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"间隔超出范围"
                                                                         message:@"释放最小间隔必须在 0 到 60 分钟之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
        if (self.currentDaymax < 1 || self.currentDaymax > 100) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"上限超出范围"
                                                                         message:@"每天释放上限必须在 1 到 100 次之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
    }

    self.rule.target = self.currentTarget;
    self.rule.delay = self.currentDelay;
    self.rule.wake = self.currentWake;
    self.rule.n = self.currentN;
    self.rule.daymax = self.currentDaymax;
    self.rule.enabled = self.isEnabled;
    self.rule.displayName = self.currentDisplayName;

    NSError *error = nil;
    BOOL ok = YES;
    if ([self.delegate respondsToSelector:@selector(pulseRuleEditViewControllerDidSave:error:)]) {
        ok = [self.delegate pulseRuleEditViewControllerDidSave:self.rule error:&error];
    }
    if (!ok) {
        NSString *errMsg = error ? error.localizedDescription : @"未知错误";
        UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"保存配置失败"
                                                                         message:[NSString stringWithFormat:@"写入 pulse.txt 失败：%@", errMsg]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
        [errAlert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:errAlert animated:YES completion:nil];
        return;
    }
    [self dismissViewControllerAnimated:YES completion:nil];
}

#pragma mark - Table View

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
    return self.isNewRule ? 3 : 4;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    if (section == 0) return 2;
    if (section == 1) return 1;
    if (section == 2) return 5;
    if (section == 3) return 1;
    return 0;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
    if (section == 0) return @"应用信息";
    if (section == 1) return @"功能开关";
    if (section == 2) return @"释放参数设置";
    return nil;
}

- (UIView *)tableView:(UITableView *)tableView viewForFooterInSection:(NSInteger)section {
    if (section == 1) {
        UIView *footer = [UIView new];
        UILabel *label = [UILabel new];
        label.translatesAutoresizingMaskIntoConstraints = NO;
        label.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        label.numberOfLines = 0;
        label.textColor = UIColor.secondaryLabelColor;
        label.text = @"进入后台后按设置向系统发出非致命内存水位信号，不会由我们主动结束 App；系统内存紧张时仍可能按 jetsam 规则终止。";
        [footer addSubview:label];
        [NSLayoutConstraint activateConstraints:@[
            [label.topAnchor constraintEqualToAnchor:footer.topAnchor constant:6],
            [label.leadingAnchor constraintEqualToAnchor:footer.leadingAnchor constant:16],
            [label.trailingAnchor constraintEqualToAnchor:footer.trailingAnchor constant:-16],
            [label.bottomAnchor constraintEqualToAnchor:footer.bottomAnchor constant:-6]
        ]];
        return footer;
    }
    if (section == 2) {
        UIView *footer = [UIView new];
        UILabel *label = [UILabel new];
        label.translatesAutoresizingMaskIntoConstraints = NO;
        label.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        label.numberOfLines = 0;

        JPRestartConfig *restartCfg = [JPRestartConfig loadFromPath:kRestartConfig];
        JPRestartRule *rst = [restartCfg ruleForBundleId:self.rule.bid];
        BOOL overRestartThr = self.isEnabled && rst && rst.isEnabled && rst.thr > 0 && self.currentTarget >= rst.thr;
        NSString *baseText = self.currentWake
            ? [NSString stringWithFormat:@"延时唤醒（RBS）：切后台满 %ld 秒后通过零注入短时唤醒释放（最长 10 秒，真冻结自动跳过、切前台瞬间退出、无效 App 自动当日冷却）。\n目标内存：进入后台且物理内存达到此值时，向系统设置一个非致命后台内存水位；系统可在内存紧张时优先回收，不会由我们主动结束 App。", (long)self.currentDelay]
            : [NSString stringWithFormat:@"后台等待时间：%ld 秒（0 = 一进后台就判定）。\n目标内存：进入后台且物理内存达到此值时，向系统设置一个非致命后台内存水位；系统可在内存紧张时优先回收，不保证占用下降，也不会由我们主动结束 App（系统紧张时仍可能按 jetsam 规则终止）", (long)self.currentDelay];
        if (overRestartThr) {
            label.textColor = UIColor.systemOrangeColor;
            label.text = [NSString stringWithFormat:@"⚠️ 当前目标值不低于该 App 的超内存重启阈值（%ld MB）；守护进程仍会先尝试温和释放，并由超内存重启兜底。\n%@", (long)rst.thr, baseText];
        } else {
            label.textColor = UIColor.secondaryLabelColor;
            label.text = baseText;
        }
        [footer addSubview:label];
        [NSLayoutConstraint activateConstraints:@[
            [label.topAnchor constraintEqualToAnchor:footer.topAnchor constant:6],
            [label.leadingAnchor constraintEqualToAnchor:footer.leadingAnchor constant:16],
            [label.trailingAnchor constraintEqualToAnchor:footer.trailingAnchor constant:-16],
            [label.bottomAnchor constraintEqualToAnchor:footer.bottomAnchor constant:-6]
        ]];
        return footer;
    }
    return nil;
}

- (CGFloat)tableView:(UITableView *)tableView heightForFooterInSection:(NSInteger)section {
    return UITableViewAutomaticDimension;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    if (indexPath.section == 0) {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        if (indexPath.row == 0) {
            cell.textLabel.text = @"App 名称";
            NSString *dName = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
            if (dName.length == 0) dName = self.currentDisplayName.length > 0 ? self.currentDisplayName : self.rule.bid;
            cell.detailTextLabel.text = dName;
            cell.imageView.image = JPIconForFragment([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
        } else if (indexPath.row == 1) {
            cell.textLabel.text = @"Bundle ID";
            cell.detailTextLabel.text = self.rule.bid;
            cell.detailTextLabel.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
        }
        return cell;
    } else if (indexPath.section == 1) {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.textLabel.text = @"启用后台释放";
        UISwitch *sw = [UISwitch new];
        sw.on = self.isEnabled;
        [sw addTarget:self action:@selector(masterSwitchToggled:) forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = sw;
        return cell;
    } else if (indexPath.section == 2) {
        if (indexPath.row == 1) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.textLabel.text = @"延时唤醒（RBS）";
            cell.textLabel.textColor = self.isEnabled ? UIColor.labelColor : UIColor.secondaryLabelColor;
            UISwitch *sw = [UISwitch new];
            sw.on = self.currentWake;
            sw.enabled = self.isEnabled;
            [sw addTarget:self action:@selector(wakeSwitchToggled:) forControlEvents:UIControlEventValueChanged];
            cell.accessoryView = sw;
            return cell;
        }
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        if (!self.isEnabled) {
            cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
            cell.textLabel.textColor = UIColor.secondaryLabelColor;
            cell.accessoryType = UITableViewCellAccessoryNone;
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
        } else {
            cell.detailTextLabel.textColor = UIColor.labelColor;
            cell.textLabel.textColor = UIColor.labelColor;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        }

        if (indexPath.row == 0) {
            cell.textLabel.text = @"目标内存";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld MB", (long)self.currentTarget];
            if (self.isEnabled) cell.detailTextLabel.textColor = UIColor.systemBlueColor;
        } else if (indexPath.row == 2) {
            cell.textLabel.text = @"后台等待时间";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld 秒", (long)self.currentDelay];
        } else if (indexPath.row == 3) {
            cell.textLabel.text = @"释放最小间隔";
            cell.detailTextLabel.text = (self.currentN == 0) ? @"不限" : [NSString stringWithFormat:@"%ld 分钟", (long)self.currentN];
        } else {
            cell.textLabel.text = @"每天释放上限";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld 次", (long)self.currentDaymax];
        }
        return cell;
    } else {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.textLabel.text = @"删除规则";
        cell.textLabel.textColor = UIColor.systemRedColor;
        cell.textLabel.textAlignment = NSTextAlignmentCenter;
        return cell;
    }
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 2) {
        if (!self.isEnabled) return;
        if (indexPath.row == 0) {
            [self promptEditTarget];
        } else if (indexPath.row == 2) {
            [self promptEditDelay];
        } else if (indexPath.row == 3) {
            [self promptEditN];
        } else if (indexPath.row == 4) {
            [self promptEditDaymax];
        }
    } else if (indexPath.section == 3) {
        [self confirmDelete];
    }
}

- (void)masterSwitchToggled:(UISwitch *)sender {
    self.isEnabled = sender.isOn;
    [self.tableView reloadData];
}

- (void)wakeSwitchToggled:(UISwitch *)sender {
    BOOL wasWake = self.currentWake;
    self.currentWake = sender.isOn;
    if (!wasWake && self.currentWake) {
        self.savedNormalDelay = self.currentDelay;
        self.currentDelay = (self.savedWakeDelay >= kPulseMinDelayS && self.savedWakeDelay <= kPulseMaxDelaySWake)
                            ? self.savedWakeDelay
                            : 60;
    } else if (wasWake && !self.currentWake) {
        self.savedWakeDelay = self.currentDelay;
        self.currentDelay = (self.savedNormalDelay >= kPulseMinDelayS && self.savedNormalDelay <= kPulseMaxDelayS)
                            ? self.savedNormalDelay
                            : 10;
    }
    [self.tableView reloadData];
}

- (void)promptEditTarget {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置目标内存"
                                                                   message:[NSString stringWithFormat:@"请输入 %ld 到 %ld MB 之间的数值", (long)kPulseMinTargetMB, (long)kPulseMaxTargetMB]
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = [NSString stringWithFormat:@"MB (%ld - %ld)", (long)kPulseMinTargetMB, (long)kPulseMaxTargetMB];
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentTarget];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < kPulseMinTargetMB || val > kPulseMaxTargetMB) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"目标内存必须在 %ld 到 %ld MB 之间", (long)kPulseMinTargetMB, (long)kPulseMaxTargetMB]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentTarget = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptCustomWakeDelay {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"自定义后台等待时间"
                                                                   message:[NSString stringWithFormat:@"请输入 0 到 %ld 之间的秒数", (long)kPulseMaxDelaySWake]
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = [NSString stringWithFormat:@"秒 (0 - %ld)", (long)kPulseMaxDelaySWake];
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentDelay];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < kPulseMinDelayS || val > kPulseMaxDelaySWake) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"延时唤醒等待时间必须在 0 到 %ld 秒之间", (long)kPulseMaxDelaySWake]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentDelay = val;
        weakSelf.savedWakeDelay = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptEditDelay {
    NSString *msg = self.currentWake
        ? @"延时唤醒模式：切后台满设定秒数后短时唤醒释放（0–600 秒）；回前台前不会再动"
        : @"0 = 一进后台就判定；否则切后台满这么多秒后释放一次；回前台前不会再动";
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置后台等待时间"
                                                                   message:msg
                                                            preferredStyle:UIAlertControllerStyleActionSheet];
    __weak typeof(self) weakSelf = self;
    NSArray<NSNumber *> *options = self.currentWake
        ? @[@30, @60, @120, @180, @300, @600]
        : @[@0, @5, @10, @15, @20];
    for (NSNumber *opt in options) {
        NSInteger s = [opt integerValue];
        NSString *suffix = @"";
        if (s == self.currentDelay) {
            suffix = @"（当前）";
        } else if (self.currentWake && s == 60) {
            suffix = @"（推荐）";
        } else if (!self.currentWake && s == 10) {
            suffix = @"（默认）";
        } else if (!self.currentWake && s == 0) {
            suffix = @"（立即）";
        }
        NSString *title = [NSString stringWithFormat:@"%ld 秒%@", (long)s, suffix];
        [alert addAction:[UIAlertAction actionWithTitle:title style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
            weakSelf.currentDelay = s;
            if (weakSelf.currentWake) {
                weakSelf.savedWakeDelay = s;
            } else {
                weakSelf.savedNormalDelay = s;
            }
            [weakSelf.tableView reloadData];
        }]];
    }
    if (self.currentWake) {
        [alert addAction:[UIAlertAction actionWithTitle:@"自定义（0–600 秒）" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [weakSelf promptCustomWakeDelay];
            });
        }]];
    }
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];

    if (alert.popoverPresentationController) {
        UITableViewCell *cell = [self.tableView cellForRowAtIndexPath:[NSIndexPath indexPathForRow:2 inSection:2]];
        if (cell) {
            alert.popoverPresentationController.sourceView = cell;
            alert.popoverPresentationController.sourceRect = cell.bounds;
        } else {
            alert.popoverPresentationController.sourceView = self.view;
            alert.popoverPresentationController.sourceRect = CGRectMake(self.view.bounds.size.width / 2, self.view.bounds.size.height / 2, 1, 1);
        }
    }
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptEditN {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置释放最小间隔"
                                                                   message:@"请输入 0 到 60 之间的分钟数，0 表示每次切后台都可释放"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = @"分钟 (0 - 60)";
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentN];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < kPulseMinNMin || val > kPulseMaxNMin) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:@"释放最小间隔必须在 0 到 60 分钟之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentN = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptEditDaymax {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置每天释放上限"
                                                                   message:@"每个 App 每天最多释放次数。请输入 1 到 100 之间的次数"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = @"次数 (1 - 100)";
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentDaymax];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < 1 || val > 100) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:@"每天释放上限必须在 1 到 100 次之间"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentDaymax = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)confirmDelete {
    NSString *dName = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
    if (dName.length == 0) dName = self.currentDisplayName.length > 0 ? self.currentDisplayName : self.rule.bid;

    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"移除规则"
                                                                   message:[NSString stringWithFormat:@"确定要移除对「%@」的后台释放规则吗？", dName]
                                                            preferredStyle:UIAlertControllerStyleActionSheet];

    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"移除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        NSError *error = nil;
        BOOL ok = YES;
        if ([strongSelf.delegate respondsToSelector:@selector(pulseRuleEditViewControllerDidDelete:error:)]) {
            ok = [strongSelf.delegate pulseRuleEditViewControllerDidDelete:strongSelf.rule error:&error];
        }
        if (!ok) {
            NSString *title = @"删除规则失败";
            NSString *msg = @"未知错误";
            if (error) {
                msg = error.localizedDescription;
            }
            UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:title
                                                                             message:msg
                                                                      preferredStyle:UIAlertControllerStyleAlert];
            [errAlert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
            dispatch_async(dispatch_get_main_queue(), ^{
                [strongSelf presentViewController:errAlert animated:YES completion:nil];
            });
            return;
        }
        [strongSelf dismissViewControllerAnimated:YES completion:nil];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMidY(self.view.bounds), 1, 1);
        alert.popoverPresentationController.permittedArrowDirections = 0;
    }
    [self presentViewController:alert animated:YES completion:nil];
}

@end



#pragma mark - Controllers: Restart ViewController


@implementation JPRestartViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"超内存重启";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.navigationController.navigationBar.prefersLargeTitles = YES;

    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithImage:[UIImage systemImageNamed:@"arrow.clockwise"]
                                                                              style:UIBarButtonItemStylePlain
                                                                             target:self
                                                                             action:@selector(refreshStatus)];

    [self setupScrollView];
    [self setupSaveNoticeToast];
    [self loadConfig];
    [self rebuildRulesCards];
    [self rebuildPulseCards];
    [self refreshStatus];

    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(handleDidBecomeActive)
                                                 name:UIApplicationDidBecomeActiveNotification
                                               object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(stopPollingTimer)
                                                 name:UIApplicationDidEnterBackgroundNotification
                                               object:nil];
}

- (void)handleDidBecomeActive {
    if (self.isViewLoaded && self.view.window != nil) {
        [self refreshStatus];
        [self startPollingTimer];
    }
}

- (void)refreshInstalledAppsAsync {
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSArray<JPInstalledApp *> *scanned = [JPInstalledApp scanInstalledApps];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            if (scanned.count != strongSelf.installedApps.count) {
                strongSelf.installedApps = scanned;
                [strongSelf rebuildRulesCards];
                [strongSelf rebuildPulseCards];
            } else {
                strongSelf.installedApps = scanned;
            }
        });
    });
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self loadConfig];
    [self rebuildRulesCards];
    [self rebuildPulseCards];
    [self refreshStatus];
    [self startPollingTimer];
    [self refreshInstalledAppsAsync];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self stopPollingTimer];
}

- (void)dealloc {
    [self stopPollingTimer];
    [self.saveNoticeTimer invalidate];
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

#pragma mark - Timer

- (void)startPollingTimer {
    [self stopPollingTimer];
    __weak typeof(self) weakSelf = self;
    self.pollingTimer = [NSTimer scheduledTimerWithTimeInterval:3.0 repeats:YES block:^(NSTimer * _Nonnull timer) {
        [weakSelf refreshStatus];
    }];
}

- (void)stopPollingTimer {
    [self.pollingTimer invalidate];
    self.pollingTimer = nil;
}

#pragma mark - UI Setup

- (void)setupScrollView {
    self.scrollView = [UIScrollView new];
    self.scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.scrollView.alwaysBounceVertical = YES;
    [self.view addSubview:self.scrollView];

    self.contentStackView = [UIStackView new];
    self.contentStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.contentStackView.axis = UILayoutConstraintAxisVertical;
    self.contentStackView.spacing = 16;
    [self.scrollView addSubview:self.contentStackView];

    [NSLayoutConstraint activateConstraints:@[
        [self.scrollView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.scrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.scrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.scrollView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],

        [self.contentStackView.topAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.topAnchor constant:12],
        [self.contentStackView.leadingAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.leadingAnchor constant:16],
        [self.contentStackView.trailingAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.trailingAnchor constant:-16],
        [self.contentStackView.bottomAnchor constraintEqualToAnchor:self.scrollView.contentLayoutGuide.bottomAnchor constant:-32],
        [self.contentStackView.widthAnchor constraintEqualToAnchor:self.scrollView.frameLayoutGuide.widthAnchor constant:-32]
    ]];

    self.deadBanner = [UIButton buttonWithType:UIButtonTypeSystem];
    self.deadBanner.translatesAutoresizingMaskIntoConstraints = NO;
    self.deadBanner.backgroundColor = UIColor.systemRedColor;
    self.deadBanner.layer.cornerRadius = 12;
    self.deadBanner.layer.cornerCurve = kCACornerCurveContinuous;
    [self.deadBanner setTitle:@"守护进程未运行，点击启动" forState:UIControlStateNormal];
    [self.deadBanner setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
    self.deadBanner.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightSemibold];
    [self.deadBanner.heightAnchor constraintEqualToConstant:44].active = YES;
    [self.deadBanner addTarget:self action:@selector(startDaemon) forControlEvents:UIControlEventTouchUpInside];
    self.deadBanner.hidden = YES;
    [self.contentStackView addArrangedSubview:self.deadBanner];

    UIButtonConfiguration *warnConfig = [UIButtonConfiguration plainButtonConfiguration];
    warnConfig.title = @"守护进程不是当前版本，请重启。点击重启守护进程。";
    warnConfig.baseForegroundColor = UIColor.whiteColor;
    warnConfig.titleAlignment = UIButtonConfigurationTitleAlignmentCenter;
    warnConfig.titleLineBreakMode = NSLineBreakByWordWrapping;
    warnConfig.contentInsets = NSDirectionalEdgeInsetsMake(10, 14, 10, 14);
    NSMutableParagraphStyle *warnStyle = [NSMutableParagraphStyle new];
    warnStyle.alignment = NSTextAlignmentCenter;
    warnConfig.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *incoming) {
        NSMutableDictionary<NSAttributedStringKey, id> *attrs = [incoming mutableCopy];
        attrs[NSFontAttributeName] = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
        attrs[NSParagraphStyleAttributeName] = warnStyle;
        return attrs;
    };
    self.versionWarningBanner = [UIButton buttonWithType:UIButtonTypeSystem];
    self.versionWarningBanner.translatesAutoresizingMaskIntoConstraints = NO;
    self.versionWarningBanner.backgroundColor = UIColor.systemRedColor;
    self.versionWarningBanner.layer.cornerRadius = 12;
    self.versionWarningBanner.layer.cornerCurve = kCACornerCurveContinuous;
    self.versionWarningBanner.configuration = warnConfig;
    [self.versionWarningBanner addTarget:self action:@selector(restartDaemon) forControlEvents:UIControlEventTouchUpInside];
    self.versionWarningBanner.hidden = YES;
    NSLayoutConstraint *warnMinH = [self.versionWarningBanner.heightAnchor constraintGreaterThanOrEqualToConstant:44];
    warnMinH.priority = 999;
    warnMinH.active = YES;
    [self.contentStackView addArrangedSubview:self.versionWarningBanner];

    // Pulse Corrupt Banner (v0.7.8 C2-5 / Q5)
    self.pulseCorruptBanner = [UIView new];
    self.pulseCorruptBanner.translatesAutoresizingMaskIntoConstraints = NO;
    self.pulseCorruptBanner.backgroundColor = UIColor.systemOrangeColor;
    self.pulseCorruptBanner.layer.cornerRadius = 12;
    self.pulseCorruptBanner.layer.cornerCurve = kCACornerCurveContinuous;
    self.pulseCorruptBanner.clipsToBounds = YES;

    self.pulseCorruptLabel = [UILabel new];
    self.pulseCorruptLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.pulseCorruptLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
    self.pulseCorruptLabel.textColor = UIColor.whiteColor;
    self.pulseCorruptLabel.textAlignment = NSTextAlignmentCenter;
    self.pulseCorruptLabel.numberOfLines = 0;
    [self.pulseCorruptBanner addSubview:self.pulseCorruptLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.pulseCorruptLabel.topAnchor constraintEqualToAnchor:self.pulseCorruptBanner.topAnchor constant:10],
        [self.pulseCorruptLabel.bottomAnchor constraintEqualToAnchor:self.pulseCorruptBanner.bottomAnchor constant:-10],
        [self.pulseCorruptLabel.leadingAnchor constraintEqualToAnchor:self.pulseCorruptBanner.leadingAnchor constant:14],
        [self.pulseCorruptLabel.trailingAnchor constraintEqualToAnchor:self.pulseCorruptBanner.trailingAnchor constant:-14],
    ]];
    self.pulseCorruptBanner.hidden = YES;
    [self.contentStackView addArrangedSubview:self.pulseCorruptBanner];

    // Status Card
    UIView *statusCard = [self createStatusCard];
    statusCard.userInteractionEnabled = YES;
    UILongPressGestureRecognizer *restartStatusLongPress = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(handleStatusCardLongPress:)];
    restartStatusLongPress.minimumPressDuration = 0.8;
    [statusCard addGestureRecognizer:restartStatusLongPress];
    [self.contentStackView addArrangedSubview:statusCard];

    // Fixed Note
    UILabel *note = [UILabel new];
    note.translatesAutoresizingMaskIntoConstraints = NO;
    note.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    note.textColor = UIColor.secondaryLabelColor;
    note.numberOfLines = 0;
    note.text = @"当应用在后台驻留超时且内存占用超过阈值时，守护进程将自动终止该应用并按设定拉起。未达到后台判定时长或在前台使用时绝不触发。";
    [self.contentStackView addArrangedSubview:note];

    // Rules Section
    self.rulesSectionHeaderLabel = [self createSectionHeader:@"超内存重启规则"];
    self.rulesStackView = [UIStackView new];
    self.rulesStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.rulesStackView.axis = UILayoutConstraintAxisVertical;
    self.rulesStackView.spacing = 12;

    [self.contentStackView addArrangedSubview:self.rulesSectionHeaderLabel];
    [self.contentStackView addArrangedSubview:self.rulesStackView];

    // Add Rule Card
    self.addRuleCard = [self createAddRuleCard];
    [self.contentStackView addArrangedSubview:self.addRuleCard];

    // DIAG2: 测试模式 header card（与日志页 levelButton 同构），置于「后台释放」之前
    UIView *diagHeaderCard = [UIView new];
    diagHeaderCard.translatesAutoresizingMaskIntoConstraints = NO;
    diagHeaderCard.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    diagHeaderCard.layer.cornerRadius = 12;
    diagHeaderCard.layer.cornerCurve = kCACornerCurveContinuous;
    diagHeaderCard.clipsToBounds = YES;

    UIStackView *diagHeaderStack = [UIStackView new];
    diagHeaderStack.translatesAutoresizingMaskIntoConstraints = NO;
    diagHeaderStack.axis = UILayoutConstraintAxisVertical;
    diagHeaderStack.spacing = 6;

    UIStackView *diagLevelRow = [UIStackView new];
    diagLevelRow.translatesAutoresizingMaskIntoConstraints = NO;
    diagLevelRow.axis = UILayoutConstraintAxisHorizontal;
    diagLevelRow.alignment = UIStackViewAlignmentCenter;
    diagLevelRow.distribution = UIStackViewDistributionEqualSpacing;

    UILabel *diagTitle = [UILabel new];
    diagTitle.translatesAutoresizingMaskIntoConstraints = NO;
    diagTitle.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    diagTitle.textColor = UIColor.labelColor;
    diagTitle.text = @"测试模式";

    self.diagLevelButton = [JPExpandHitButton systemButton44];
    self.diagLevelButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.diagLevelButton.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    self.diagLevelButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentTrailing;
    self.diagLevelButton.showsMenuAsPrimaryAction = YES;
    [self updateDiagLevelMenu];

    UILabel *diagTip = [UILabel new];
    diagTip.translatesAutoresizingMaskIntoConstraints = NO;
    diagTip.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    diagTip.textColor = UIColor.secondaryLabelColor;
    diagTip.numberOfLines = 0;
    diagTip.text = @"正常使用即采集触发/未触发数据供事后分析；off 不额外记录，full 最详细。detailed/full 开启满 24 小时自动回落为 OFF。";

    self.diagFallbackLabel = [UILabel new];
    self.diagFallbackLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.diagFallbackLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightMedium];
    self.diagFallbackLabel.textColor = UIColor.systemOrangeColor;
    self.diagFallbackLabel.numberOfLines = 0;
    self.diagFallbackLabel.text = @"已满 24 小时自动回落为 OFF；重新选择即可再次开启 24 小时";
    self.diagFallbackLabel.hidden = YES;

    [diagLevelRow addArrangedSubview:diagTitle];
    [diagLevelRow addArrangedSubview:self.diagLevelButton];
    [diagHeaderStack addArrangedSubview:diagLevelRow];
    [diagHeaderStack addArrangedSubview:diagTip];
    [diagHeaderStack addArrangedSubview:self.diagFallbackLabel];
    [diagHeaderCard addSubview:diagHeaderStack];
    [NSLayoutConstraint activateConstraints:@[
        [self.diagLevelButton.widthAnchor constraintGreaterThanOrEqualToConstant:44],
        [self.diagLevelButton.heightAnchor constraintGreaterThanOrEqualToConstant:44],
        [diagHeaderStack.topAnchor constraintEqualToAnchor:diagHeaderCard.topAnchor constant:10],
        [diagHeaderStack.leadingAnchor constraintEqualToAnchor:diagHeaderCard.leadingAnchor constant:16],
        [diagHeaderStack.trailingAnchor constraintEqualToAnchor:diagHeaderCard.trailingAnchor constant:-16],
        [diagHeaderStack.bottomAnchor constraintEqualToAnchor:diagHeaderCard.bottomAnchor constant:-10]
    ]];
    [self.contentStackView addArrangedSubview:diagHeaderCard];

    // Pulse Section (后台释放 - v0.7.8 C2-7 / Q14)
    self.pulseSectionHeaderLabel = [self createSectionHeader:@"后台释放"];
    [self.contentStackView addArrangedSubview:self.pulseSectionHeaderLabel];

    UILabel *pulseNote = [UILabel new];
    pulseNote.translatesAutoresizingMaskIntoConstraints = NO;
    pulseNote.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    pulseNote.textColor = UIColor.secondaryLabelColor;
    pulseNote.numberOfLines = 0;
    pulseNote.text = @"进入后台后按设置向系统发出非致命内存水位信号，不会由我们主动结束 App；系统内存紧张时仍可能按 jetsam 规则终止。不支持应用扩展（PlugIns）、系统应用及 Safari 网页进程。";
    [self.contentStackView addArrangedSubview:pulseNote];

    self.pulseRulesStackView = [UIStackView new];
    self.pulseRulesStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.pulseRulesStackView.axis = UILayoutConstraintAxisVertical;
    self.pulseRulesStackView.spacing = 12;
    [self.contentStackView addArrangedSubview:self.pulseRulesStackView];

    self.addPulseRuleCard = [self createAddPulseRuleCard];
    [self.contentStackView addArrangedSubview:self.addPulseRuleCard];

    // Footer
    UILabel *footer = [UILabel new];
    footer.translatesAutoresizingMaskIntoConstraints = NO;
    footer.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    footer.textColor = UIColor.tertiaryLabelColor;
    footer.textAlignment = NSTextAlignmentCenter;
    footer.numberOfLines = 0;
    footer.text = @"改动实时自动保存 · 亮屏约 10 秒内，锁屏最长约 3 分钟生效";
    [self.contentStackView addArrangedSubview:footer];
}

- (UILabel *)createSectionHeader:(NSString *)title {
    UILabel *lbl = [UILabel new];
    lbl.translatesAutoresizingMaskIntoConstraints = NO;
    lbl.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
    lbl.textColor = UIColor.secondaryLabelColor;
    lbl.text = title;
    return lbl;
}

- (UIView *)createStatusCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"arrow.clockwise.circle.fill"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemBlueColor;

    UILabel *title = [UILabel new];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    title.textColor = UIColor.labelColor;
    title.text = @"超内存重启";

    self.moduleStatusLabel = [UILabel new];
    self.moduleStatusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.moduleStatusLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.moduleStatusLabel.textColor = UIColor.secondaryLabelColor;
    self.moduleStatusLabel.text = @"读取模块状态中...";

    [card addSubview:icon];
    [card addSubview:title];
    [card addSubview:self.moduleStatusLabel];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:16],
        [icon.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:24],
        [icon.heightAnchor constraintEqualToConstant:24],

        [title.topAnchor constraintEqualToAnchor:card.topAnchor constant:12],
        [title.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:12],
        [title.trailingAnchor constraintLessThanOrEqualToAnchor:card.trailingAnchor constant:-16],

        [self.moduleStatusLabel.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:3],
        [self.moduleStatusLabel.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
        [self.moduleStatusLabel.trailingAnchor constraintLessThanOrEqualToAnchor:card.trailingAnchor constant:-16],
        [self.moduleStatusLabel.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-12],
    ]];

    return card;
}

- (UIView *)createAddRuleCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"plus.circle.fill"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemBlueColor;

    UILabel *title = [UILabel new];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    title.textColor = UIColor.systemBlueColor;
    title.text = @"添加规则";

    UIImageView *chev = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"chevron.right"]];
    chev.translatesAutoresizingMaskIntoConstraints = NO;
    chev.tintColor = UIColor.tertiaryLabelColor;

    [card addSubview:icon];
    [card addSubview:title];
    [card addSubview:chev];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:16],
        [icon.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:22],
        [icon.heightAnchor constraintEqualToConstant:22],

        [title.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:10],
        [title.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],

        [chev.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-16],
        [chev.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [chev.widthAnchor constraintEqualToConstant:12],
        [chev.heightAnchor constraintEqualToConstant:14],

        [card.heightAnchor constraintEqualToConstant:52]
    ]];

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(showAddRuleSheet)];
    [card addGestureRecognizer:tap];
    card.userInteractionEnabled = YES;
    return card;
}

- (void)setupSaveNoticeToast {
    self.saveNoticeToast = [UIView new];
    self.saveNoticeToast.translatesAutoresizingMaskIntoConstraints = NO;
    self.saveNoticeToast.backgroundColor = [UIColor colorWithDynamicProvider:^UIColor * _Nonnull(UITraitCollection * _Nonnull tc) {
        if (tc.userInterfaceStyle == UIUserInterfaceStyleDark) {
            return [UIColor colorWithWhite:0.25 alpha:0.96];
        } else {
            return [UIColor colorWithWhite:0.95 alpha:0.96];
        }
    }];
    self.saveNoticeToast.layer.cornerRadius = 18;
    self.saveNoticeToast.layer.cornerCurve = kCACornerCurveContinuous;
    self.saveNoticeToast.layer.shadowColor = UIColor.blackColor.CGColor;
    self.saveNoticeToast.layer.shadowOpacity = 0.12;
    self.saveNoticeToast.layer.shadowOffset = CGSizeMake(0, 3);
    self.saveNoticeToast.layer.shadowRadius = 8;
    self.saveNoticeToast.userInteractionEnabled = NO;
    self.saveNoticeToast.alpha = 0.0;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"checkmark.circle.fill"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemGreenColor;

    UILabel *lbl = [UILabel new];
    lbl.translatesAutoresizingMaskIntoConstraints = NO;
    lbl.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
    lbl.textColor = UIColor.labelColor;
    lbl.text = @"改动已保存 · 亮屏约 10 秒内，锁屏最长约 3 分钟生效";

    [self.saveNoticeToast addSubview:icon];
    [self.saveNoticeToast addSubview:lbl];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:self.saveNoticeToast.leadingAnchor constant:14],
        [icon.centerYAnchor constraintEqualToAnchor:self.saveNoticeToast.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:18],
        [icon.heightAnchor constraintEqualToConstant:18],

        [lbl.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:8],
        [lbl.trailingAnchor constraintEqualToAnchor:self.saveNoticeToast.trailingAnchor constant:-14],
        [lbl.centerYAnchor constraintEqualToAnchor:self.saveNoticeToast.centerYAnchor],

        [self.saveNoticeToast.heightAnchor constraintEqualToConstant:36]
    ]];

    [self.view addSubview:self.saveNoticeToast];
    [NSLayoutConstraint activateConstraints:@[
        [self.saveNoticeToast.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.saveNoticeToast.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:8]
    ]];
}

- (void)showSaveNotice {
    [self.saveNoticeTimer invalidate];
    [self.view bringSubviewToFront:self.saveNoticeToast];
    [UIView animateWithDuration:0.2 animations:^{
        self.saveNoticeToast.alpha = 1.0;
        self.saveNoticeToast.transform = CGAffineTransformIdentity;
    }];

    __weak typeof(self) weakSelf = self;
    self.saveNoticeTimer = [NSTimer scheduledTimerWithTimeInterval:2.5 repeats:NO block:^(NSTimer * _Nonnull timer) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        [UIView animateWithDuration:0.25 animations:^{
            strongSelf.saveNoticeToast.alpha = 0.0;
            strongSelf.saveNoticeToast.transform = CGAffineTransformMakeTranslation(0, -8);
        }];
    }];
}

#pragma mark - Config Management

- (void)loadConfig {
    self.config = [JPRestartConfig loadFromPath:kRestartConfig];
    self.pulseConfig = [JPPulseConfig loadFromPath:kPulseConfig];
    if (self.installedApps.count == 0) {
        self.installedApps = [JPInstalledApp scanInstalledApps];
    }
}

/* DIAG2: 读取 diag.txt 当前等级。严格单行 level=off|basic|detailed|full；
 * 非法/缺失一律显示 off，且不自动改写文件（保留用户排错现场）。 */
- (NSString *)diagCurrentLevel {
    NSError *err = nil;
    NSString *content = [NSString stringWithContentsOfFile:kDiagConfig encoding:NSUTF8StringEncoding error:&err];
    if (!content) return @"off";
    NSString *trimmed = [content stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    for (NSString *v in @[@"off", @"basic", @"detailed", @"full"]) {
        if ([trimmed isEqualToString:[NSString stringWithFormat:@"level=%@", v]]) return v;
    }
    return @"off";
}

- (void)updateDiagLevelMenu {
    NSString *current = [self diagCurrentLevel];
    self.lastDiagLevel = current;
    NSDictionary *titles = @{ @"off":@"OFF", @"basic":@"Basic", @"detailed":@"Detailed", @"full":@"Full" };
    NSString *display = titles[current] ?: @"OFF";
    [self.diagLevelButton setTitle:[NSString stringWithFormat:@"%@  ▾", display] forState:UIControlStateNormal];

    NSMutableArray<UIAction *> *actions = [NSMutableArray array];
    __weak typeof(self) weakSelf = self;
    for (NSString *key in @[@"off", @"basic", @"detailed", @"full"]) {
        UIAction *act = [UIAction actionWithTitle:titles[key] image:nil identifier:nil handler:^(__kindof UIAction * _Nonnull action) {
            [weakSelf selectDiagLevel:key];
        }];
        if ([key isEqualToString:current]) act.state = UIMenuElementStateOn;
        [actions addObject:act];
    }
    self.diagLevelButton.menu = [UIMenu menuWithTitle:@"" children:actions];
}

- (void)selectDiagLevel:(NSString *)newLevel {
    if (![@[@"off", @"basic", @"detailed", @"full"] containsObject:newLevel]) return;
    NSError *err = nil;
    NSString *content = [NSString stringWithFormat:@"level=%@\n", newLevel];
    BOOL ok = [content writeToFile:kDiagConfig atomically:YES encoding:NSUTF8StringEncoding error:&err];

    /* FIX1: 写后属性复核——普通文件（非符号链接）/ 组其他不可写。diag.txt 由 App
     * (mobile) 原子写创建，不再要求 root 属主；daemon 侧用等价专用校验读取。
     * atomic rename 每次换 inode，daemon stat 去重可感知；失败回滚选中项并弹窗。 */
    if (ok) {
        NSDictionary *attrs = [[NSFileManager defaultManager] attributesOfItemAtPath:kDiagConfig error:&err];
        BOOL regular = [[attrs fileType] isEqualToString:NSFileTypeRegular];
        ok = regular && (([attrs filePosixPermissions] & 0022) == 0);
        if (!ok) {
            err = [NSError errorWithDomain:@"JPDiag" code:1
                                  userInfo:@{NSLocalizedDescriptionKey:@"diag.txt 不是合法的普通文件（组/其他不可写）"}];
        }
    }
    if (ok) {
        JPPokeDaemon();
        self.lastDiagSelectTime = CFAbsoluteTimeGetCurrent();
        self.diagFallbackLabel.hidden = YES;
    }
    [self updateDiagLevelMenu];
    if (!ok) {
        JPAppLog(@"CFG_SAVE fail file=diag.txt code=%ld", (long)err.code);
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                       message:[NSString stringWithFormat:@"测试模式保存失败：%@", err.localizedDescription ?: @"写入错误"]
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
    }
}

- (BOOL)saveConfig {
    NSError *err = nil;
    BOOL ok = [self saveConfigWithError:&err];
    if (!ok) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"保存配置失败"
                                                                       message:[NSString stringWithFormat:@"写入 restart.txt 失败：%@", err ? err.localizedDescription : @"未知错误"]
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
        __weak typeof(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf presentViewController:alert animated:YES completion:nil];
        });
    }
    return ok;
}

- (UIView *)createConfigReadErrorCardWithFileName:(NSString *)fileName {
    UIView *errCard = [UIView new];
    errCard.translatesAutoresizingMaskIntoConstraints = NO;
    errCard.backgroundColor = [UIColor.systemRedColor colorWithAlphaComponent:0.08];
    errCard.layer.borderColor = [UIColor.systemRedColor colorWithAlphaComponent:0.35].CGColor;
    errCard.layer.borderWidth = 1.0;
    errCard.layer.cornerRadius = 14;
    errCard.layer.cornerCurve = kCACornerCurveContinuous;
    errCard.clipsToBounds = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"exclamationmark.triangle.fill"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemRedColor;
    icon.contentMode = UIViewContentModeScaleAspectFit;
    [errCard addSubview:icon];

    UILabel *badge = [UILabel new];
    badge.translatesAutoresizingMaskIntoConstraints = NO;
    badge.font = [UIFont systemFontOfSize:13 weight:UIFontWeightBold];
    badge.textColor = UIColor.systemRedColor;
    badge.text = [NSString stringWithFormat:@"配置文件读取失败 (%@)", fileName];
    [errCard addSubview:badge];

    UILabel *tip = [UILabel new];
    tip.translatesAutoresizingMaskIntoConstraints = NO;
    tip.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    tip.textColor = UIColor.secondaryLabelColor;
    tip.numberOfLines = 0;
    tip.text = @"文件存在但编码非 UTF-8 或无法读取。已禁止写入以保护原文件，请使用文本编辑器修复后重新打开本页面。";
    [errCard addSubview:tip];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:errCard.leadingAnchor constant:14],
        [icon.topAnchor constraintEqualToAnchor:errCard.topAnchor constant:14],
        [icon.widthAnchor constraintEqualToConstant:24],
        [icon.heightAnchor constraintEqualToConstant:24],

        [badge.topAnchor constraintEqualToAnchor:errCard.topAnchor constant:14],
        [badge.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:10],
        [badge.trailingAnchor constraintEqualToAnchor:errCard.trailingAnchor constant:-14],

        [tip.topAnchor constraintEqualToAnchor:badge.bottomAnchor constant:4],
        [tip.leadingAnchor constraintEqualToAnchor:badge.leadingAnchor],
        [tip.trailingAnchor constraintEqualToAnchor:errCard.trailingAnchor constant:-14],
        [tip.bottomAnchor constraintEqualToAnchor:errCard.bottomAnchor constant:-14]
    ]];
    return errCard;
}

- (BOOL)saveConfigWithError:(NSError **)error {
    if (!self.config) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"restart.txt 读取失败，已禁止写入以保护原文件"}];
        }
        return NO;
    }
    NSError *err = nil;
    BOOL ok = [self.config saveToPath:kRestartConfig error:&err];
    if (error && err) {
        *error = err;
    }
    if (!ok) {
        [self loadConfig];
        [self rebuildRulesCards];
        return NO;
    }
    [self loadConfig];
    [self rebuildRulesCards];
    [self showSaveNotice];
    return YES;
}

- (void)rebuildRulesCards {
    [self.config updateDuplicateRules];

    for (UIView *v in self.rulesStackView.arrangedSubviews) {
        [self.rulesStackView removeArrangedSubview:v];
        [v removeFromSuperview];
    }

    if (!self.config) {
        [self.rulesStackView addArrangedSubview:[self createConfigReadErrorCardWithFileName:@"restart.txt"]];
        self.rulesSectionHeaderLabel.text = @"超内存重启 (读取失败)";
        return;
    }

    NSUInteger visibleCardsCount = 0;
    for (JPRestartLine *line in self.config.lines) {
        if (!line.isUnknownOrComment && line.rule) {
            visibleCardsCount++;
        } else if (line.isUnknownOrComment && ![line isCommentOrEmpty]) {
            visibleCardsCount++;
        }
    }

    if (visibleCardsCount == 0) {
        UIView *emptyCard = [UIView new];
        emptyCard.translatesAutoresizingMaskIntoConstraints = NO;
        emptyCard.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
        emptyCard.layer.cornerRadius = 14;
        emptyCard.layer.cornerCurve = kCACornerCurveContinuous;

        UILabel *emptyLabel = [UILabel new];
        emptyLabel.translatesAutoresizingMaskIntoConstraints = NO;
        emptyLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
        emptyLabel.textColor = UIColor.secondaryLabelColor;
        emptyLabel.text = @"暂无超内存重启规则，点击下方「添加规则」进行配置";
        emptyLabel.textAlignment = NSTextAlignmentCenter;
        [emptyCard addSubview:emptyLabel];

        [NSLayoutConstraint activateConstraints:@[
            [emptyLabel.centerXAnchor constraintEqualToAnchor:emptyCard.centerXAnchor],
            [emptyLabel.centerYAnchor constraintEqualToAnchor:emptyCard.centerYAnchor],
            [emptyCard.heightAnchor constraintEqualToConstant:64]
        ]];
        [self.rulesStackView addArrangedSubview:emptyCard];
    } else {
        NSDictionary<NSString *, NSNumber *> *counts = [JPRestartConfig loadAll7DayRestartCounts];
        for (JPRestartLine *line in self.config.lines) {
            if (!line.isUnknownOrComment && line.rule) {
                NSInteger count7 = [counts[line.rule.bid] integerValue];
                JPRestartRuleCardView *card = [[JPRestartRuleCardView alloc] initWithRule:line.rule
                                                                                 delegate:self
                                                                            installedApps:self.installedApps
                                                                         restart7DayCount:count7];
                [self.rulesStackView addArrangedSubview:card];
            } else if (line.isUnknownOrComment && ![line isCommentOrEmpty]) {
                JPRestartUnknownLineCardView *card = [[JPRestartUnknownLineCardView alloc] initWithLine:line delegate:self];
                [self.rulesStackView addArrangedSubview:card];
            }
        }
    }

    self.rulesSectionHeaderLabel.text = [NSString stringWithFormat:@"超内存重启 (%lu)", (unsigned long)self.config.rules.count];
}

- (void)rebuildPulseCards {
    [self.pulseConfig updateDuplicateRules];

    for (UIView *v in self.pulseRulesStackView.arrangedSubviews) {
        [self.pulseRulesStackView removeArrangedSubview:v];
        [v removeFromSuperview];
    }

    if (!self.pulseConfig) {
        [self.pulseRulesStackView addArrangedSubview:[self createConfigReadErrorCardWithFileName:@"pulse.txt"]];
        self.pulseSectionHeaderLabel.text = @"后台释放 (读取失败)";
        return;
    }

    NSUInteger visibleCardsCount = 0;
    for (JPPulseLine *line in self.pulseConfig.lines) {
        if (!line.isUnknownOrComment && line.rule) {
            visibleCardsCount++;
        } else if (line.isUnknownOrComment && ![line isCommentOrEmpty]) {
            visibleCardsCount++;
        }
    }

    if (visibleCardsCount == 0) {
        UIView *emptyCard = [UIView new];
        emptyCard.translatesAutoresizingMaskIntoConstraints = NO;
        emptyCard.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
        emptyCard.layer.cornerRadius = 14;
        emptyCard.layer.cornerCurve = kCACornerCurveContinuous;

        UILabel *emptyLabel = [UILabel new];
        emptyLabel.translatesAutoresizingMaskIntoConstraints = NO;
        emptyLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
        emptyLabel.textColor = UIColor.secondaryLabelColor;
        emptyLabel.text = @"暂无后台释放规则，点击下方「添加释放规则」进行配置";
        emptyLabel.textAlignment = NSTextAlignmentCenter;
        [emptyCard addSubview:emptyLabel];

        [NSLayoutConstraint activateConstraints:@[
            [emptyLabel.centerXAnchor constraintEqualToAnchor:emptyCard.centerXAnchor],
            [emptyLabel.centerYAnchor constraintEqualToAnchor:emptyCard.centerYAnchor],
            [emptyCard.heightAnchor constraintEqualToConstant:64]
        ]];
        [self.pulseRulesStackView addArrangedSubview:emptyCard];
    } else {
        JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
        for (JPPulseLine *line in self.pulseConfig.lines) {
            if (!line.isUnknownOrComment && line.rule) {
                JPPulseAppState *ast = st.pulseAppStates[line.rule.bid];
                JPPulseRuleCardView *card = [[JPPulseRuleCardView alloc] initWithRule:line.rule
                                                                             delegate:self
                                                                        installedApps:self.installedApps
                                                                             appState:ast];
                [self.pulseRulesStackView addArrangedSubview:card];
            } else if (line.isUnknownOrComment && ![line isCommentOrEmpty]) {
                JPPulseUnknownLineCardView *card = [[JPPulseUnknownLineCardView alloc] initWithLine:line delegate:self];
                [self.pulseRulesStackView addArrangedSubview:card];
            }
        }
    }

    self.pulseSectionHeaderLabel.text = [NSString stringWithFormat:@"后台释放 (%lu)", (unsigned long)self.pulseConfig.rules.count];
}

- (void)refreshStatus {
    BOOL hadNoRestart = (self.config == nil);
    BOOL hadNoPulse = (self.pulseConfig == nil);
    if (hadNoRestart || hadNoPulse) {
        [self loadConfig];
        if (hadNoRestart && self.config) [self rebuildRulesCards];
        if (hadNoPulse && self.pulseConfig) [self rebuildPulseCards];
    }

    JPDaemonState dState = [JPDaemonManager daemonStateWithLastSpawnTime:self.lastSpawnTime];
    BOOL running = (dState == JPDaemonStateRunning);
    self.deadBanner.hidden = (dState != JPDaemonStateDead);

    JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
    self.restartSupport = running && st.restartSupport;
    self.pulseSupport = running && st.pulseSupport;

    /* 同步测试模式按钮（仅当文件等级变化时重建菜单，避免 3s 轮询闪烁/关闭已展开菜单） */
    NSString *curDiag = [self diagCurrentLevel];
    if (![curDiag isEqualToString:self.lastDiagLevel]) {
        [self updateDiagLevelMenu];
    }
    BOOL withinDiagGrace = (self.lastDiagSelectTime > 0 && (CFAbsoluteTimeGetCurrent() - self.lastDiagSelectTime) < 8.0);
    if (!withinDiagGrace) {
        self.diagFallbackLabel.hidden = !(running && st.diagFallback);
    }

    /* 复用本次加载的 st 与 self.config 刷新全部释放规则卡片（消除 N+1 读盘，同步熔断/冷却与当日次数） */
    for (UIView *v in self.pulseRulesStackView.arrangedSubviews) {
        if ([v isKindOfClass:[JPPulseRuleCardView class]]) {
            JPPulseRuleCardView *card = (JPPulseRuleCardView *)v;
            [card updateStatusWithStatusInfo:st restartConfig:self.config];
        }
    }

    NSString *appVersion = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"0.7.8";
    NSString *appCommit = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"JPGitCommit"] ?: @"";
    BOOL isOutdated = running && (!st.restartSupport || !st.pulseSupport || JPCheckVersionOrCommitMismatch(st, appVersion, appCommit));
    self.versionWarningBanner.hidden = !isOutdated;

    if (running && st.pulseCorrupt) {
        if (st.pulseCorruptBid.length > 0) {
            NSString *appName = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", st.pulseCorruptBid], self.installedApps);
            if (appName.length == 0) appName = st.pulseCorruptBid;
            self.pulseCorruptLabel.text = [NSString stringWithFormat:@"建议强制关闭「%@」一次（后台释放异常恢复）", appName];
        } else {
            self.pulseCorruptLabel.text = @"请强制关闭最近被后台释放的 App（后台释放异常恢复）";
        }
        self.pulseCorruptBanner.hidden = NO;
    } else {
        self.pulseCorruptBanner.hidden = YES;
    }

    if (!running) {
        self.moduleStatusLabel.text = @"守护进程未运行";
        self.moduleStatusLabel.textColor = UIColor.systemRedColor;
        self.addRuleCard.alpha = 0.5;
        self.addRuleCard.userInteractionEnabled = NO;
        self.addPulseRuleCard.alpha = 0.5;
        self.addPulseRuleCard.userInteractionEnabled = NO;
        return;
    }

    if (isOutdated) {
        self.moduleStatusLabel.text = @"守护进程不是当前版本，请重启";
        self.moduleStatusLabel.textColor = UIColor.systemOrangeColor;
        self.addRuleCard.alpha = 0.5;
        self.addRuleCard.userInteractionEnabled = NO;
        self.addPulseRuleCard.alpha = 0.5;
        self.addPulseRuleCard.userInteractionEnabled = NO;
    } else if (st.cfgBad > 0 || st.pulseCfgBad > 0) {
        NSMutableArray<NSString *> *badParts = [NSMutableArray array];
        if (st.cfgBad > 0) [badParts addObject:[NSString stringWithFormat:@"重启配置 %ld 行无效", (long)st.cfgBad]];
        if (st.pulseCfgBad > 0) [badParts addObject:[NSString stringWithFormat:@"释放配置 %ld 行无效", (long)st.pulseCfgBad]];
        self.moduleStatusLabel.text = [badParts componentsJoinedByString:@" · "];
        self.moduleStatusLabel.textColor = UIColor.systemOrangeColor;
        self.addRuleCard.alpha = self.config ? 1.0 : 0.5;
        self.addRuleCard.userInteractionEnabled = (self.config != nil);
        self.addPulseRuleCard.alpha = self.pulseConfig ? 1.0 : 0.5;
        self.addPulseRuleCard.userInteractionEnabled = (self.pulseConfig != nil);
    } else {
        if (st.pulseToday > 0) {
            self.moduleStatusLabel.text = [NSString stringWithFormat:@"模块状态：正常运行中 · 今日释放 %ld 次", (long)st.pulseToday];
        } else {
            self.moduleStatusLabel.text = @"模块状态：正常运行中";
        }
        self.moduleStatusLabel.textColor = UIColor.systemGreenColor;
        self.addRuleCard.alpha = self.config ? 1.0 : 0.5;
        self.addRuleCard.userInteractionEnabled = (self.config != nil);
        self.addPulseRuleCard.alpha = self.pulseConfig ? 1.0 : 0.5;
        self.addPulseRuleCard.userInteractionEnabled = (self.pulseConfig != nil);
    }
}

- (void)handleStatusCardLongPress:(UILongPressGestureRecognizer *)gesture {
    if (gesture.state != UIGestureRecognizerStateBegan) return;
    [JPDaemonManager runProbeDiagnosticsFromViewController:self];
}

- (void)startDaemon {
    if ([JPDaemonManager daemonStateWithLastSpawnTime:self.lastSpawnTime] == JPDaemonStateRunning) {
        [self restartDaemon];
        return;
    }
    if ([JPDaemonManager daemonStateWithLastSpawnTime:self.lastSpawnTime] == JPDaemonStateDead) {
        [NSFileManager.defaultManager removeItemAtPath:kPidFile error:nil];
    }
    CFAbsoluteTime t = 0;
    int rc = [JPDaemonManager startDaemonWithLastSpawnTime:&t];
    if (rc == 0) self.lastSpawnTime = t;

    if (rc != 0) {
        [JPDaemonManager handleSpawnFailure:rc fromViewController:self];
    }
    [self refreshStatus];
}

- (void)restartDaemon {
    if (self.restartInProgress || s_restartInProgress) return;
    self.restartInProgress = YES;
    s_restartInProgress = YES;
    self.versionWarningBanner.enabled = NO;

    __weak typeof(self) weakSelf = self;
    [JPDaemonManager precheckDaemonAsyncWithCompletion:^(BOOL passed, int pre_rc, int pre_exit, int pre_sig, int pre_errno, NSString *pre_reason) {
        JPAppLog(@"DAEMON_OP op=restart_precheck ok=%d rc=%d exit=%d sig=%d err=%d",
                 passed ? 1 : 0, pre_rc, pre_exit, pre_sig, pre_errno);
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!passed) {
            NSLog(@"SPAWN_PRECHECK_FAIL rc=%d exit=%d sig=%d errno=%d", pre_rc, pre_exit, pre_sig, pre_errno);
            s_restartInProgress = NO;
            if (!strongSelf) return;
            strongSelf.restartInProgress = NO;
            strongSelf.versionWarningBanner.enabled = YES;
            NSString *errDetail = (pre_errno == ETIMEDOUT)
                ? @"(5 秒内未退出，已结束探测进程)"
                : ((pre_errno != 0)
                    ? [NSString stringWithFormat:@"(rc=%d, exit=%d, sig=%d, errno=%d: %s)", pre_rc, pre_exit, pre_sig, pre_errno, strerror(pre_errno)]
                    : [NSString stringWithFormat:@"(rc=%d, exit=%d, sig=%d)", pre_rc, pre_exit, pre_sig]);
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"预检失败，已保持旧守护进程运行"
                                                                           message:[NSString stringWithFormat:@"重启预检失败: %@\n%@\n旧守护进程未停止，继续保持运行。",
                                                                                    pre_reason ?: @"未知错误", errDetail]
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:alert animated:YES completion:nil];
            return;
        }
        if (!strongSelf) {
            s_restartInProgress = NO;
            return;
        }

        [JPDaemonManager stopDaemon];
        NSString *pidStr = [NSString stringWithContentsOfFile:kPidFile encoding:NSUTF8StringEncoding error:nil];
        pid_t pid = (pid_t)[pidStr intValue];
        JPPidCheckResult pidChk = (pid > 0) ? JPCheckPidJetpilotd(pid, NULL, NULL) : JPPidCheckNoMatch;
        if (pidChk == JPPidCheckMatch) {
            kill(pid, SIGTERM);
        } else if (pidChk == JPPidCheckUnknown) {
            /* 权限未知（如 EPERM）：严禁删 kPidFile 或置 pid=0，交由 JPWaitForDaemonExit 看 pid 文件等待 */
        } else {
            [NSFileManager.defaultManager removeItemAtPath:kPidFile error:nil];
            pid = 0;
        }
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            BOOL exited = JPWaitForDaemonExit(pid);
            JPAppLog(@"DAEMON_OP op=restart_wait pid=%d exited=%d", (int)pid, exited ? 1 : 0);
            if (!exited) {
                [@"run" writeToFile:kFlag atomically:YES encoding:NSUTF8StringEncoding error:nil];
                dispatch_async(dispatch_get_main_queue(), ^{
                    s_restartInProgress = NO;
                    __strong typeof(weakSelf) innerSelf = weakSelf;
                    if (!innerSelf) return;
                    innerSelf.restartInProgress = NO;
                    innerSelf.versionWarningBanner.enabled = YES;
                    [innerSelf refreshStatus];
                    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"重启失败"
                                                                                   message:@"旧守护进程未退出，请稍后再试"
                                                                            preferredStyle:UIAlertControllerStyleAlert];
                    [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
                    [innerSelf presentViewController:alert animated:YES completion:nil];
                });
                return;
            }
            [NSFileManager.defaultManager removeItemAtPath:kPidFile error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{
                s_restartInProgress = NO;
                __strong typeof(weakSelf) innerSelf = weakSelf;
                if (!innerSelf) return;
                innerSelf.restartInProgress = NO;
                innerSelf.versionWarningBanner.enabled = YES;
                [innerSelf startDaemon];
            });
        });
    }];
}

#pragma mark - Actions

- (void)showAddRuleSheet {
    if (!self.config) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"配置读取失败"
                                                                       message:@"restart.txt 读取失败或损坏，已禁止写入。请修复后重试。"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    if (!self.restartSupport) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"守护进程版本过旧"
                                                                       message:@"当前守护进程不支持超内存重启，请先重启守护进程"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    if (self.config.rules.count >= 32) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"规则已达上限"
                                                                       message:@"最多支持添加 32 条超内存重启规则"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    JPAppPickerViewController *picker = [JPAppPickerViewController new];
    picker.userAppsOnly = YES;
    picker.isRestartPicker = YES;
    picker.allApps = self.installedApps;
    __weak typeof(self) weakSelf = self;
    picker.isAppExistingBlock = ^BOOL(JPInstalledApp *app) {
        for (JPRestartRule *r in weakSelf.config.rules) {
            if ([r.bid isEqualToString:app.bundleId]) return YES;
        }
        return NO;
    };

    picker.onSelectRestartBid = ^(NSString *bid, NSString *displayName) {
        JPRestartRule *existing = [weakSelf.config ruleForBundleId:bid];
        if (existing) {
            [weakSelf openEditRuleController:existing isNew:NO];
            return;
        }

        JPRestartRule *newRule = [JPRestartRule new];
        newRule.bid = bid;
        newRule.displayName = displayName;
        newRule.thr = 800;
        newRule.bg = 600;
        newRule.max = 3;
        newRule.relaunch = 1;
        newRule.isEnabled = YES;

        [weakSelf openEditRuleController:newRule isNew:YES];
    };

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:picker];
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController *sheet = nav.sheetPresentationController;
        sheet.detents = @[UISheetPresentationControllerDetent.mediumDetent, UISheetPresentationControllerDetent.largeDetent];
        sheet.prefersGrabberVisible = YES;
    }
    [self presentViewController:nav animated:YES completion:nil];
}

- (void)openEditRuleController:(JPRestartRule *)rule isNew:(BOOL)isNew {
    if (!self.restartSupport) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"守护进程版本过旧"
                                                                       message:@"当前守护进程不支持超内存重启，编辑项不可用，请先重启守护进程"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    JPRestartRuleEditViewController *vc = [JPRestartRuleEditViewController new];
    vc.rule = rule;
    vc.installedApps = self.installedApps;
    vc.isNewRule = isNew;
    vc.delegate = self;

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:vc];
    [self presentViewController:nav animated:YES completion:nil];
}

#pragma mark - JPRestartRuleCardViewDelegate

- (void)restartRuleCardViewDidTap:(JPRestartRuleCardView *)card {
    [self openEditRuleController:card.rule isNew:NO];
}

#pragma mark - JPRestartUnknownLineCardViewDelegate

- (void)restartUnknownLineCardViewDidRequestDelete:(JPRestartLine *)line {
    if (!self.config) return;
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"移除无效配置行"
                                                                   message:[NSString stringWithFormat:@"确定要移除此无效配置行吗？\n\n%@", line.rawText ?: @""]
                                                            preferredStyle:UIAlertControllerStyleActionSheet];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"移除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        [weakSelf.config removeLine:line];
        [weakSelf saveConfig];
        [weakSelf rebuildRulesCards];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMidY(self.view.bounds), 1, 1);
        alert.popoverPresentationController.permittedArrowDirections = 0;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [self presentViewController:alert animated:YES completion:nil];
    });
}

#pragma mark - JPRestartRuleEditViewControllerDelegate

- (BOOL)restartRuleEditViewControllerDidSave:(JPRestartRule *)rule error:(NSError **)error {
    if (!self.config) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"restart.txt 读取失败，已禁止写入以保护原文件"}];
        }
        return NO;
    }
    [self.config setRule:rule forBundleId:rule.bid];
    return [self saveConfigWithError:error];
}

- (BOOL)restartRuleEditViewControllerDidDelete:(JPRestartRule *)rule error:(NSError **)error {
    if (!self.config) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"restart.txt 读取失败，已禁止写入以保护原文件"}];
        }
        return NO;
    }
    JPRestartLine *line = [self.config lineForRule:rule];
    if (!line) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"规则已变化，请刷新后重试"}];
        }
        return NO;
    }
    [self.config removeLine:line];
    return [self saveConfigWithError:error];
}

- (UIView *)createAddPulseRuleCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"plus.circle.fill"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemBlueColor;

    UILabel *title = [UILabel new];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    title.textColor = UIColor.systemBlueColor;
    title.text = @"添加释放规则";

    UIImageView *chev = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"chevron.right"]];
    chev.translatesAutoresizingMaskIntoConstraints = NO;
    chev.tintColor = UIColor.tertiaryLabelColor;

    [card addSubview:icon];
    [card addSubview:title];
    [card addSubview:chev];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:16],
        [icon.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:22],
        [icon.heightAnchor constraintEqualToConstant:22],

        [title.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:10],
        [title.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],

        [chev.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-16],
        [chev.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [chev.widthAnchor constraintEqualToConstant:12],
        [chev.heightAnchor constraintEqualToConstant:14],

        [card.heightAnchor constraintEqualToConstant:52]
    ]];

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(showAddPulseRuleSheet)];
    [card addGestureRecognizer:tap];
    card.userInteractionEnabled = YES;
    return card;
}

- (void)showAddPulseRuleSheet {
    if (!self.pulseConfig) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"配置读取失败"
                                                                       message:@"pulse.txt 读取失败或损坏，已禁止写入。请修复后重试。"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    if (!self.pulseSupport) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"守护进程版本过旧"
                                                                       message:@"当前守护进程不支持后台释放，请先重启守护进程"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    if (self.pulseConfig.rules.count >= 32) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"规则已达上限"
                                                                       message:@"最多支持添加 32 条后台释放规则"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    JPAppPickerViewController *picker = [JPAppPickerViewController new];
    picker.userAppsOnly = YES;
    picker.isPulsePicker = YES;
    picker.allApps = self.installedApps;
    __weak typeof(self) weakSelf = self;
    picker.isAppExistingBlock = ^BOOL(JPInstalledApp *app) {
        for (JPPulseRule *r in weakSelf.pulseConfig.rules) {
            if ([r.bid isEqualToString:app.bundleId]) return YES;
        }
        return NO;
    };

    picker.onSelectPulseBid = ^(NSString *bid, NSString *displayName) {
        JPPulseRule *existing = [weakSelf.pulseConfig ruleForBundleId:bid];
        if (existing) {
            [weakSelf openEditPulseRuleController:existing isNew:NO];
            return;
        }

        NSInteger defTarget = 400;
        if ([bid isEqualToString:@"com.tencent.xin"]) {
            defTarget = 550;
        } else {
            NSString *bContent = [NSString stringWithContentsOfFile:kBandsPath encoding:NSUTF8StringEncoding error:nil];
            if (bContent.length > 0) {
                JPBandsSnapshot *snap = [JPBandsSnapshot parseSnapshotContent:bContent expectedToken:nil];
                JPBandsProcess *p = [snap bestProcessForBundleId:bid];
                if (p && p.hasFp && p.fpMb > 0) {
                    defTarget = MAX(kPulseMinTargetMB, p.fpMb + 100);
                }
            }
        }
        if (defTarget > kPulseMaxTargetMB) defTarget = kPulseMaxTargetMB;
        if (defTarget < kPulseMinTargetMB) defTarget = kPulseMinTargetMB;

        JPRestartRule *rst = [weakSelf.config ruleForBundleId:bid];
        if (rst && rst.isEnabled && rst.thr > 0 && defTarget > rst.thr - 200) {
            defTarget = MAX(kPulseMinTargetMB, rst.thr - 200);
        }

        JPPulseRule *newRule = [JPPulseRule new];
        newRule.bid = bid;
        newRule.displayName = displayName;
        newRule.target = defTarget;
        newRule.delay = 10;
        newRule.n = 10;
        newRule.daymax = 30;
        newRule.enabled = NO; // 手动新加规则默认关闭 (Q6 / C2-7)

        [weakSelf openEditPulseRuleController:newRule isNew:YES];
    };

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:picker];
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController *sheet = nav.sheetPresentationController;
        sheet.detents = @[UISheetPresentationControllerDetent.mediumDetent, UISheetPresentationControllerDetent.largeDetent];
        sheet.prefersGrabberVisible = YES;
    }
    [self presentViewController:nav animated:YES completion:nil];
}

- (void)openEditPulseRuleController:(JPPulseRule *)rule isNew:(BOOL)isNew {
    if (!self.pulseSupport) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"守护进程版本过旧"
                                                                       message:@"当前守护进程不支持后台释放，编辑项不可用，请先重启守护进程"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    JPPulseRuleEditViewController *vc = [JPPulseRuleEditViewController new];
    vc.rule = rule;
    vc.installedApps = self.installedApps;
    vc.isNewRule = isNew;
    vc.delegate = self;

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:vc];
    [self presentViewController:nav animated:YES completion:nil];
}

- (BOOL)savePulseConfig {
    NSError *err = nil;
    BOOL ok = [self savePulseConfigWithError:&err];
    if (!ok) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"保存配置失败"
                                                                       message:[NSString stringWithFormat:@"写入 pulse.txt 失败：%@", err ? err.localizedDescription : @"未知错误"]
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
        __weak typeof(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf presentViewController:alert animated:YES completion:nil];
        });
    }
    return ok;
}

- (BOOL)savePulseConfigWithError:(NSError **)error {
    if (!self.pulseConfig) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"pulse.txt 读取失败，已禁止写入以保护原文件"}];
        }
        return NO;
    }
    NSError *err = nil;
    BOOL ok = [self.pulseConfig saveToPath:kPulseConfig error:&err];
    if (error && err) {
        *error = err;
    }
    if (!ok) {
        [self loadConfig];
        [self rebuildPulseCards];
        return NO;
    }
    [self loadConfig];
    [self rebuildPulseCards];
    [self showSaveNotice];
    return YES;
}

#pragma mark - JPPulseRuleCardViewDelegate

- (void)pulseRuleCardViewDidTap:(JPPulseRuleCardView *)card {
    [self openEditPulseRuleController:card.rule isNew:NO];
}

- (void)pulseRuleCardViewDidToggle:(JPPulseRuleCardView *)card enabled:(BOOL)enabled {
    if (!self.pulseConfig) {
        card.toggleSwitch.on = !enabled;
        card.rule.enabled = !enabled;
        [card updateStatusWithStatusInfo:nil restartConfig:self.config];
        return;
    }
    card.rule.enabled = enabled;
    [card updateStatusWithStatusInfo:nil restartConfig:self.config];
    NSError *err = nil;
    BOOL ok = [self.pulseConfig saveToPath:kPulseConfig error:&err];
    if (!ok) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"保存配置失败"
                                                                       message:[NSString stringWithFormat:@"写入 pulse.txt 失败：%@", err ? err.localizedDescription : @"未知错误"]
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self presentViewController:alert animated:YES completion:nil];
        });
        [self loadConfig];
        [self rebuildPulseCards];
    } else {
        [self showSaveNotice];
    }
}

#pragma mark - JPPulseUnknownLineCardViewDelegate

- (void)pulseUnknownLineCardViewDidRequestDelete:(JPPulseLine *)line {
    if (!self.pulseConfig) return;
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"移除无效配置行"
                                                                   message:[NSString stringWithFormat:@"确定要移除此无效配置行吗？\n\n%@", line.rawText ?: @""]
                                                            preferredStyle:UIAlertControllerStyleActionSheet];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"移除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        [weakSelf.pulseConfig removeLine:line];
        [weakSelf savePulseConfig];
        [weakSelf rebuildPulseCards];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMidY(self.view.bounds), 1, 1);
        alert.popoverPresentationController.permittedArrowDirections = 0;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [self presentViewController:alert animated:YES completion:nil];
    });
}

#pragma mark - JPPulseRuleEditViewControllerDelegate

- (BOOL)pulseRuleEditViewControllerDidSave:(JPPulseRule *)rule error:(NSError **)error {
    if (!self.pulseConfig) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"pulse.txt 读取失败，已禁止写入以保护原文件"}];
        }
        return NO;
    }
    [self.pulseConfig setRule:rule forBundleId:rule.bid];
    return [self savePulseConfigWithError:error];
}

- (BOOL)pulseRuleEditViewControllerDidDelete:(JPPulseRule *)rule error:(NSError **)error {
    if (!self.pulseConfig) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"pulse.txt 读取失败，已禁止写入以保护原文件"}];
        }
        return NO;
    }
    JPPulseLine *line = [self.pulseConfig lineForRule:rule];
    if (!line) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"规则已变化，请刷新后重试"}];
        }
        return NO;
    }
    [self.pulseConfig removeLine:line];
    return [self savePulseConfigWithError:error];
}

@end





