#import "JPBgKillTabVC.h"
#import "JPDaemonManager.h"
#import "JPSharedViews.h"
#import "JPMainTabVC.h"
#include <signal.h>
#include <string.h>
#include <errno.h>

#pragma mark - Views: Background Kill Views & Controllers (Card K)


@implementation JPBgKillSwitch
- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    CGRect bounds = self.bounds;
    CGFloat widthDelta = MAX(44.0 - bounds.size.width, 0.0);
    CGFloat heightDelta = MAX(44.0 - bounds.size.height, 0.0);
    CGRect hitFrame = CGRectInset(bounds, -0.5 * widthDelta, -0.5 * heightDelta);
    return CGRectContainsPoint(hitFrame, point);
}
@end






@implementation JPBgKillRuleCardView

- (instancetype)initWithRule:(JPBgKillRule *)rule
                    delegate:(id<JPBgKillRuleCardViewDelegate>)delegate
               installedApps:(NSArray<JPInstalledApp *> *)installedApps
                    appState:(JPBgKillAppState *)appState {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _rule = rule;
        _delegate = delegate;
        _installedApps = installedApps;
        _appState = appState;
        [self setupUI];
        [self updateStatus];
    }
    return self;
}

- (void)setupUI {
    self.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    self.layer.cornerRadius = 14;
    self.layer.cornerCurve = kCACornerCurveContinuous;
    self.clipsToBounds = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;

    self.iconImageView = [UIImageView new];
    self.iconImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconImageView.contentMode = UIViewContentModeScaleAspectFit;
    self.iconImageView.layer.cornerRadius = 8;
    self.iconImageView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconImageView.clipsToBounds = YES;
    self.iconImageView.image = JPIconForFragment([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
    [self addSubview:self.iconImageView];

    self.ruleSwitch = [JPBgKillSwitch new];
    self.ruleSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    self.ruleSwitch.on = self.rule.isEnabled;
    [self.ruleSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                     forAxis:UILayoutConstraintAxisHorizontal];
    [self.ruleSwitch setContentHuggingPriority:UILayoutPriorityRequired
                                       forAxis:UILayoutConstraintAxisHorizontal];
    [self.ruleSwitch addTarget:self action:@selector(switchToggled:) forControlEvents:UIControlEventValueChanged];
    [self addSubview:self.ruleSwitch];

    self.titleLabel = [UILabel new];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.labelColor;
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.titleLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                                     forAxis:UILayoutConstraintAxisHorizontal];
    NSString *dName = ResolveDisplayNameHelper([NSString stringWithFormat:@"bid:%@", self.rule.bid], self.installedApps);
    if (dName.length == 0) dName = self.rule.displayName.length > 0 ? self.rule.displayName : self.rule.bid;
    self.titleLabel.text = dName;
    [self addSubview:self.titleLabel];

    self.subtitleLabel = [UILabel new];
    self.subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.subtitleLabel.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
    self.subtitleLabel.textColor = UIColor.secondaryLabelColor;
    self.subtitleLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [self.subtitleLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                                        forAxis:UILayoutConstraintAxisHorizontal];
    self.subtitleLabel.text = self.rule.bid;
    [self addSubview:self.subtitleLabel];

    self.paramLabel = [UILabel new];
    self.paramLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.paramLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    self.paramLabel.textColor = UIColor.secondaryLabelColor;
    self.paramLabel.numberOfLines = 0;
    self.paramLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.paramLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                                     forAxis:UILayoutConstraintAxisHorizontal];
    [self.paramLabel setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                     forAxis:UILayoutConstraintAxisVertical];
    [self addSubview:self.paramLabel];

    self.statusLabel = [UILabel new];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                                      forAxis:UILayoutConstraintAxisHorizontal];
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                      forAxis:UILayoutConstraintAxisVertical];
    [self addSubview:self.statusLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconImageView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:14],
        [self.iconImageView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.iconImageView.topAnchor constraintGreaterThanOrEqualToAnchor:self.topAnchor constant:12],
        [self.iconImageView.bottomAnchor constraintLessThanOrEqualToAnchor:self.bottomAnchor constant:-12],
        [self.iconImageView.widthAnchor constraintEqualToConstant:40],
        [self.iconImageView.heightAnchor constraintEqualToConstant:40],

        [self.ruleSwitch.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-14],
        [self.ruleSwitch.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.ruleSwitch.leadingAnchor constant:-8],

        [self.subtitleLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2],
        [self.subtitleLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.subtitleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.ruleSwitch.leadingAnchor constant:-8],

        [self.paramLabel.topAnchor constraintEqualToAnchor:self.subtitleLabel.bottomAnchor constant:3],
        [self.paramLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.paramLabel.trailingAnchor constraintEqualToAnchor:self.ruleSwitch.leadingAnchor constant:-8],

        [self.statusLabel.topAnchor constraintEqualToAnchor:self.paramLabel.bottomAnchor constant:3],
        [self.statusLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.statusLabel.trailingAnchor constraintEqualToAnchor:self.ruleSwitch.leadingAnchor constant:-8],
        [self.statusLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12]
    ]];

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(cardTapped:)];
    [self addGestureRecognizer:tap];
    self.userInteractionEnabled = YES;
}

- (void)cardTapped:(UITapGestureRecognizer *)gesture {
    CGPoint loc = [gesture locationInView:self];
    if (CGRectContainsPoint(self.ruleSwitch.frame, loc)) return;
    if ([self.delegate respondsToSelector:@selector(bgKillRuleCardViewDidTap:)]) {
        [self.delegate bgKillRuleCardViewDidTap:self];
    }
}

- (void)updateStatusWithAppState:(JPBgKillAppState *)appState {
    self.appState = appState;
    [self updateStatus];
}

- (void)updateStatus {
    self.ruleSwitch.on = self.rule.isEnabled;
    NSInteger today = self.appState ? self.appState.today : 0;
    NSString *nfTag = self.rule.noFreeze ? @" · 禁冻结" : @"";
    NSString *paramText = (self.rule.min == 0)
        ? [NSString stringWithFormat:@"后台立即清理%@", nfTag]
        : [NSString stringWithFormat:@"后台 %ld 分钟清理%@", (long)self.rule.min, nfTag];
    if (self.rule.isDuplicate) {
        self.paramLabel.text = @"⚠️ 重复，只有第一条生效";
        self.paramLabel.textColor = UIColor.systemRedColor;
        self.statusLabel.text = [NSString stringWithFormat:@"今日 %ld 次", (long)today];
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 1.0;
    } else if (!self.rule.isEnabled) {
        self.paramLabel.text = paramText;
        self.paramLabel.textColor = UIColor.secondaryLabelColor;
        self.statusLabel.text = [NSString stringWithFormat:@"已停用 · 今日 %ld 次", (long)today];
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 0.65;
    } else {
        self.paramLabel.text = paramText;
        self.paramLabel.textColor = UIColor.secondaryLabelColor;
        self.statusLabel.text = [NSString stringWithFormat:@"今日 %ld 次", (long)today];
        self.statusLabel.textColor = (today > 0) ? UIColor.systemGreenColor : UIColor.secondaryLabelColor;
        self.alpha = 1.0;
    }
}

- (void)switchToggled:(UISwitch *)sender {
    self.rule.enabled = sender.isOn;
    [self updateStatus];
    if ([self.delegate respondsToSelector:@selector(bgKillRuleCardViewDidToggle:enabled:)]) {
        [self.delegate bgKillRuleCardViewDidToggle:self enabled:sender.isOn];
    }
}

@end






@implementation JPBgKillUnknownLineCardView

- (instancetype)initWithLine:(JPBgKillLine *)line delegate:(id<JPBgKillUnknownLineCardViewDelegate>)delegate {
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
    if ([self.delegate respondsToSelector:@selector(bgKillUnknownLineCardViewDidRequestDelete:)]) {
        [self.delegate bgKillUnknownLineCardViewDidRequestDelete:self.line];
    }
}

@end






@implementation JPBgKillRuleEditViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = self.isNewRule ? @"添加清理规则" : @"编辑清理规则";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.currentMin = (self.rule.min >= kBgKillMinMin && self.rule.min <= kBgKillMaxMin) ? self.rule.min : kBgKillDefaultMin;
    self.currentMax = (self.rule.max >= kBgKillMinMax && self.rule.max <= kBgKillMaxMax) ? self.rule.max : kBgKillDefaultMax;
    self.isEnabled = self.rule.isEnabled;
    self.currentNoFreeze = self.rule.noFreeze;
    self.currentDisplayName = self.rule.displayName ?: @"";

    JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
    JPBgKillAppState *ast = st.bgkillAppStates[self.rule.bid];
    self.todayCount = ast ? ast.today : 0;

    JPRestartConfig *rstConfig = [JPRestartConfig loadFromPath:kRestartConfig];
    JPRestartRule *rstRule = [rstConfig ruleForBundleId:self.rule.bid];
    self.hasRelaunchRestartRule = (rstRule && rstRule.isEnabled && rstRule.relaunch == 1);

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
        if (self.currentMin < kBgKillMinMin || self.currentMin > kBgKillMaxMin) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"后台判定时长必须在 %ld 到 %ld 分钟之间", (long)kBgKillMinMin, (long)kBgKillMaxMin]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
        if (self.currentMax < kBgKillMinMax || self.currentMax > kBgKillMaxMax) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"每天上限必须在 %ld 到 %ld 次之间", (long)kBgKillMinMax, (long)kBgKillMaxMax]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:err animated:YES completion:nil];
            return;
        }
    }

    self.rule.min = self.currentMin;
    self.rule.max = self.currentMax;
    self.rule.enabled = self.isEnabled;
    self.rule.noFreeze = self.currentNoFreeze;
    self.rule.displayName = self.currentDisplayName;

    NSError *error = nil;
    BOOL ok = YES;
    if ([self.delegate respondsToSelector:@selector(bgKillRuleEditViewControllerDidSave:error:)]) {
        ok = [self.delegate bgKillRuleEditViewControllerDidSave:self.rule error:&error];
    }
    if (!ok) {
        NSString *errMsg = error ? error.localizedDescription : @"未知错误";
        UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"保存配置失败"
                                                                         message:[NSString stringWithFormat:@"写入 bgkill.txt 失败：%@", errMsg]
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
    if (section == 2) return 3;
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
        UIView *footer = [UIView new];
        UIStackView *stack = [UIStackView new];
        stack.translatesAutoresizingMaskIntoConstraints = NO;
        stack.axis = UILayoutConstraintAxisVertical;
        stack.spacing = 8;
        [footer addSubview:stack];

        [NSLayoutConstraint activateConstraints:@[
            [stack.topAnchor constraintEqualToAnchor:footer.topAnchor constant:6],
            [stack.leadingAnchor constraintEqualToAnchor:footer.leadingAnchor constant:16],
            [stack.trailingAnchor constraintEqualToAnchor:footer.trailingAnchor constant:-16],
            [stack.bottomAnchor constraintEqualToAnchor:footer.bottomAnchor constant:-6]
        ]];

        UILabel *fixedLabel = [UILabel new];
        fixedLabel.translatesAutoresizingMaskIntoConstraints = NO;
        fixedLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        fixedLabel.textColor = UIColor.secondaryLabelColor;
        fixedLabel.numberOfLines = 0;
        fixedLabel.text = @"在后台连续待满设定时间就直接结束这个 App，不看内存。正在播放、导航、通话或下载的 App 也会被结束，不要给这类 App 开启。锁屏期间照样计时。";
        [stack addArrangedSubview:fixedLabel];

        UILabel *noFreezeLabel = [UILabel new];
        noFreezeLabel.translatesAutoresizingMaskIntoConstraints = NO;
        noFreezeLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        noFreezeLabel.textColor = UIColor.secondaryLabelColor;
        noFreezeLabel.numberOfLines = 0;
        noFreezeLabel.text = @"「禁止系统冻结」开启后，系统不再把该 App 冻结压入闪存（减少无用冻结与闪存写入），适合用完即走的 App；关闭开关、删规则或停止守护进程时自动恢复系统默认。";
        [stack addArrangedSubview:noFreezeLabel];

        if (self.currentMin == 0) {
            UILabel *min0Label = [UILabel new];
            min0Label.translatesAutoresizingMaskIntoConstraints = NO;
            min0Label.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
            min0Label.textColor = UIColor.systemOrangeColor;
            min0Label.numberOfLines = 0;
            min0Label.text = @"⚠️ 切到后台约 10 秒内就会被结束（锁屏时最长约 3 分钟），包括跳到别的 App 付款或验证的情况。";
            [stack addArrangedSubview:min0Label];
        }

        if (self.hasRelaunchRestartRule) {
            UILabel *d3Label = [UILabel new];
            d3Label.translatesAutoresizingMaskIntoConstraints = NO;
            d3Label.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
            d3Label.textColor = UIColor.systemOrangeColor;
            d3Label.numberOfLines = 0;
            d3Label.text = @"⚠️ 重启规则拉起后，App 会在后台再次计时，满设定时间后会被结束。";
            [stack addArrangedSubview:d3Label];
        }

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
            cell.textLabel.text = @"今日已清理";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld 次", (long)self.todayCount];
        }
        return cell;
    } else if (indexPath.section == 1) {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.textLabel.text = @"启用规则";
        UISwitch *sw = [UISwitch new];
        sw.on = self.isEnabled;
        [sw addTarget:self action:@selector(masterSwitchToggled:) forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = sw;
        return cell;
    } else if (indexPath.section == 2) {
        if (indexPath.row == 0) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"后台多久后清理";
            cell.detailTextLabel.text = (self.currentMin == 0) ? @"立即" : [NSString stringWithFormat:@"%ld 分钟", (long)self.currentMin];
            if (!self.isEnabled) {
                cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
                cell.accessoryType = UITableViewCellAccessoryNone;
                cell.selectionStyle = UITableViewCellSelectionStyleNone;
            } else {
                cell.detailTextLabel.textColor = UIColor.systemBlueColor;
                cell.textLabel.textColor = UIColor.labelColor;
                cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
                cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            }
            return cell;
        } else if (indexPath.row == 1) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"每天上限";
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%ld 次", (long)self.currentMax];
            if (!self.isEnabled) {
                cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
                cell.textLabel.textColor = UIColor.secondaryLabelColor;
                cell.accessoryType = UITableViewCellAccessoryNone;
                cell.selectionStyle = UITableViewCellSelectionStyleNone;
            } else {
                cell.detailTextLabel.textColor = UIColor.systemBlueColor;
                cell.textLabel.textColor = UIColor.labelColor;
                cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
                cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            }
            return cell;
        } else {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.textLabel.text = @"禁止系统冻结";
            cell.textLabel.textColor = self.isEnabled ? UIColor.labelColor : UIColor.secondaryLabelColor;
            UISwitch *sw = [UISwitch new];
            sw.on = self.currentNoFreeze;
            sw.enabled = self.isEnabled;
            [sw setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                forAxis:UILayoutConstraintAxisHorizontal];
            [sw setContentHuggingPriority:UILayoutPriorityRequired
                                  forAxis:UILayoutConstraintAxisHorizontal];
            [sw addTarget:self action:@selector(noFreezeSwitchToggled:) forControlEvents:UIControlEventValueChanged];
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
            [self promptEditMin];
        } else if (indexPath.row == 1) {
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

- (void)noFreezeSwitchToggled:(UISwitch *)sender {
    self.currentNoFreeze = sender.isOn;
}

- (void)promptEditMin {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置清理时长"
                                                                   message:@"请输入 0 到 720 之间的分钟数（0 表示立即清理）"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = @"分钟 (0 - 720)";
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentMin];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < kBgKillMinMin || val > kBgKillMaxMin) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"后台判定时长必须在 %ld 到 %ld 分钟之间", (long)kBgKillMinMin, (long)kBgKillMaxMin]
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }
        weakSelf.currentMin = val;
        [weakSelf.tableView reloadData];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptEditMax {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"设置每天上限"
                                                                   message:@"请输入 1 到 30 之间的次数"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.keyboardType = UIKeyboardTypeNumberPad;
        textField.placeholder = @"次数 (1 - 30)";
        textField.text = [NSString stringWithFormat:@"%ld", (long)self.currentMax];
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *txt = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSScanner *scanner = [NSScanner scannerWithString:txt];
        NSInteger val = 0;
        BOOL validNum = [scanner scanInteger:&val] && [scanner isAtEnd];
        if (txt.length == 0 || !validNum || val < kBgKillMinMax || val > kBgKillMaxMax) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"数值超出范围"
                                                                         message:[NSString stringWithFormat:@"每天上限必须在 %ld 到 %ld 次之间", (long)kBgKillMinMax, (long)kBgKillMaxMax]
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
                                                                   message:[NSString stringWithFormat:@"确定要移除对「%@」的后台定时清理规则吗？", dName]
                                                            preferredStyle:UIAlertControllerStyleActionSheet];

    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"移除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;

        NSError *error = nil;
        BOOL ok = YES;
        if ([strongSelf.delegate respondsToSelector:@selector(bgKillRuleEditViewControllerDidDelete:error:)]) {
            ok = [strongSelf.delegate bgKillRuleEditViewControllerDidDelete:strongSelf.rule error:&error];
        }
        if (!ok) {
            NSString *errMsg = error ? error.localizedDescription : @"未知错误";
            UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"删除配置失败"
                                                                             message:[NSString stringWithFormat:@"写入 bgkill.txt 失败：%@", errMsg]
                                                                      preferredStyle:UIAlertControllerStyleAlert];
            [errAlert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:errAlert animated:YES completion:nil];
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




@implementation JPBgKillViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"后台定时清理";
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

    // 0. Dead banner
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

    // Version warning banner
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

    // Section 1: Master switch card
    self.masterSwitchCard = [self createMasterSwitchCard];
    [self.contentStackView addArrangedSubview:self.masterSwitchCard];

    self.killFrozenCard = [self createKillFrozenCard];
    [self.contentStackView addArrangedSubview:self.killFrozenCard];

    // Note
    UILabel *note = [UILabel new];
    note.translatesAutoresizingMaskIntoConstraints = NO;
    note.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    note.textColor = UIColor.secondaryLabelColor;
    note.numberOfLines = 0;
    note.text = @"在后台连续待满设定时间就直接结束 App，不看内存，不拉起。正在播放、通话或下载的 App 也会被结束。";
    [self.contentStackView addArrangedSubview:note];

    // Section 2: Rules Section
    self.rulesSectionHeaderLabel = [self createSectionHeader:@"清理规则"];
    self.rulesStackView = [UIStackView new];
    self.rulesStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.rulesStackView.axis = UILayoutConstraintAxisVertical;
    self.rulesStackView.spacing = 12;

    [self.contentStackView addArrangedSubview:self.rulesSectionHeaderLabel];
    [self.contentStackView addArrangedSubview:self.rulesStackView];

    // Add Rule Card
    self.addRuleCard = [self createAddRuleCard];
    [self.contentStackView addArrangedSubview:self.addRuleCard];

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

- (UIView *)createMasterSwitchCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"timer.circle.fill"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemBlueColor;

    UILabel *title = [UILabel new];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    title.textColor = UIColor.labelColor;
    [title setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                           forAxis:UILayoutConstraintAxisHorizontal];
    title.text = @"启用后台定时清理";

    UILabel *sub = [UILabel new];
    sub.translatesAutoresizingMaskIntoConstraints = NO;
    sub.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    sub.textColor = UIColor.secondaryLabelColor;
    [sub setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                         forAxis:UILayoutConstraintAxisHorizontal];
    sub.text = @"关闭后功能停止，规则保留";

    self.masterSwitch = [UISwitch new];
    self.masterSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    [self.masterSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                       forAxis:UILayoutConstraintAxisHorizontal];
    [self.masterSwitch setContentHuggingPriority:UILayoutPriorityRequired
                                         forAxis:UILayoutConstraintAxisHorizontal];
    self.masterSwitch.on = self.config ? self.config.isGlobalEnabled : YES;
    [self.masterSwitch addTarget:self action:@selector(masterSwitchToggled:) forControlEvents:UIControlEventValueChanged];

    [card addSubview:icon];
    [card addSubview:title];
    [card addSubview:sub];
    [card addSubview:self.masterSwitch];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:16],
        [icon.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:28],
        [icon.heightAnchor constraintEqualToConstant:28],

        [title.topAnchor constraintEqualToAnchor:card.topAnchor constant:14],
        [title.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:12],
        [title.trailingAnchor constraintLessThanOrEqualToAnchor:self.masterSwitch.leadingAnchor constant:-12],

        [sub.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:2],
        [sub.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:12],
        [sub.trailingAnchor constraintLessThanOrEqualToAnchor:self.masterSwitch.leadingAnchor constant:-12],
        [sub.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-14],

        [self.masterSwitch.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-16],
        [self.masterSwitch.centerYAnchor constraintEqualToAnchor:card.centerYAnchor]
    ]];

    return card;
}

- (UIView *)createKillFrozenCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"snowflake"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemTealColor;
    icon.contentMode = UIViewContentModeScaleAspectFit;

    UILabel *title = [UILabel new];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    title.textColor = UIColor.labelColor;
    [title setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                           forAxis:UILayoutConstraintAxisHorizontal];
    title.text = @"清理已冻结进程";

    UILabel *sub = [UILabel new];
    sub.translatesAutoresizingMaskIntoConstraints = NO;
    sub.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    sub.textColor = UIColor.secondaryLabelColor;
    sub.numberOfLines = 0;
    [sub setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
                                         forAxis:UILayoutConstraintAxisHorizontal];
    [sub setContentCompressionResistancePriority:UILayoutPriorityRequired
                                         forAxis:UILayoutConstraintAxisVertical];
    sub.text = @"关闭（默认）时跳过 75 档冷冻室闲置进程，避免浪费系统冻结开销";

    self.killFrozenSwitch = [UISwitch new];
    self.killFrozenSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    [self.killFrozenSwitch setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                           forAxis:UILayoutConstraintAxisHorizontal];
    [self.killFrozenSwitch setContentHuggingPriority:UILayoutPriorityRequired
                                             forAxis:UILayoutConstraintAxisHorizontal];
    self.killFrozenSwitch.on = self.config ? self.config.killFrozen : NO;
    [self.killFrozenSwitch addTarget:self action:@selector(killFrozenSwitchToggled:) forControlEvents:UIControlEventValueChanged];

    [card addSubview:icon];
    [card addSubview:title];
    [card addSubview:sub];
    [card addSubview:self.killFrozenSwitch];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:16],
        [icon.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:28],
        [icon.heightAnchor constraintEqualToConstant:28],

        [title.topAnchor constraintEqualToAnchor:card.topAnchor constant:14],
        [title.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:12],
        [title.trailingAnchor constraintLessThanOrEqualToAnchor:self.killFrozenSwitch.leadingAnchor constant:-12],

        [sub.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:2],
        [sub.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:12],
        [sub.trailingAnchor constraintEqualToAnchor:self.killFrozenSwitch.leadingAnchor constant:-12],
        [sub.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-14],

        [self.killFrozenSwitch.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-16],
        [self.killFrozenSwitch.centerYAnchor constraintEqualToAnchor:card.centerYAnchor]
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
    title.text = @"添加清理规则";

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

    UILabel *msgLabel = [UILabel new];
    msgLabel.translatesAutoresizingMaskIntoConstraints = NO;
    msgLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightMedium];
    msgLabel.textColor = UIColor.labelColor;
    msgLabel.text = @"配置已保存，实时生效中";

    [self.saveNoticeToast addSubview:icon];
    [self.saveNoticeToast addSubview:msgLabel];

    [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:self.saveNoticeToast.leadingAnchor constant:14],
        [icon.centerYAnchor constraintEqualToAnchor:self.saveNoticeToast.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:20],
        [icon.heightAnchor constraintEqualToConstant:20],

        [msgLabel.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:8],
        [msgLabel.trailingAnchor constraintEqualToAnchor:self.saveNoticeToast.trailingAnchor constant:-16],
        [msgLabel.centerYAnchor constraintEqualToAnchor:self.saveNoticeToast.centerYAnchor]
    ]];

    [self.view addSubview:self.saveNoticeToast];

    [NSLayoutConstraint activateConstraints:@[
        [self.saveNoticeToast.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.saveNoticeToast.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:12],
        [self.saveNoticeToast.heightAnchor constraintEqualToConstant:36]
    ]];
}

- (void)showSaveNoticeToast {
    [self.saveNoticeTimer invalidate];
    [UIView animateWithDuration:0.2 animations:^{
        self.saveNoticeToast.alpha = 1.0;
    }];
    __weak typeof(self) weakSelf = self;
    self.saveNoticeTimer = [NSTimer scheduledTimerWithTimeInterval:2.0 repeats:NO block:^(NSTimer * _Nonnull timer) {
        [UIView animateWithDuration:0.3 animations:^{
            weakSelf.saveNoticeToast.alpha = 0.0;
        }];
    }];
}

#pragma mark - Config & Cards

- (void)loadConfig {
    self.config = [JPBgKillConfig loadFromPath:kBgKillConfig];
    self.masterSwitch.on = self.config ? self.config.isGlobalEnabled : NO;
    self.killFrozenSwitch.on = self.config ? self.config.killFrozen : NO;
    if (self.installedApps.count == 0) {
        self.installedApps = [JPInstalledApp scanInstalledApps];
    }
}

- (void)updateMasterSwitchUIAnimated:(BOOL)animated {
    BOOL on = self.config ? self.config.isGlobalEnabled : NO;
    BOOL hasConfig = (self.config != nil);
    void (^updates)(void) = ^{
        CGFloat alpha = (on && hasConfig) ? 1.0 : 0.5;
        self.killFrozenCard.alpha = alpha;
        self.killFrozenCard.userInteractionEnabled = (on && hasConfig);
        self.killFrozenSwitch.enabled = (on && hasConfig);
        self.rulesStackView.alpha = hasConfig ? alpha : 1.0;
        self.rulesStackView.userInteractionEnabled = (on && hasConfig);
        self.addRuleCard.alpha = (on && hasConfig) ? 1.0 : 0.5;
        self.addRuleCard.userInteractionEnabled = (on && hasConfig);
        self.masterSwitch.enabled = hasConfig;
    };
    if (animated) {
        [UIView animateWithDuration:0.25 animations:updates];
    } else {
        updates();
    }
}

- (void)rebuildRulesCards {
    [self.config updateDuplicateRules];

    for (UIView *v in self.rulesStackView.arrangedSubviews) {
        [self.rulesStackView removeArrangedSubview:v];
        [v removeFromSuperview];
    }

    if (!self.config) {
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
        badge.text = @"配置文件读取失败 (bgkill.txt)";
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

        [self.rulesStackView addArrangedSubview:errCard];
        self.rulesSectionHeaderLabel.text = @"清理规则 (读取失败)";
        [self updateMasterSwitchUIAnimated:NO];
        return;
    }

    NSUInteger visibleCardsCount = 0;
    for (JPBgKillLine *line in self.config.lines) {
        if (!line.isCommentOrEmpty && !line.isGlobalLine && !line.isBandGateLine && !line.isKillFrozenLine) {
            visibleCardsCount++;
        }
    }

    if (visibleCardsCount == 0) {
        UIView *emptyCard = [UIView new];
        emptyCard.translatesAutoresizingMaskIntoConstraints = NO;
        emptyCard.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
        emptyCard.layer.cornerRadius = 14;
        emptyCard.layer.cornerCurve = kCACornerCurveContinuous;
        emptyCard.clipsToBounds = YES;

        UILabel *emptyLabel = [UILabel new];
        emptyLabel.translatesAutoresizingMaskIntoConstraints = NO;
        emptyLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
        emptyLabel.textColor = UIColor.secondaryLabelColor;
        emptyLabel.text = @"暂无后台定时清理规则，点击下方「添加清理规则」进行配置";
        emptyLabel.textAlignment = NSTextAlignmentCenter;
        [emptyCard addSubview:emptyLabel];

        [NSLayoutConstraint activateConstraints:@[
            [emptyLabel.centerXAnchor constraintEqualToAnchor:emptyCard.centerXAnchor],
            [emptyLabel.centerYAnchor constraintEqualToAnchor:emptyCard.centerYAnchor],
            [emptyCard.heightAnchor constraintEqualToConstant:64]
        ]];
        [self.rulesStackView addArrangedSubview:emptyCard];
    } else {
        JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
        for (JPBgKillLine *line in self.config.lines) {
            if (!line.isUnknownOrComment && line.rule) {
                JPBgKillAppState *ast = st.bgkillAppStates[line.rule.bid];
                JPBgKillRuleCardView *card = [[JPBgKillRuleCardView alloc] initWithRule:line.rule
                                                                               delegate:self
                                                                          installedApps:self.installedApps
                                                                               appState:ast];
                [self.rulesStackView addArrangedSubview:card];
            } else if (line.isUnknownOrComment && ![line isCommentOrEmpty]) {
                JPBgKillUnknownLineCardView *card = [[JPBgKillUnknownLineCardView alloc] initWithLine:line delegate:self];
                [self.rulesStackView addArrangedSubview:card];
            }
        }
    }

    self.rulesSectionHeaderLabel.text = [NSString stringWithFormat:@"清理规则 (%lu)", (unsigned long)self.config.rules.count];
    [self updateMasterSwitchUIAnimated:NO];
}

- (void)refreshStatus {
    if (!self.config) {
        [self loadConfig];
        if (self.config) {
            [self rebuildRulesCards];
        }
    }

    JPDaemonState dState = [JPDaemonManager daemonStateWithLastSpawnTime:self.lastSpawnTime];
    BOOL running = (dState == JPDaemonStateRunning);
    self.deadBanner.hidden = (dState != JPDaemonStateDead);

    JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
    NSString *appVersion = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"0.8.0";
    NSString *appCommit = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"JPGitCommit"] ?: @"";
    BOOL isOutdated = running && (!st.bgkillSupport || JPCheckVersionOrCommitMismatch(st, appVersion, appCommit));
    self.versionWarningBanner.hidden = !isOutdated;

    self.bgkillSupport = running && st.bgkillSupport;

    for (UIView *v in self.rulesStackView.arrangedSubviews) {
        if ([v isKindOfClass:[JPBgKillRuleCardView class]]) {
            JPBgKillRuleCardView *card = (JPBgKillRuleCardView *)v;
            [card updateStatusWithAppState:st.bgkillAppStates[card.rule.bid]];
        }
    }
}

- (NSUInteger)configUnknownLineCount {
    NSUInteger count = 0;
    for (JPBgKillLine *l in self.config.lines) {
        if (l.isUnknownOrComment && !l.isCommentOrEmpty) count++;
    }
    return count;
}

- (void)masterSwitchToggled:(UISwitch *)sender {
    if (!self.config) {
        sender.on = NO;
        return;
    }
    NSUInteger unknownBefore = [self configUnknownLineCount];
    self.config.isGlobalEnabled = sender.isOn;
    NSError *error = nil;
    if (![self.config saveToPath:kBgKillConfig error:&error]) {
        sender.on = !sender.isOn;
        self.config.isGlobalEnabled = sender.isOn;
        UIAlertController *err = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                     message:[NSString stringWithFormat:@"无法写入配置文件：%@", error.localizedDescription]
                                                              preferredStyle:UIAlertControllerStyleAlert];
        [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:err animated:YES completion:nil];
        return;
    }
    if ([self configUnknownLineCount] != unknownBefore) {
        [self rebuildRulesCards];
    }
    [self showSaveNoticeToast];
    [self updateMasterSwitchUIAnimated:YES];
}

- (void)killFrozenSwitchToggled:(UISwitch *)sender {
    if (!self.config) {
        sender.on = NO;
        return;
    }
    NSUInteger unknownBefore = [self configUnknownLineCount];
    self.config.killFrozen = sender.isOn;
    NSError *error = nil;
    if (![self.config saveToPath:kBgKillConfig error:&error]) {
        sender.on = !sender.isOn;
        self.config.killFrozen = sender.isOn;
        UIAlertController *err = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                     message:[NSString stringWithFormat:@"无法写入配置文件：%@", error ? error.localizedDescription : @"配置无效或不可写"]
                                                              preferredStyle:UIAlertControllerStyleAlert];
        [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:err animated:YES completion:nil];
        return;
    }
    if ([self configUnknownLineCount] != unknownBefore) {
        [self rebuildRulesCards];
    }
    [self showSaveNoticeToast];
}

- (void)showAddRuleSheet {
    if (!self.config) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"配置读取失败"
                                                                       message:@"配置文件读取失败或损坏，无法添加规则。请修复后重新进入本页面。"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    if (!self.bgkillSupport) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"守护进程版本过旧"
                                                                       message:@"当前守护进程不支持后台定时清理，请先重启守护进程"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    if (self.config.rules.count >= kBgKillMaxRules) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"规则已达上限"
                                                                       message:[NSString stringWithFormat:@"最多支持添加 %ld 条后台定时清理规则", (long)kBgKillMaxRules]
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    JPAppPickerViewController *picker = [JPAppPickerViewController new];
    picker.userAppsOnly = YES;
    picker.isBgKillPicker = YES;
    picker.allApps = self.installedApps;
    __weak typeof(self) weakSelf = self;
    picker.isAppExistingBlock = ^BOOL(JPInstalledApp *app) {
        return [weakSelf.config ruleForBundleId:app.bundleId] != nil;
    };
    picker.onSelectBgKillBid = ^(NSString *bid, NSString *dispName) {
        JPBgKillRule *rule = [weakSelf.config ruleForBundleId:bid];
        BOOL isNew = NO;
        if (!rule) {
            isNew = YES;
            rule = [JPBgKillRule new];
            rule.bid = bid;
            rule.displayName = dispName;
            rule.enabled = NO;
            rule.min = kBgKillDefaultMin;
            rule.max = kBgKillDefaultMax;
        }
        [weakSelf openEditRuleController:rule isNew:isNew];
    };

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:picker];
    [self presentViewController:nav animated:YES completion:nil];
}

- (void)openEditRuleController:(JPBgKillRule *)rule isNew:(BOOL)isNew {
    JPBgKillRuleEditViewController *editVC = [JPBgKillRuleEditViewController new];
    editVC.rule = rule;
    editVC.isNewRule = isNew;
    editVC.installedApps = self.installedApps;
    editVC.delegate = self;

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:editVC];
    [self presentViewController:nav animated:YES completion:nil];
}

- (BOOL)bgKillRuleEditViewControllerDidSave:(JPBgKillRule *)rule error:(NSError **)error {
    if (!self.config) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"配置读取失败，禁止写入原文件"}];
        }
        return NO;
    }
    [self.config setRule:rule forBundleId:rule.bid];
    BOOL ok = [self.config saveToPath:kBgKillConfig error:error];
    if (ok) {
        [self rebuildRulesCards];
        [self showSaveNoticeToast];
    }
    return ok;
}

- (BOOL)bgKillRuleEditViewControllerDidDelete:(JPBgKillRule *)rule error:(NSError **)error {
    if (!self.config) {
        if (error) {
            *error = [NSError errorWithDomain:@"JetPilot"
                                         code:1001
                                     userInfo:@{NSLocalizedDescriptionKey: @"配置读取失败，禁止写入原文件"}];
        }
        return NO;
    }
    JPBgKillLine *line = [self.config lineForRule:rule];
    if (line) {
        [self.config removeLine:line];
    }
    BOOL ok = [self.config saveToPath:kBgKillConfig error:error];
    if (ok) {
        [self rebuildRulesCards];
        [self showSaveNoticeToast];
    }
    return ok;
}

- (void)bgKillRuleCardViewDidToggle:(JPBgKillRuleCardView *)card enabled:(BOOL)enabled {
    if (!self.config) {
        card.rule.enabled = !enabled;
        [card updateStatus];
        return;
    }
    NSUInteger unknownBefore = [self configUnknownLineCount];
    NSError *error = nil;
    if (![self.config saveToPath:kBgKillConfig error:&error]) {
        card.rule.enabled = !enabled;
        [card updateStatus];
        UIAlertController *err = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                     message:[NSString stringWithFormat:@"无法写入配置文件：%@", error ? error.localizedDescription : @"配置无效或不可写"]
                                                              preferredStyle:UIAlertControllerStyleAlert];
        [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:err animated:YES completion:nil];
        return;
    }
    if ([self configUnknownLineCount] != unknownBefore) {
        [self rebuildRulesCards];
    }
    [self showSaveNoticeToast];
}

- (void)bgKillRuleCardViewDidTap:(JPBgKillRuleCardView *)card {
    [self openEditRuleController:card.rule isNew:NO];
}

- (void)bgKillUnknownLineCardViewDidRequestDelete:(JPBgKillLine *)line {
    if (!self.config) return;
    [self.config removeLine:line];
    NSError *error = nil;
    if (![self.config saveToPath:kBgKillConfig error:&error]) {
        UIAlertController *err = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                     message:[NSString stringWithFormat:@"无法写入配置文件：%@", error ? error.localizedDescription : @"配置无效或不可写"]
                                                              preferredStyle:UIAlertControllerStyleAlert];
        [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:err animated:YES completion:nil];
        return;
    }
    [self rebuildRulesCards];
    [self showSaveNoticeToast];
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

@end



