#import "JPSharedViews.h"
#include <errno.h>

#pragma mark - Views: Expanded Hit-Area Button

@implementation JPExpandHitButton

+ (instancetype)systemButtonWithMinHitSize:(CGSize)minSize {
    JPExpandHitButton *btn = [self buttonWithType:UIButtonTypeSystem];
    btn.jpMinHitSize = minSize;
    return btn;
}

+ (instancetype)systemButton44 {
    return [self systemButtonWithMinHitSize:CGSizeMake(44.0, 44.0)];
}

- (CGRect)jpExpandedHitBounds {
    CGRect bounds = self.bounds;
    CGFloat minW = (self.jpMinHitSize.width > 0.0) ? self.jpMinHitSize.width : 44.0;
    CGFloat minH = (self.jpMinHitSize.height > 0.0) ? self.jpMinHitSize.height : 44.0;
    CGFloat dx = MAX(minW - bounds.size.width, 0.0);
    CGFloat dy = MAX(minH - bounds.size.height, 0.0);
    return CGRectInset(bounds, -0.5 * dx, -0.5 * dy);
}

- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    (void)event;
    if (self.hidden || !self.userInteractionEnabled || self.alpha < 0.01) {
        return NO;
    }
    return CGRectContainsPoint([self jpExpandedHitBounds], point);
}

@end

#pragma mark - Views: Status Card


@implementation JPStatusCardView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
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

    self.statusDot = [UIView new];
    self.statusDot.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusDot.layer.cornerRadius = 5;
    self.statusDot.layer.masksToBounds = YES;
    self.statusDot.backgroundColor = UIColor.systemGray3Color;

    self.statusTitleLabel = [UILabel new];
    self.statusTitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusTitleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.statusTitleLabel.textColor = UIColor.labelColor;
    self.statusTitleLabel.text = @"守护进程已停止";

    self.updatedLabel = [UILabel new];
    self.updatedLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.updatedLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.updatedLabel.textColor = UIColor.secondaryLabelColor;
    self.updatedLabel.textAlignment = NSTextAlignmentRight;
    self.updatedLabel.text = @"未运行";

    UIView *topRow = [UIView new];
    topRow.translatesAutoresizingMaskIntoConstraints = NO;
    [topRow addSubview:self.statusDot];
    [topRow addSubview:self.statusTitleLabel];
    [topRow addSubview:self.updatedLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.statusDot.leadingAnchor constraintEqualToAnchor:topRow.leadingAnchor],
        [self.statusDot.centerYAnchor constraintEqualToAnchor:topRow.centerYAnchor],
        [self.statusDot.widthAnchor constraintEqualToConstant:10],
        [self.statusDot.heightAnchor constraintEqualToConstant:10],

        [self.statusTitleLabel.leadingAnchor constraintEqualToAnchor:self.statusDot.trailingAnchor constant:8],
        [self.statusTitleLabel.centerYAnchor constraintEqualToAnchor:topRow.centerYAnchor],

        [self.updatedLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.statusTitleLabel.trailingAnchor constant:8],
        [self.updatedLabel.trailingAnchor constraintEqualToAnchor:topRow.trailingAnchor],
        [self.updatedLabel.centerYAnchor constraintEqualToAnchor:topRow.centerYAnchor],
        [topRow.heightAnchor constraintEqualToConstant:24]
    ]];

    UIView *div1 = [UIView new];
    div1.translatesAutoresizingMaskIntoConstraints = NO;
    div1.backgroundColor = UIColor.separatorColor;

    UILabel *pLabel = nil;
    UIView *col1 = [self createColumnWithTitle:@"保护中进程" numberLabel:&pLabel tintColor:UIColor.systemGreenColor hasChevron:YES];
    self.protectedCountLabel = pLabel;
    self.protectedColumn = col1;

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(protectedColumnTapped)];
    [col1 addGestureRecognizer:tap];
    col1.userInteractionEnabled = YES;
    col1.isAccessibilityElement = YES;
    col1.accessibilityTraits = UIAccessibilityTraitButton;
    col1.accessibilityLabel = @"保护中进程";
    col1.accessibilityHint = @"点击查看受保护的 App 名单";

    UILabel *dLabel = nil;
    UIView *col2 = [self createColumnWithTitle:@"降级中进程" numberLabel:&dLabel tintColor:UIColor.systemOrangeColor hasChevron:NO];
    self.demotedCountLabel = dLabel;

    UILabel *rLabel = nil;
    UIView *col3 = [self createColumnWithTitle:@"累计生效" numberLabel:&rLabel tintColor:UIColor.systemBlueColor hasChevron:NO];
    self.reassertCountLabel = rLabel;

    UIStackView *metricsStack = [[UIStackView alloc] initWithArrangedSubviews:@[col1, col2, col3]];
    metricsStack.translatesAutoresizingMaskIntoConstraints = NO;
    metricsStack.axis = UILayoutConstraintAxisHorizontal;
    metricsStack.distribution = UIStackViewDistributionFillEqually;
    metricsStack.alignment = UIStackViewAlignmentCenter;

    self.errorContainerView = [UIView new];
    self.errorContainerView.translatesAutoresizingMaskIntoConstraints = NO;
    self.errorContainerView.backgroundColor = [UIColor.systemRedColor colorWithAlphaComponent:0.08];
    self.errorContainerView.layer.cornerRadius = 8;
    self.errorContainerView.clipsToBounds = YES;
    self.errorContainerView.hidden = YES;

    self.failureCountLabel = [UILabel new];
    self.failureCountLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.failureCountLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold];
    self.failureCountLabel.textColor = UIColor.systemRedColor;

    self.failureDetailLabel = [UILabel new];
    self.failureDetailLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.failureDetailLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.failureDetailLabel.textColor = UIColor.systemRedColor;
    self.failureDetailLabel.numberOfLines = 0;

    UIStackView *errorStack = [[UIStackView alloc] initWithArrangedSubviews:@[self.failureCountLabel, self.failureDetailLabel]];
    errorStack.translatesAutoresizingMaskIntoConstraints = NO;
    errorStack.axis = UILayoutConstraintAxisVertical;
    errorStack.spacing = 3;

    [self.errorContainerView addSubview:errorStack];
    [NSLayoutConstraint activateConstraints:@[
        [errorStack.topAnchor constraintEqualToAnchor:self.errorContainerView.topAnchor constant:8],
        [errorStack.bottomAnchor constraintEqualToAnchor:self.errorContainerView.bottomAnchor constant:-8],
        [errorStack.leadingAnchor constraintEqualToAnchor:self.errorContainerView.leadingAnchor constant:12],
        [errorStack.trailingAnchor constraintEqualToAnchor:self.errorContainerView.trailingAnchor constant:-12]
    ]];

    self.metricsAndErrorStack = [[UIStackView alloc] initWithArrangedSubviews:@[metricsStack, self.errorContainerView]];
    self.metricsAndErrorStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.metricsAndErrorStack.axis = UILayoutConstraintAxisVertical;
    self.metricsAndErrorStack.spacing = 0;

    UIView *div2 = [UIView new];
    div2.translatesAutoresizingMaskIntoConstraints = NO;
    div2.backgroundColor = UIColor.separatorColor;

    self.killedStatsEntryButton = [JPExpandHitButton systemButton44];
    self.killedStatsEntryButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.killedStatsEntryButton setTitle:@"被杀统计读取中…" forState:UIControlStateNormal];
    [self.killedStatsEntryButton setTitleColor:UIColor.secondaryLabelColor forState:UIControlStateNormal];
    self.killedStatsEntryButton.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    self.killedStatsEntryButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentCenter;
    [self.killedStatsEntryButton addTarget:self action:@selector(killedStatsEntryTapped) forControlEvents:UIControlEventTouchUpInside];

    UIView *div3 = [UIView new];
    div3.translatesAutoresizingMaskIntoConstraints = NO;
    div3.backgroundColor = UIColor.separatorColor;

    self.actionButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.actionButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.actionButton.titleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.actionButton.layer.cornerRadius = 12;
    self.actionButton.layer.cornerCurve = kCACornerCurveContinuous;
    self.actionButton.clipsToBounds = YES;
    [self.actionButton addTarget:self action:@selector(actionButtonTapped) forControlEvents:UIControlEventTouchUpInside];

    [self addSubview:topRow];
    [self addSubview:div1];
    [self addSubview:self.metricsAndErrorStack];
    [self addSubview:div2];
    [self addSubview:self.killedStatsEntryButton];
    [self addSubview:div3];
    [self addSubview:self.actionButton];

    [NSLayoutConstraint activateConstraints:@[
        [topRow.topAnchor constraintEqualToAnchor:self.topAnchor constant:16],
        [topRow.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [topRow.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],

        [div1.topAnchor constraintEqualToAnchor:topRow.bottomAnchor constant:12],
        [div1.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [div1.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [div1.heightAnchor constraintEqualToConstant:0.5],

        [self.metricsAndErrorStack.topAnchor constraintEqualToAnchor:div1.bottomAnchor constant:12],
        [self.metricsAndErrorStack.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [self.metricsAndErrorStack.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],

        [div2.topAnchor constraintEqualToAnchor:self.metricsAndErrorStack.bottomAnchor constant:12],
        [div2.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [div2.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [div2.heightAnchor constraintEqualToConstant:0.5],

        [self.killedStatsEntryButton.topAnchor constraintEqualToAnchor:div2.bottomAnchor constant:0],
        [self.killedStatsEntryButton.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [self.killedStatsEntryButton.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [self.killedStatsEntryButton.heightAnchor constraintEqualToConstant:44],

        [div3.topAnchor constraintEqualToAnchor:self.killedStatsEntryButton.bottomAnchor constant:0],
        [div3.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [div3.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [div3.heightAnchor constraintEqualToConstant:0.5],

        [self.actionButton.topAnchor constraintEqualToAnchor:div3.bottomAnchor constant:12],
        [self.actionButton.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [self.actionButton.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [self.actionButton.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-16],
        [self.actionButton.heightAnchor constraintEqualToConstant:48]
    ]];
}

- (UIView *)createColumnWithTitle:(NSString *)title numberLabel:(UILabel **)labelOut tintColor:(UIColor *)tint hasChevron:(BOOL)hasChevron {
    UIView *box = [UIView new];
    box.translatesAutoresizingMaskIntoConstraints = NO;

    UILabel *num = [UILabel new];
    num.translatesAutoresizingMaskIntoConstraints = NO;
    num.font = [UIFont systemFontOfSize:24 weight:UIFontWeightBold];
    num.textColor = tint;
    num.textAlignment = NSTextAlignmentCenter;
    num.text = @"0";

    UILabel *txt = [UILabel new];
    txt.translatesAutoresizingMaskIntoConstraints = NO;
    txt.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    txt.textColor = UIColor.secondaryLabelColor;
    txt.textAlignment = NSTextAlignmentCenter;
    txt.text = title;

    [box addSubview:num];

    [NSLayoutConstraint activateConstraints:@[
        [num.topAnchor constraintEqualToAnchor:box.topAnchor],
        [num.leadingAnchor constraintEqualToAnchor:box.leadingAnchor],
        [num.trailingAnchor constraintEqualToAnchor:box.trailingAnchor],
    ]];

    if (hasChevron) {
        UIImageView *chev = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"chevron.right"]];
        chev.translatesAutoresizingMaskIntoConstraints = NO;
        chev.tintColor = UIColor.tertiaryLabelColor;
        chev.contentMode = UIViewContentModeScaleAspectFit;

        UIStackView *titleStack = [[UIStackView alloc] initWithArrangedSubviews:@[txt, chev]];
        titleStack.translatesAutoresizingMaskIntoConstraints = NO;
        titleStack.axis = UILayoutConstraintAxisHorizontal;
        titleStack.alignment = UIStackViewAlignmentCenter;
        titleStack.spacing = 2;
        titleStack.userInteractionEnabled = NO;

        [box addSubview:titleStack];

        [NSLayoutConstraint activateConstraints:@[
            [chev.widthAnchor constraintEqualToConstant:7],
            [chev.heightAnchor constraintEqualToConstant:10],

            [titleStack.topAnchor constraintEqualToAnchor:num.bottomAnchor constant:4],
            [titleStack.centerXAnchor constraintEqualToAnchor:box.centerXAnchor],
            [titleStack.bottomAnchor constraintEqualToAnchor:box.bottomAnchor],
            [titleStack.leadingAnchor constraintGreaterThanOrEqualToAnchor:box.leadingAnchor],
            [titleStack.trailingAnchor constraintLessThanOrEqualToAnchor:box.trailingAnchor]
        ]];
    } else {
        [box addSubview:txt];

        [NSLayoutConstraint activateConstraints:@[
            [txt.topAnchor constraintEqualToAnchor:num.bottomAnchor constant:4],
            [txt.leadingAnchor constraintEqualToAnchor:box.leadingAnchor],
            [txt.trailingAnchor constraintEqualToAnchor:box.trailingAnchor],
            [txt.bottomAnchor constraintEqualToAnchor:box.bottomAnchor]
        ]];
    }

    if (labelOut) *labelOut = num;
    return box;
}

- (void)protectedColumnTapped {
    if (self.onTapProtected) {
        self.onTapProtected();
    }
}

- (void)actionButtonTapped {
    if (self.onActionToggle) {
        self.onActionToggle();
    }
}

- (void)killedStatsEntryTapped {
    if (self.onTapKilledStats) {
        self.onTapKilledStats();
    }
}

- (void)updateKilledCount:(NSInteger)totalKills available:(BOOL)available {
    if (!available) {
        [self.killedStatsEntryButton setTitle:@"被杀统计不可用" forState:UIControlStateNormal];
        [self.killedStatsEntryButton setTitleColor:UIColor.secondaryLabelColor forState:UIControlStateNormal];
        self.killedStatsEntryButton.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    } else if (totalKills == 0) {
        [self.killedStatsEntryButton setTitle:@"近 7 天无被杀 ›" forState:UIControlStateNormal];
        [self.killedStatsEntryButton setTitleColor:UIColor.secondaryLabelColor forState:UIControlStateNormal];
        self.killedStatsEntryButton.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    } else {
        [self.killedStatsEntryButton setTitle:[NSString stringWithFormat:@"近 7 天被杀 %ld 次 ›", (long)totalKills] forState:UIControlStateNormal];
        [self.killedStatsEntryButton setTitleColor:UIColor.systemRedColor forState:UIControlStateNormal];
        self.killedStatsEntryButton.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
    }
}

- (void)updateKilledCount:(NSInteger)totalKills {
    [self updateKilledCount:totalKills available:YES];
}

- (void)updateWithStatus:(JPStatusInfo *)status isRunning:(BOOL)isRunning {
    self.statusDot.backgroundColor = isRunning ? UIColor.systemGreenColor : UIColor.systemGray3Color;
    self.statusTitleLabel.text = isRunning ? @"守护进程运行中" : @"守护进程已停止";

    if (isRunning) {
        if (status.updated.length > 0) {
            self.updatedLabel.text = [NSString stringWithFormat:@"更新于 %@", status.updated];
        } else {
            self.updatedLabel.text = @"等待数据…";
        }
        [self.actionButton setTitle:@" 停止守护进程" forState:UIControlStateNormal];
        [self.actionButton setImage:[UIImage systemImageNamed:@"stop.fill"] forState:UIControlStateNormal];
        self.actionButton.backgroundColor = [UIColor.systemRedColor colorWithAlphaComponent:0.12];
        [self.actionButton setTitleColor:UIColor.systemRedColor forState:UIControlStateNormal];
        self.actionButton.tintColor = UIColor.systemRedColor;
    } else {
        self.updatedLabel.text = @"未运行";
        [self.actionButton setTitle:@" 启动守护进程" forState:UIControlStateNormal];
        [self.actionButton setImage:[UIImage systemImageNamed:@"play.fill"] forState:UIControlStateNormal];
        self.actionButton.backgroundColor = UIColor.systemBlueColor;
        [self.actionButton setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
        self.actionButton.tintColor = UIColor.whiteColor;
    }

    self.protectedCountLabel.text = [NSString stringWithFormat:@"%ld", (long)status.protectedPids];
    self.demotedCountLabel.text = [NSString stringWithFormat:@"%ld", (long)status.demotedPids];
    self.reassertCountLabel.text = [NSString stringWithFormat:@"%lu", status.reassertsTotal];

    BOOL showFailure = (isRunning && status.hasSetFailTotal && status.setFailTotal > 0);
    if (showFailure) {
        self.errorContainerView.hidden = NO;
        self.metricsAndErrorStack.spacing = 10;
        self.failureCountLabel.text = [NSString stringWithFormat:@"提权失败 ×%lu", status.setFailTotal];

        if (status.hasLastError) {
            // daemon 直接给的错误文本优先（v0.5.1+）；旧版只有错误号时用本地映射兜底
            NSString *errText = status.lastErrorText.length > 0 ? status.lastErrorText : ErrnoName(status.lastErrorErrno);
            NSString *errnoStr = errText ? [NSString stringWithFormat:@"errno %d (%@)", status.lastErrorErrno, errText]
                                         : [NSString stringWithFormat:@"errno %d", status.lastErrorErrno];
            NSString *timeStr = FormatShortTimestamp(status.lastErrorTime);
            self.failureDetailLabel.text = [NSString stringWithFormat:@"最近：pid %d → 目标 %d · %@ · %@",
                                            (int)status.lastErrorPid, status.lastErrorTarget, errnoStr, timeStr];
            self.failureDetailLabel.hidden = NO;
        } else {
            self.failureDetailLabel.text = @"";
            self.failureDetailLabel.hidden = YES;
        }
    } else {
        self.errorContainerView.hidden = YES;
        self.metricsAndErrorStack.spacing = 0;
    }
}

@end


#pragma mark - Views: Killed Stats Card


@implementation JPKilledStatsCardView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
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
    self.titleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.labelColor;
    self.titleLabel.text = @"被杀统计";

    self.subtitleLabel = [UILabel new];
    self.subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.subtitleLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.subtitleLabel.textColor = UIColor.secondaryLabelColor;
    self.subtitleLabel.textAlignment = NSTextAlignmentRight;
    self.subtitleLabel.text = @"最近 7 天 · 系统 Jetsam 日志";

    UIView *topRow = [UIView new];
    topRow.translatesAutoresizingMaskIntoConstraints = NO;
    [topRow addSubview:self.titleLabel];
    [topRow addSubview:self.subtitleLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:topRow.leadingAnchor],
        [self.titleLabel.centerYAnchor constraintEqualToAnchor:topRow.centerYAnchor],

        [self.subtitleLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.titleLabel.trailingAnchor constant:8],
        [self.subtitleLabel.trailingAnchor constraintEqualToAnchor:topRow.trailingAnchor],
        [self.subtitleLabel.centerYAnchor constraintEqualToAnchor:topRow.centerYAnchor],
        [topRow.heightAnchor constraintEqualToConstant:24]
    ]];

    self.div1 = [UIView new];
    self.div1.translatesAutoresizingMaskIntoConstraints = NO;
    self.div1.backgroundColor = UIColor.separatorColor;

    self.summaryLabel = [UILabel new];
    self.summaryLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.summaryLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightSemibold];
    self.summaryLabel.textColor = UIColor.secondaryLabelColor;
    self.summaryLabel.text = @"被杀统计读取中…";

    self.div2 = [UIView new];
    self.div2.translatesAutoresizingMaskIntoConstraints = NO;
    self.div2.backgroundColor = UIColor.separatorColor;
    self.div2.hidden = YES;

    [NSLayoutConstraint activateConstraints:@[
        [self.div2.heightAnchor constraintEqualToConstant:0.5]
    ]];

    self.rowsStackView = [UIStackView new];
    self.rowsStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.rowsStackView.axis = UILayoutConstraintAxisVertical;
    self.rowsStackView.spacing = 10;
    self.rowsStackView.hidden = YES;

    self.footnoteLabel = [UILabel new];
    self.footnoteLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.footnoteLabel.font = [UIFont systemFontOfSize:11 weight:UIFontWeightRegular];
    self.footnoteLabel.textColor = UIColor.tertiaryLabelColor;
    self.footnoteLabel.textAlignment = NSTextAlignmentCenter;
    self.footnoteLabel.hidden = YES;

    self.bodyStackView = [[UIStackView alloc] initWithArrangedSubviews:@[self.summaryLabel, self.div2, self.rowsStackView, self.footnoteLabel]];
    self.bodyStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.bodyStackView.axis = UILayoutConstraintAxisVertical;
    self.bodyStackView.spacing = 10;

    [self addSubview:topRow];
    [self addSubview:self.div1];
    [self addSubview:self.bodyStackView];

    [NSLayoutConstraint activateConstraints:@[
        [topRow.topAnchor constraintEqualToAnchor:self.topAnchor constant:16],
        [topRow.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [topRow.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],

        [self.div1.topAnchor constraintEqualToAnchor:topRow.bottomAnchor constant:12],
        [self.div1.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [self.div1.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [self.div1.heightAnchor constraintEqualToConstant:0.5],

        [self.bodyStackView.topAnchor constraintEqualToAnchor:self.div1.bottomAnchor constant:12],
        [self.bodyStackView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16],
        [self.bodyStackView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
        [self.bodyStackView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-16]
    ]];
}

- (UIView *)createRowViewForSummary:(JPJetsamDaySummary *)summary {
    UIView *row = [UIView new];
    row.translatesAutoresizingMaskIntoConstraints = NO;

    UILabel *line1 = [UILabel new];
    line1.translatesAutoresizingMaskIntoConstraints = NO;
    line1.font = [UIFont systemFontOfSize:14 weight:UIFontWeightMedium];
    line1.textColor = UIColor.labelColor;
    line1.text = [NSString stringWithFormat:@"%@　%@　×%ld", summary.dateFormatted, summary.displayName, (long)summary.killCount];

    UILabel *line2 = [UILabel new];
    line2.translatesAutoresizingMaskIntoConstraints = NO;
    line2.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    line2.textColor = UIColor.secondaryLabelColor;
    line2.numberOfLines = 1;
    line2.lineBreakMode = NSLineBreakByTruncatingTail;
    line2.text = [NSString stringWithFormat:@"主要原因：%@", summary.primaryReason];

    [row addSubview:line1];
    [row addSubview:line2];

    [NSLayoutConstraint activateConstraints:@[
        [line1.topAnchor constraintEqualToAnchor:row.topAnchor],
        [line1.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [line1.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],

        [line2.topAnchor constraintEqualToAnchor:line1.bottomAnchor constant:3],
        [line2.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [line2.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [line2.bottomAnchor constraintEqualToAnchor:row.bottomAnchor]
    ]];

    return row;
}

- (void)updateWithStats:(JPKilledStatsInfo *)stats {
    for (UIView *v in self.rowsStackView.arrangedSubviews) {
        [self.rowsStackView removeArrangedSubview:v];
        [v removeFromSuperview];
    }

    if (!stats.available) {
        self.summaryLabel.textColor = UIColor.secondaryLabelColor;
        self.summaryLabel.text = @"被杀统计不可用";
        self.div2.hidden = YES;
        self.rowsStackView.hidden = YES;
    } else if (stats.totalKills == 0) {
        self.summaryLabel.textColor = UIColor.systemGreenColor;
        self.summaryLabel.text = @"无被杀记录";
        self.div2.hidden = YES;
        self.rowsStackView.hidden = YES;
    } else {
        self.summaryLabel.textColor = UIColor.labelColor;
        self.summaryLabel.text = [NSString stringWithFormat:@"共被杀 %ld 次", (long)stats.totalKills];
        self.div2.hidden = NO;
        self.rowsStackView.hidden = NO;

        for (JPJetsamDaySummary *s in stats.daySummaries) {
            UIView *row = [self createRowViewForSummary:s];
            [self.rowsStackView addArrangedSubview:row];
        }
    }

    if (stats.skippedFilesCount > 0) {
        self.footnoteLabel.text = [NSString stringWithFormat:@"跳过 %ld 个无法解析的日志文件", (long)stats.skippedFilesCount];
        self.footnoteLabel.hidden = NO;
    } else {
        self.footnoteLabel.text = @"";
        self.footnoteLabel.hidden = YES;
    }
}

@end


#pragma mark - Views: Rule Card




@interface JPRuleCardView () <UIGestureRecognizerDelegate>
@end

@implementation JPRuleCardView

- (instancetype)initWithRule:(JPRule *)rule delegate:(id<JPRuleCardViewDelegate>)delegate {
    return [self initWithRule:rule delegate:delegate installedApps:nil];
}

- (instancetype)initWithRule:(JPRule *)rule delegate:(id<JPRuleCardViewDelegate>)delegate installedApps:(NSArray<JPInstalledApp *> *)installedApps {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _rule = rule;
        _delegate = delegate;
        _installedApps = [installedApps copy];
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

    self.iconImageView = [UIImageView new];
    self.iconImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconImageView.layer.cornerRadius = 8;
    self.iconImageView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconImageView.clipsToBounds = YES;
    self.iconImageView.contentMode = UIViewContentModeScaleAspectFit;
    self.iconImageView.tintColor = UIColor.systemBlueColor;
    [self addSubview:self.iconImageView];

    self.titleLabel = [UILabel new];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.labelColor;
    self.titleLabel.text = self.rule.displayName.length > 0 ? self.rule.displayName : self.rule.pathFragment;
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.titleLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.titleLabel];

    self.pathLabel = [UILabel new];
    self.pathLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.pathLabel.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
    self.pathLabel.textColor = UIColor.secondaryLabelColor;
    self.pathLabel.numberOfLines = 0;
    self.pathLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.pathLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self.pathLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];
    self.pathLabel.text = (self.rule.type == JPRuleTypeProtect && self.rule.mainOnly)
        ? [NSString stringWithFormat:@"%@ · 仅主进程", self.rule.pathFragment]
        : self.rule.pathFragment;
    [self addSubview:self.pathLabel];

    self.statusLabel = [UILabel new];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.lineBreakMode = NSLineBreakByWordWrapping;
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];
    [self addSubview:self.statusLabel];

    self.bandLabel = [UILabel new];
    self.bandLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.bandLabel.font = [UIFont systemFontOfSize:17 weight:UIFontWeightBold];
    self.bandLabel.textAlignment = NSTextAlignmentRight;
    [self.bandLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self.bandLabel setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [self addSubview:self.bandLabel];

    self.deleteButton = [JPExpandHitButton systemButton44];
    self.deleteButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.deleteButton setImage:[UIImage systemImageNamed:@"trash"] forState:UIControlStateNormal];
    self.deleteButton.tintColor = UIColor.systemRedColor;
    [self.deleteButton addTarget:self action:@selector(deleteTapped) forControlEvents:UIControlEventTouchUpInside];
    [self addSubview:self.deleteButton];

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

        [self.deleteButton.trailingAnchor constraintEqualToAnchor:chevron.leadingAnchor constant:-4],
        [self.deleteButton.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.deleteButton.widthAnchor constraintEqualToConstant:32],
        [self.deleteButton.heightAnchor constraintEqualToConstant:32],

        [self.bandLabel.trailingAnchor constraintEqualToAnchor:self.deleteButton.leadingAnchor constant:-6],
        [self.bandLabel.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [self.bandLabel.widthAnchor constraintGreaterThanOrEqualToConstant:36],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.topAnchor constant:12],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.bandLabel.leadingAnchor constant:-8],

        [self.pathLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2],
        [self.pathLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.pathLabel.trailingAnchor constraintEqualToAnchor:self.bandLabel.leadingAnchor constant:-8],

        [self.statusLabel.topAnchor constraintEqualToAnchor:self.pathLabel.bottomAnchor constant:3],
        [self.statusLabel.leadingAnchor constraintEqualToAnchor:self.iconImageView.trailingAnchor constant:12],
        [self.statusLabel.trailingAnchor constraintEqualToAnchor:self.bandLabel.leadingAnchor constant:-8],
        [self.statusLabel.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-12]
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

- (void)cardTapped:(UITapGestureRecognizer *)gesture {
    CGPoint ptInDelete = [gesture locationInView:self.deleteButton];
    if ([self.deleteButton pointInside:ptInDelete withEvent:nil]) return;
    if ([self.delegate respondsToSelector:@selector(ruleCardViewDidTap:)]) {
        [self.delegate ruleCardViewDidTap:self];
    }
}

- (void)updateStatusWithInfo:(JPStatusInfo *)status daemonRunning:(BOOL)daemonRunning {
    self.iconImageView.image = JPIconForFragment(self.rule.pathFragment, self.installedApps);
    BOOL installed = JPIsAppInstalled(self.rule.pathFragment, self.installedApps);

    if (self.rule.type == JPRuleTypeProtect) {
        self.bandLabel.text = [NSString stringWithFormat:@"%ld", (long)self.rule.targetBand];
        self.bandLabel.textColor = UIColor.systemBlueColor;
        self.pathLabel.text = self.rule.mainOnly
            ? [NSString stringWithFormat:@"%@ · 仅主进程", self.rule.pathFragment]
            : self.rule.pathFragment;
    } else {
        NSInteger band = self.rule.targetBand;
        if (band < 0) band = 0;
        if (band > 30) band = 30;
        self.bandLabel.text = [NSString stringWithFormat:@"%ld", (long)band];
        self.bandLabel.textColor = UIColor.systemOrangeColor;
        self.pathLabel.text = [NSString stringWithFormat:@"%@ · 不在前台时降到 %ld", self.rule.pathFragment, (long)band];
    }

    if (!installed) {
        self.statusLabel.text = @"未安装";
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.alpha = 0.65;
        return;
    }
    self.alpha = 1.0;

    if (self.rule.isDuplicate) {
        self.statusLabel.text = @"重复，只有第一条生效";
        self.statusLabel.textColor = UIColor.systemRedColor;
        return;
    }
    if (self.rule.isConflictWithDemote) {
        self.statusLabel.text = @"与降级规则冲突";
        self.statusLabel.textColor = UIColor.systemRedColor;
        return;
    }
    if (self.rule.isConflict) {
        NSString *names = [self.rule.conflictAppNames componentsJoinedByString:@"、"] ?: @"";
        self.statusLabel.text = [NSString stringWithFormat:@"命中多个 App：%@，点此重选", names];
        self.statusLabel.textColor = UIColor.systemOrangeColor;
        return;
    }

    if (!daemonRunning) {
        self.statusLabel.text = @"未运行（守护进程未运行）";
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        return;
    }

    if (self.rule.type == JPRuleTypeDemote) {
        NSInteger band = self.rule.targetBand;
        if (band < 0) band = 0;
        if (band > 30) band = 30;

        if (!status || !status.hasDemotedAppLines) {
            self.statusLabel.text = [NSString stringWithFormat:@"不在前台时降到 %ld", (long)band];
            self.statusLabel.textColor = UIColor.secondaryLabelColor;
            return;
        }

        NSMutableArray<JPProtectedApp *> *matchedDemoted = [NSMutableArray array];
        for (JPProtectedApp *pApp in status.demotedApps) {
            if ([self.rule.pathFragment hasPrefix:@"bid:"]) {
                NSString *bid = [self.rule.pathFragment substringFromIndex:4];
                if ([pApp.bundleId isEqualToString:bid] || [pApp.pathFragment isEqualToString:self.rule.pathFragment]) {
                    [matchedDemoted addObject:pApp];
                }
            } else {
                if ([pApp.pathFragment isEqualToString:self.rule.pathFragment]) {
                    [matchedDemoted addObject:pApp];
                }
            }
        }

        if (matchedDemoted.count == 1) {
            JPProtectedApp *pApp = matchedDemoted.firstObject;
            if (pApp.currentBand <= pApp.targetBand) {
                self.statusLabel.text = [NSString stringWithFormat:@"运行中 · pid %d · 当前 %ld 档", pApp.pid, (long)pApp.currentBand];
                self.statusLabel.textColor = UIColor.systemGreenColor;
            } else {
                self.statusLabel.text = [NSString stringWithFormat:@"运行中 · pid %d · 前台中，不降", pApp.pid];
                self.statusLabel.textColor = UIColor.systemOrangeColor;
            }
        } else if (matchedDemoted.count > 1) {
            self.statusLabel.text = [NSString stringWithFormat:@"运行中 · %lu 个进程", (unsigned long)matchedDemoted.count];
            self.statusLabel.textColor = UIColor.systemGreenColor;
        } else {
            self.statusLabel.text = @"App 没在运行";
            self.statusLabel.textColor = UIColor.secondaryLabelColor;
        }
        return;
    }

    NSMutableArray<NSNumber *> *matchedPids = [NSMutableArray array];
    if (status) {
        for (JPProtectedApp *pApp in status.protectedApps) {
            if ([self.rule.pathFragment hasPrefix:@"bid:"]) {
                NSString *bid = [self.rule.pathFragment substringFromIndex:4];
                if ([pApp.bundleId isEqualToString:bid] || [pApp.pathFragment isEqualToString:self.rule.pathFragment]) {
                    [matchedPids addObject:@(pApp.pid)];
                }
            } else {
                if ([pApp.pathFragment isEqualToString:self.rule.pathFragment]) {
                    [matchedPids addObject:@(pApp.pid)];
                }
            }
        }
    }

    NSString *sameBandHint = (self.rule.hasSameBand && self.rule.type == JPRuleTypeProtect) ? @" · 同档：内存大的先被杀" : @"";

    if (matchedPids.count == 1) {
        self.statusLabel.text = [NSString stringWithFormat:@"运行中 · pid %d%@", [matchedPids.firstObject intValue], sameBandHint];
        self.statusLabel.textColor = UIColor.systemGreenColor;
    } else if (matchedPids.count > 1) {
        self.statusLabel.text = [NSString stringWithFormat:@"运行中 · %lu 个进程%@", (unsigned long)matchedPids.count, sameBandHint];
        self.statusLabel.textColor = UIColor.systemGreenColor;
    } else {
        self.statusLabel.text = [NSString stringWithFormat:@"App 没在运行%@", sameBandHint];
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
    }
}

- (void)deleteTapped {
    if ([self.delegate respondsToSelector:@selector(ruleCardViewDidRequestDelete:)]) {
        [self.delegate ruleCardViewDidRequestDelete:self];
    }
}

@end



#pragma mark - Controllers: App Picker Sheet


@implementation JPAppPickerViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"添加规则";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    if (self.isPulsePicker) {
        NSMutableArray<JPInstalledApp *> *validApps = [NSMutableArray array];
        for (JPInstalledApp *app in self.allApps) {
            if (app.bundleId.length > 0 &&
                !JPIsRestartBlockedBundleId(app.bundleId) &&
                ![app.bundleId isEqualToString:@"com.apple.mobilesafari"]) {
                [validApps addObject:app];
            }
        }
        self.filteredApps = validApps;
        self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"手动输入"
                                                                                 style:UIBarButtonItemStylePlain
                                                                                target:self
                                                                                action:@selector(showManualPulseBidInputDialog)];
    } else if (self.isRestartPicker) {
        NSMutableArray<JPInstalledApp *> *validApps = [NSMutableArray array];
        for (JPInstalledApp *app in self.allApps) {
            if (app.bundleId.length > 0 && !JPIsRestartBlockedBundleId(app.bundleId)) {
                [validApps addObject:app];
            }
        }
        self.filteredApps = validApps;
        self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"手动输入"
                                                                                 style:UIBarButtonItemStylePlain
                                                                                target:self
                                                                                action:@selector(showManualRestartBidInputDialog)];
    } else if (self.isBgKillPicker) {
        NSMutableArray<JPInstalledApp *> *validApps = [NSMutableArray array];
        for (JPInstalledApp *app in self.allApps) {
            if (app.bundleId.length > 0 && !JPIsRestartBlockedBundleId(app.bundleId)) {
                [validApps addObject:app];
            }
        }
        self.filteredApps = validApps;
        self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"手动输入"
                                                                                 style:UIBarButtonItemStylePlain
                                                                                target:self
                                                                                action:@selector(showManualBgKillBidInputDialog)];
    } else {
        self.filteredApps = [NSMutableArray arrayWithArray:self.allApps];
        if (!self.userAppsOnly) {
            self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"手动输入"
                                                                                     style:UIBarButtonItemStylePlain
                                                                                    target:self
                                                                                    action:@selector(showManualInputDialog)];
        }
    }
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"取消"
                                                                              style:UIBarButtonItemStylePlain
                                                                             target:self
                                                                             action:@selector(cancelTapped)];

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = @"搜索 App 名称或路径";
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];

    [self setupEmptyView];
    [self updateEmptyState];

    __weak typeof(self) weakSelf = self;
    [JPBandsSnapshot requestSnapshotWithCompletion:^(JPBandsSnapshot *snapshot) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        strongSelf.bandsSnapshot = snapshot;
        [strongSelf updateFooterView];
        [strongSelf.tableView reloadData];
    }];
    [self updateFooterView];
}

- (void)updateFooterView {
    UILabel *footer = [[UILabel alloc] initWithFrame:CGRectMake(0, 0, self.view.bounds.size.width, 56)];
    footer.font = [UIFont systemFontOfSize:12];
    footer.textColor = UIColor.secondaryLabelColor;
    footer.textAlignment = NSTextAlignmentCenter;
    footer.numberOfLines = 0;
    if (self.bandsSnapshot.timedOut) {
        footer.text = @"档位快照：守护进程未响应";
        footer.textColor = UIColor.systemOrangeColor;
    } else if (self.bandsSnapshot) {
        footer.text = @"档位会随状态变化（挂起 0、刚切后台 30–40、收推送时会被拉高），这里只是此刻的值。原档位未知 = 守护进程重启前就接管了。";
    } else {
        footer.text = @"正在获取进程档位快照…";
    }
    self.tableView.tableFooterView = footer;
}

- (void)setupEmptyView {
    self.emptyView = [UIView new];
    self.emptyView.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptyView.hidden = YES;

    UIImageView *icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"app.dashed"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.tertiaryLabelColor;

    UILabel *tip = [UILabel new];
    tip.translatesAutoresizingMaskIntoConstraints = NO;
    tip.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
    tip.textColor = UIColor.secondaryLabelColor;
    tip.textAlignment = NSTextAlignmentCenter;
    tip.numberOfLines = 0;
    tip.text = @"未在 /var/containers/Bundle/Application 扫描到已安装 App\n可通过左上角「手动输入」直接指定路径片段";

    UIButton *manualBtn = [JPExpandHitButton systemButton44];
    manualBtn.translatesAutoresizingMaskIntoConstraints = NO;
    if (self.isBgKillPicker) {
        [manualBtn setTitle:@"手动输入 Bundle ID" forState:UIControlStateNormal];
        [manualBtn addTarget:self action:@selector(showManualBgKillBidInputDialog) forControlEvents:UIControlEventTouchUpInside];
    } else if (self.isPulsePicker) {
        [manualBtn setTitle:@"手动输入 Bundle ID" forState:UIControlStateNormal];
        [manualBtn addTarget:self action:@selector(showManualPulseBidInputDialog) forControlEvents:UIControlEventTouchUpInside];
    } else if (self.isRestartPicker) {
        [manualBtn setTitle:@"手动输入 Bundle ID" forState:UIControlStateNormal];
        [manualBtn addTarget:self action:@selector(showManualRestartBidInputDialog) forControlEvents:UIControlEventTouchUpInside];
    } else {
        [manualBtn setTitle:@"手动输入路径片段" forState:UIControlStateNormal];
        [manualBtn addTarget:self action:@selector(showManualInputDialog) forControlEvents:UIControlEventTouchUpInside];
    }
    manualBtn.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];

    [self.emptyView addSubview:icon];
    [self.emptyView addSubview:tip];
    if (!self.userAppsOnly || self.isRestartPicker || self.isPulsePicker || self.isBgKillPicker) {
        [self.emptyView addSubview:manualBtn];
    }

    [NSLayoutConstraint activateConstraints:@[
        [icon.centerXAnchor constraintEqualToAnchor:self.emptyView.centerXAnchor],
        [icon.topAnchor constraintEqualToAnchor:self.emptyView.topAnchor],
        [icon.widthAnchor constraintEqualToConstant:44],
        [icon.heightAnchor constraintEqualToConstant:44],

        [tip.topAnchor constraintEqualToAnchor:icon.bottomAnchor constant:12],
        [tip.leadingAnchor constraintEqualToAnchor:self.emptyView.leadingAnchor constant:24],
        [tip.trailingAnchor constraintEqualToAnchor:self.emptyView.trailingAnchor constant:-24],
    ]];

    if (!self.userAppsOnly || self.isRestartPicker || self.isPulsePicker || self.isBgKillPicker) {
        [NSLayoutConstraint activateConstraints:@[
            [manualBtn.topAnchor constraintEqualToAnchor:tip.bottomAnchor constant:16],
            [manualBtn.centerXAnchor constraintEqualToAnchor:self.emptyView.centerXAnchor],
            [manualBtn.widthAnchor constraintGreaterThanOrEqualToConstant:44],
            [manualBtn.heightAnchor constraintGreaterThanOrEqualToConstant:44],
            [manualBtn.bottomAnchor constraintEqualToAnchor:self.emptyView.bottomAnchor]
        ]];
    } else {
        [tip.bottomAnchor constraintEqualToAnchor:self.emptyView.bottomAnchor].active = YES;
    }

    [self.view addSubview:self.emptyView];
    [NSLayoutConstraint activateConstraints:@[
        [self.emptyView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.emptyView.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor]
    ]];
}

- (void)updateEmptyState {
    BOOL noAppsAtAll = (self.allApps.count == 0);
    self.emptyView.hidden = !noAppsAtAll;
    self.tableView.hidden = noAppsAtAll;
}

- (void)jp_dismissThen:(void (^)(void))then {
    self.searchController.active = NO;
    UIViewController *presenter = self.navigationController.presentingViewController;
    if (presenter) {
        [presenter dismissViewControllerAnimated:YES completion:then];
    } else {
        [self dismissViewControllerAnimated:YES completion:then];
    }
}

- (void)cancelTapped {
    [self jp_dismissThen:nil];
}

- (void)updateSearchResultsForSearchController:(UISearchController *)searchController {
    NSString *term = [searchController.searchBar.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (term.length == 0) {
        if (self.isPulsePicker) {
            NSMutableArray<JPInstalledApp *> *validApps = [NSMutableArray array];
            for (JPInstalledApp *app in self.allApps) {
                if (app.bundleId.length > 0 &&
                    !JPIsRestartBlockedBundleId(app.bundleId) &&
                    ![app.bundleId isEqualToString:@"com.apple.mobilesafari"]) {
                    [validApps addObject:app];
                }
            }
            self.filteredApps = validApps;
        } else if (self.isRestartPicker) {
            NSMutableArray<JPInstalledApp *> *validApps = [NSMutableArray array];
            for (JPInstalledApp *app in self.allApps) {
                if (app.bundleId.length > 0 && !JPIsRestartBlockedBundleId(app.bundleId)) {
                    [validApps addObject:app];
                }
            }
            self.filteredApps = validApps;
        } else if (self.isBgKillPicker) {
            NSMutableArray<JPInstalledApp *> *validApps = [NSMutableArray array];
            for (JPInstalledApp *app in self.allApps) {
                if (app.bundleId.length > 0 && !JPIsRestartBlockedBundleId(app.bundleId)) {
                    [validApps addObject:app];
                }
            }
            self.filteredApps = validApps;
        } else {
            self.filteredApps = [NSMutableArray arrayWithArray:self.allApps];
        }
    } else {
        [self.filteredApps removeAllObjects];
        for (JPInstalledApp *app in self.allApps) {
            if (self.isPulsePicker) {
                if (!app.bundleId || app.bundleId.length == 0 ||
                    JPIsRestartBlockedBundleId(app.bundleId) ||
                    [app.bundleId isEqualToString:@"com.apple.mobilesafari"]) {
                    continue;
                }
            } else if (self.isRestartPicker || self.isBgKillPicker) {
                if (!app.bundleId || app.bundleId.length == 0 || JPIsRestartBlockedBundleId(app.bundleId)) {
                    continue;
                }
            }
            if ([app.displayName localizedCaseInsensitiveContainsString:term] ||
                [app.bundleName localizedCaseInsensitiveContainsString:term] ||
                [app.bundleId localizedCaseInsensitiveContainsString:term] ||
                [app.pathFragment localizedCaseInsensitiveContainsString:term]) {
                [self.filteredApps addObject:app];
            }
        }
    }
    [self.tableView reloadData];
}

- (BOOL)isAppAlreadyAdded:(JPInstalledApp *)app {
    if (self.isAppExistingBlock) {
        return self.isAppExistingBlock(app);
    }
    for (JPRule *r in self.existingRules) {
        if ([r.pathFragment hasPrefix:@"bid:"]) {
            NSString *ruleBid = [r.pathFragment substringFromIndex:4];
            if (app.bundleId.length > 0 && [app.bundleId isEqualToString:ruleBid]) {
                return YES;
            }
        } else {
            if ([r.pathFragment isEqualToString:app.pathFragment] ||
                [r.pathFragment containsString:app.bundleName] ||
                [app.bundleName containsString:r.pathFragment]) {
                return YES;
            }
        }
    }
    return NO;
}

#pragma mark - Table View

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    return self.filteredApps.count;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    static NSString *const kCellId = @"AppCell";
    UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:kCellId];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:kCellId];
    }

    JPInstalledApp *app = self.filteredApps[indexPath.row];
    cell.textLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightMedium];
    cell.textLabel.text = app.displayName;
    cell.textLabel.numberOfLines = 0;
    cell.detailTextLabel.numberOfLines = 0;

    JPBandsProcess *matchedProc = nil;
    if (self.bandsSnapshot && app.bundleId.length > 0) {
        matchedProc = [self.bandsSnapshot bestProcessForBundleId:app.bundleId];
    }

    NSString *procDesc = matchedProc ? [matchedProc bandDescription] : nil;

    BOOL added = [self isAppAlreadyAdded:app];
    if (self.isRestartPicker || self.isPulsePicker || self.isBgKillPicker) {
        if (added) {
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ · 已在规则中（点此编辑）", app.bundleId];
            cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        } else {
            cell.detailTextLabel.text = app.bundleId;
            cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
            cell.accessoryType = UITableViewCellAccessoryNone;
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        }
        return cell;
    }
    if (added) {
        if (procDesc) {
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ · 已在规则中（点此编辑）· %@", app.pathFragment, procDesc];
        } else {
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ · 已在规则中（点此编辑）", app.pathFragment];
        }
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    } else {
        if (procDesc) {
            cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ · %@", app.pathFragment, procDesc];
        } else {
            cell.detailTextLabel.text = app.pathFragment;
        }
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        cell.accessoryType = UITableViewCellAccessoryNone;
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    }
    return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    JPInstalledApp *app = self.filteredApps[indexPath.row];
    NSString *bid = app.bundleId;

    if (self.isPulsePicker) {
        if (!bid || bid.length == 0 || JPIsRestartBlockedBundleId(bid) || [bid isEqualToString:@"com.apple.mobilesafari"]) {
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"不支持添加"
                                                                           message:@"系统 App 不支持后台释放"
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
            return;
        }
        void (^callback)(NSString *, NSString *) = self.onSelectPulseBid;
        NSString *dispName = app.displayName ?: bid;
        [self jp_dismissThen:^{
            if (callback) {
                callback(bid, dispName);
            }
        }];
        return;
    }

    if (self.isRestartPicker) {
        if (!bid || bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"无法添加"
                                                                           message:@"该 App 无法配置超内存重启规则"
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
            return;
        }
        void (^callback)(NSString *, NSString *) = self.onSelectRestartBid;
        NSString *dispName = app.displayName ?: bid;
        [self jp_dismissThen:^{
            if (callback) {
                callback(bid, dispName);
            }
        }];
        return;
    }

    if (self.isBgKillPicker) {
        if (!bid || bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"无法添加"
                                                                           message:@"该 App 无法配置后台定时清理规则"
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
            return;
        }
        void (^callback)(NSString *, NSString *) = self.onSelectBgKillBid;
        NSString *dispName = app.displayName ?: bid;
        [self jp_dismissThen:^{
            if (callback) {
                callback(bid, dispName);
            }
        }];
        return;
    }

    if (self.userAppsOnly) {
        if (!bid || bid.length == 0) {
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"无法添加"
                                                                           message:@"该 App 未获取到 Bundle ID，无法配置内存释放规则"
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
            return;
        }
        if (self.onSelectApp) {
            self.onSelectApp([NSString stringWithFormat:@"bid:%@", bid], app.displayName);
        }
        [self jp_dismissThen:nil];
        return;
    }

    if (bid && bid.length > 0) {
        NSString *frag = [NSString stringWithFormat:@"bid:%@", bid];
        NSString *name = app.displayName;
        void (^callback)(NSString *, NSString *) = self.onSelectApp;
        [self jp_dismissThen:^{
            if (callback) {
                callback(frag, name);
            }
        }];
    } else {
        __weak typeof(self) weakSelf = self;
        UIAlertController *warn = [UIAlertController alertControllerWithTitle:@"提示"
                                                                      message:@"这个 App 读不到标识，按目录名匹配，可能会误伤同名 App"
                                                               preferredStyle:UIAlertControllerStyleAlert];
        [warn addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
            NSString *frag = app.pathFragment;
            NSString *name = app.displayName;
            void (^callback)(NSString *, NSString *) = weakSelf.onSelectApp;
            [weakSelf jp_dismissThen:^{
                if (callback) {
                    callback(frag, name);
                }
            }];
        }]];
        [warn addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
        [self presentViewController:warn animated:YES completion:nil];
    }
}

- (void)promptManualAddWithText:(NSString *)text type:(JPRuleType)type band:(NSInteger)band {
    NSMutableArray<NSString *> *matchedNames = [NSMutableArray array];
    for (JPInstalledApp *app in self.allApps) {
        if ([app.pathFragment containsString:text] || [text containsString:app.pathFragment] ||
            [app.bundleName containsString:text] || [text containsString:app.bundleName]) {
            [matchedNames addObject:app.displayName];
        }
    }
    __weak typeof(self) weakSelf = self;
    if (matchedNames.count >= 2) {
        UIAlertController *warn = [UIAlertController alertControllerWithTitle:@"警告"
                                                                      message:[NSString stringWithFormat:@"该路径片段会同时命中多个 App：%@。确定要继续添加吗？", [matchedNames componentsJoinedByString:@"、"]]
                                                               preferredStyle:UIAlertControllerStyleAlert];
        [warn addAction:[UIAlertAction actionWithTitle:@"继续添加" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
            void (^callback)(NSString *, JPRuleType, NSInteger) = weakSelf.onManualAdd;
            [weakSelf jp_dismissThen:^{
                if (callback) {
                    callback(text, type, band);
                }
            }];
        }]];
        [warn addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
        [self presentViewController:warn animated:YES completion:nil];
    } else {
        void (^callback)(NSString *, JPRuleType, NSInteger) = self.onManualAdd;
        [self jp_dismissThen:^{
            if (callback) {
                callback(text, type, band);
            }
        }];
    }
}

- (void)showManualInputDialog {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"手动添加规则"
                                                                   message:@"输入 App 的路径片段（例如 Reynard.app/）"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.placeholder = @"路径片段，如 Reynard.app/";
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"添加为保护 (50 档)" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *text = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (text.length == 0) return;
        if (![text containsString:@"/"] && ![text hasSuffix:@".app"]) {
            text = [text stringByAppendingString:@".app/"];
        }
        [weakSelf promptManualAddWithText:text type:JPRuleTypeProtect band:50];
    }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"添加为降级" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *text = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (text.length == 0) return;
        if (![text containsString:@"/"] && ![text hasSuffix:@".app"]) {
            text = [text stringByAppendingString:@".app/"];
        }
        [weakSelf promptManualAddWithText:text type:JPRuleTypeDemote band:30];
    }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)showManualRestartBidInputDialog {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"手动添加重启规则"
                                                                   message:@"请输入以 bid: 开头的 Bundle ID（例如 bid:com.example.app）"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.placeholder = @"bid:com.example.app";
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *text = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (![text hasPrefix:@"bid:"]) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"格式错误"
                                                                         message:@"超内存重启规则仅支持 Bundle ID，必须以 \"bid:\" 开头（不接受路径片段或 web:）"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        NSString *bid = [text substringFromIndex:4];
        if (bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"无效的 Bundle ID"
                                                                         message:@"该 Bundle ID 不合法或在系统禁止名单中"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        NSString *dispName = bid;
        for (JPInstalledApp *app in weakSelf.allApps) {
            if ([app.bundleId isEqualToString:bid]) {
                dispName = app.displayName ?: bid;
                break;
            }
        }

        void (^callback)(NSString *, NSString *) = weakSelf.onSelectRestartBid;
        [weakSelf jp_dismissThen:^{
            if (callback) {
                callback(bid, dispName);
            }
        }];
    }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)showManualPulseBidInputDialog {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"手动添加释放规则"
                                                                   message:@"请输入以 bid: 开头的 Bundle ID（例如 bid:com.example.app）"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.placeholder = @"bid:com.example.app";
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *text = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (![text hasPrefix:@"bid:"]) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"格式错误"
                                                                         message:@"后台释放规则仅支持 Bundle ID，必须以 \"bid:\" 开头（不接受路径片段或 web:）"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        NSString *bid = [text substringFromIndex:4];
        if (bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"无效的 Bundle ID"
                                                                         message:@"该 Bundle ID 不合法或在系统禁止名单中"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        JPInstalledApp *matchedApp = nil;
        for (JPInstalledApp *app in weakSelf.allApps) {
            if ([app.bundleId isEqualToString:bid]) {
                matchedApp = app;
                break;
            }
        }

        /* 系统 App 与 Safari 彻底排除 (S1 / Hark-A Q3) */
        if (!matchedApp || [bid isEqualToString:@"com.apple.mobilesafari"]) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"不支持添加"
                                                                         message:@"系统 App 不支持后台释放"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        NSString *dispName = matchedApp.displayName ?: bid;

        void (^callback)(NSString *, NSString *) = weakSelf.onSelectPulseBid;
        [weakSelf jp_dismissThen:^{
            if (callback) {
                callback(bid, dispName);
            }
        }];
    }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)showManualBgKillBidInputDialog {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"手动添加清理规则"
                                                                   message:@"请输入以 bid: 开头的 Bundle ID（例如 bid:com.example.app）"
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.placeholder = @"bid:com.example.app";
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    }];

    __weak typeof(alert) weakAlert = alert;
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"确定" style:UIAlertActionStyleDefault handler:^(UIAlertAction * _Nonnull action) {
        NSString *text = [weakAlert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (![text hasPrefix:@"bid:"]) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"格式错误"
                                                                         message:@"后台定时清理规则仅支持 Bundle ID，必须以 \"bid:\" 开头（不接受路径片段或 web:）"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        NSString *bid = [text substringFromIndex:4];
        if (bid.length == 0 || JPIsRestartBlockedBundleId(bid)) {
            UIAlertController *err = [UIAlertController alertControllerWithTitle:@"无效的 Bundle ID"
                                                                         message:@"该 Bundle ID 不合法或在系统禁止名单中"
                                                                  preferredStyle:UIAlertControllerStyleAlert];
            [err addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakSelf presentViewController:err animated:YES completion:nil];
            return;
        }

        NSString *dispName = bid;
        for (JPInstalledApp *app in weakSelf.allApps) {
            if ([app.bundleId isEqualToString:bid]) {
                dispName = app.displayName ?: bid;
                break;
            }
        }

        void (^callback)(NSString *, NSString *) = weakSelf.onSelectBgKillBid;
        [weakSelf jp_dismissThen:^{
            if (callback) {
                callback(bid, dispName);
            }
        }];
    }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end



#pragma mark - Controllers: Protected List


@implementation JPProtectedListViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"保护中";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithImage:[UIImage systemImageNamed:@"arrow.clockwise"]
                                                                              style:UIBarButtonItemStylePlain
                                                                             target:self
                                                                             action:@selector(refreshData)];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;

    UIRefreshControl *rc = [UIRefreshControl new];
    [rc addTarget:self action:@selector(refreshData) forControlEvents:UIControlEventValueChanged];
    self.tableView.refreshControl = rc;

    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];

    [self setupEmptyView];
    [self refreshData];

    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(refreshData)
                                                 name:UIApplicationDidBecomeActiveNotification
                                               object:nil];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self refreshData];
    [self startPollingTimer];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self stopPollingTimer];
}

- (void)dealloc {
    [self stopPollingTimer];
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (void)startPollingTimer {
    [self stopPollingTimer];
    __weak typeof(self) weakSelf = self;
    self.pollingTimer = [NSTimer scheduledTimerWithTimeInterval:3.0 repeats:YES block:^(NSTimer * _Nonnull timer) {
        [weakSelf refreshData];
    }];
}

- (void)stopPollingTimer {
    [self.pollingTimer invalidate];
    self.pollingTimer = nil;
}

- (void)setupEmptyView {
    self.emptyView = [UIView new];
    self.emptyView.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptyView.hidden = YES;

    self.emptyIconView = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"shield.slash"]];
    self.emptyIconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptyIconView.tintColor = UIColor.tertiaryLabelColor;
    self.emptyIconView.contentMode = UIViewContentModeScaleAspectFit;

    self.emptyLabel = [UILabel new];
    self.emptyLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptyLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    self.emptyLabel.textColor = UIColor.secondaryLabelColor;
    self.emptyLabel.textAlignment = NSTextAlignmentCenter;
    self.emptyLabel.numberOfLines = 0;
    self.emptyLabel.text = @"暂无受保护的 App";

    [self.emptyView addSubview:self.emptyIconView];
    [self.emptyView addSubview:self.emptyLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.emptyIconView.centerXAnchor constraintEqualToAnchor:self.emptyView.centerXAnchor],
        [self.emptyIconView.topAnchor constraintEqualToAnchor:self.emptyView.topAnchor],
        [self.emptyIconView.widthAnchor constraintEqualToConstant:44],
        [self.emptyIconView.heightAnchor constraintEqualToConstant:44],

        [self.emptyLabel.topAnchor constraintEqualToAnchor:self.emptyIconView.bottomAnchor constant:12],
        [self.emptyLabel.leadingAnchor constraintEqualToAnchor:self.emptyView.leadingAnchor constant:24],
        [self.emptyLabel.trailingAnchor constraintEqualToAnchor:self.emptyView.trailingAnchor constant:-24],
        [self.emptyLabel.bottomAnchor constraintEqualToAnchor:self.emptyView.bottomAnchor]
    ]];

    [self.view addSubview:self.emptyView];
    [NSLayoutConstraint activateConstraints:@[
        [self.emptyView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.emptyView.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor]
    ]];
}

- (void)refreshData {
    self.status = [JPStatusInfo loadCurrentStatus];
    [self updateUI];
    if (self.tableView.refreshControl.isRefreshing) {
        [self.tableView.refreshControl endRefreshing];
    }
}

- (void)updateUI {
    NSInteger count = self.status.protectedApps.count;
    if (count == 0) {
        self.tableView.hidden = YES;
        self.emptyView.hidden = NO;
        if (!self.status.hasProtectedAppLines && self.status.protectedPids > 0) {
            self.emptyIconView.image = [UIImage systemImageNamed:@"exclamationmark.triangle"];
            self.emptyLabel.text = @"暂无数据（守护进程版本过旧）";
        } else {
            self.emptyIconView.image = [UIImage systemImageNamed:@"shield.slash"];
            self.emptyLabel.text = @"暂无受保护的 App";
        }
    } else {
        self.emptyView.hidden = YES;
        self.tableView.hidden = NO;
        [self.tableView reloadData];
    }
}

#pragma mark - Table View

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    return self.status.protectedApps.count;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
    if (self.status.protectedApps.count == 0) return nil;
    return [NSString stringWithFormat:@"受保护进程 (%lu)", (unsigned long)self.status.protectedApps.count];
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    static NSString *const kCellId = @"JPProtectedAppCell";
    UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:kCellId];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:kCellId];
    }

    JPProtectedApp *app = self.status.protectedApps[indexPath.row];
    NSString *ruleName = self.nameResolver ? self.nameResolver(app.pathFragment) : app.pathFragment;
    if (!ruleName || ruleName.length == 0) {
        ruleName = app.pathFragment ?: @"";
    }

    JPInstalledApp *realApp = nil;
    if (app.bundleId.length > 0 && self.installedApps) {
        for (JPInstalledApp *inst in self.installedApps) {
            if ([inst.bundleId isEqualToString:app.bundleId]) {
                realApp = inst;
                break;
            }
        }
    }

    cell.textLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightMedium];

    BOOL isBidRule = [app.pathFragment hasPrefix:@"bid:"];
    if (isBidRule) {
        NSString *displayName = realApp.displayName ?: ruleName;
        cell.textLabel.attributedText = nil;
        cell.textLabel.text = displayName;
        cell.textLabel.textColor = UIColor.labelColor;
    } else {
        if (realApp && realApp.displayName.length > 0 && ![realApp.displayName isEqualToString:ruleName]) {
            NSMutableAttributedString *attr = [[NSMutableAttributedString alloc] initWithString:ruleName attributes:@{
                NSForegroundColorAttributeName: UIColor.labelColor,
                NSFontAttributeName: [UIFont systemFontOfSize:16 weight:UIFontWeightMedium]
            }];
            NSString *extra = [NSString stringWithFormat:@" 实际是 %@", realApp.displayName];
            NSAttributedString *orangePart = [[NSAttributedString alloc] initWithString:extra attributes:@{
                NSForegroundColorAttributeName: UIColor.systemOrangeColor,
                NSFontAttributeName: [UIFont systemFontOfSize:13 weight:UIFontWeightRegular]
            }];
            [attr appendAttributedString:orangePart];
            cell.textLabel.attributedText = attr;
        } else {
            cell.textLabel.attributedText = nil;
            cell.textLabel.text = ruleName;
            cell.textLabel.textColor = UIColor.labelColor;
        }
    }

    NSString *humanStatus;
    if (app.currentBand >= 100) {
        humanStatus = @"前台中";
    } else if (app.currentBand == app.targetBand) {
        humanStatus = @"已达标";
    } else if (app.currentBand < app.targetBand) {
        humanStatus = @"等待提升";
    } else {
        humanStatus = @"高于目标";
    }
    NSString *kind = @"";
    if (app.procLabel.length > 0)
        kind = [app.procLabel isEqualToString:@"main"]
             ? @"主程序 · "
             : [NSString stringWithFormat:@"扩展 %@ · ", app.procLabel];
    cell.detailTextLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.detailTextLabel.text = [NSString stringWithFormat:@"%@pid %d · 当前 %ld → 目标 %ld · %@",
                                 kind, (int)app.pid, (long)app.currentBand, (long)app.targetBand, humanStatus];
    cell.detailTextLabel.numberOfLines = 0;   /* 扩展名长时换行，不截断 */
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    return cell;
}

@end


#pragma mark - Controllers: Log View Controller

static uint32_t JPComputeCRC32(const uint8_t *data, size_t length) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320 & (-(int)(crc & 1)));
        }
    }
    return ~crc;
}

static NSData *JPCreateZipArchive(NSArray<NSDictionary *> *entries) {
    NSMutableData *zipData = [NSMutableData data];
    NSMutableData *cdData = [NSMutableData data];

    NSCalendar *cal = [NSCalendar currentCalendar];
    NSDateComponents *comp = [cal components:(NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay |
                                              NSCalendarUnitHour | NSCalendarUnitMinute | NSCalendarUnitSecond)
                                    fromDate:[NSDate date]];
    NSInteger y = comp.year;
    NSInteger m = comp.month;
    NSInteger d = comp.day;
    NSInteger h = comp.hour;
    NSInteger min = comp.minute;
    NSInteger s = comp.second;
    if (y < 1980) y = 1980;
    if (m < 1) m = 1;
    if (m > 12) m = 12;
    if (d < 1) d = 1;
    if (d > 31) d = 31;
    uint16_t dosDate = (uint16_t)((((y - 1980) & 0x7F) << 9) | ((m & 0x0F) << 5) | (d & 0x1F));
    uint16_t dosTime = (uint16_t)(((h & 0x1F) << 11) | ((min & 0x3F) << 5) | ((s / 2) & 0x1F));

    for (NSDictionary *entry in entries) {
        NSString *name = entry[@"name"];
        NSData *data = entry[@"data"] ?: [NSData data];
        NSData *nameData = [name dataUsingEncoding:NSUTF8StringEncoding];

        uint32_t offset = (uint32_t)zipData.length;
        uint32_t crc = JPComputeCRC32(data.bytes, data.length);
        uint32_t size = (uint32_t)data.length;
        uint16_t nameLen = (uint16_t)nameData.length;

        // Local file header: 30 bytes
        uint8_t localHeader[30] = {0};
        localHeader[0] = 0x50; localHeader[1] = 0x4b; localHeader[2] = 0x03; localHeader[3] = 0x04;
        localHeader[4] = 20;   localHeader[5] = 0;
        localHeader[6] = 0;    localHeader[7] = 0;
        localHeader[8] = 0;    localHeader[9] = 0;
        localHeader[10] = (uint8_t)(dosTime & 0xFF);
        localHeader[11] = (uint8_t)((dosTime >> 8) & 0xFF);
        localHeader[12] = (uint8_t)(dosDate & 0xFF);
        localHeader[13] = (uint8_t)((dosDate >> 8) & 0xFF);
        localHeader[14] = (uint8_t)(crc & 0xFF);
        localHeader[15] = (uint8_t)((crc >> 8) & 0xFF);
        localHeader[16] = (uint8_t)((crc >> 16) & 0xFF);
        localHeader[17] = (uint8_t)((crc >> 24) & 0xFF);
        localHeader[18] = (uint8_t)(size & 0xFF);
        localHeader[19] = (uint8_t)((size >> 8) & 0xFF);
        localHeader[20] = (uint8_t)((size >> 16) & 0xFF);
        localHeader[21] = (uint8_t)((size >> 24) & 0xFF);
        localHeader[22] = (uint8_t)(size & 0xFF);
        localHeader[23] = (uint8_t)((size >> 8) & 0xFF);
        localHeader[24] = (uint8_t)((size >> 16) & 0xFF);
        localHeader[25] = (uint8_t)((size >> 24) & 0xFF);
        localHeader[26] = (uint8_t)(nameLen & 0xFF);
        localHeader[27] = (uint8_t)((nameLen >> 8) & 0xFF);
        localHeader[28] = 0;   localHeader[29] = 0;

        [zipData appendBytes:localHeader length:30];
        [zipData appendData:nameData];
        [zipData appendData:data];

        // Central directory header: 46 bytes
        uint8_t cdHeader[46] = {0};
        cdHeader[0] = 0x50; cdHeader[1] = 0x4b; cdHeader[2] = 0x01; cdHeader[3] = 0x02;
        cdHeader[4] = 20;   cdHeader[5] = 0;
        cdHeader[6] = 20;   cdHeader[7] = 0;
        cdHeader[8] = 0;    cdHeader[9] = 0;
        cdHeader[10] = 0;   cdHeader[11] = 0;
        cdHeader[12] = (uint8_t)(dosTime & 0xFF);
        cdHeader[13] = (uint8_t)((dosTime >> 8) & 0xFF);
        cdHeader[14] = (uint8_t)(dosDate & 0xFF);
        cdHeader[15] = (uint8_t)((dosDate >> 8) & 0xFF);
        cdHeader[16] = (uint8_t)(crc & 0xFF);
        cdHeader[17] = (uint8_t)((crc >> 8) & 0xFF);
        cdHeader[18] = (uint8_t)((crc >> 16) & 0xFF);
        cdHeader[19] = (uint8_t)((crc >> 24) & 0xFF);
        cdHeader[20] = (uint8_t)(size & 0xFF);
        cdHeader[21] = (uint8_t)((size >> 8) & 0xFF);
        cdHeader[22] = (uint8_t)((size >> 16) & 0xFF);
        cdHeader[23] = (uint8_t)((size >> 24) & 0xFF);
        cdHeader[24] = (uint8_t)(size & 0xFF);
        cdHeader[25] = (uint8_t)((size >> 8) & 0xFF);
        cdHeader[26] = (uint8_t)((size >> 16) & 0xFF);
        cdHeader[27] = (uint8_t)((size >> 24) & 0xFF);
        cdHeader[28] = (uint8_t)(nameLen & 0xFF);
        cdHeader[29] = (uint8_t)((nameLen >> 8) & 0xFF);
        cdHeader[30] = 0;   cdHeader[31] = 0;
        cdHeader[32] = 0;   cdHeader[33] = 0;
        cdHeader[34] = 0;   cdHeader[35] = 0;
        cdHeader[36] = 0;   cdHeader[37] = 0;
        cdHeader[38] = 0;   cdHeader[39] = 0; cdHeader[40] = 0; cdHeader[41] = 0;
        cdHeader[42] = (uint8_t)(offset & 0xFF);
        cdHeader[43] = (uint8_t)((offset >> 8) & 0xFF);
        cdHeader[44] = (uint8_t)((offset >> 16) & 0xFF);
        cdHeader[45] = (uint8_t)((offset >> 24) & 0xFF);

        [cdData appendBytes:cdHeader length:46];
        [cdData appendData:nameData];
    }

    uint32_t cdOffset = (uint32_t)zipData.length;
    uint32_t cdSize = (uint32_t)cdData.length;
    uint16_t totalEntries = (uint16_t)entries.count;

    [zipData appendData:cdData];

    // End of Central Directory record: 22 bytes
    uint8_t eocd[22] = {0};
    eocd[0] = 0x50; eocd[1] = 0x4b; eocd[2] = 0x05; eocd[3] = 0x06;
    eocd[4] = 0; eocd[5] = 0;
    eocd[6] = 0; eocd[7] = 0;
    eocd[8] = (uint8_t)(totalEntries & 0xFF);
    eocd[9] = (uint8_t)((totalEntries >> 8) & 0xFF);
    eocd[10] = (uint8_t)(totalEntries & 0xFF);
    eocd[11] = (uint8_t)((totalEntries >> 8) & 0xFF);
    eocd[12] = (uint8_t)(cdSize & 0xFF);
    eocd[13] = (uint8_t)((cdSize >> 8) & 0xFF);
    eocd[14] = (uint8_t)((cdSize >> 16) & 0xFF);
    eocd[15] = (uint8_t)((cdSize >> 24) & 0xFF);
    eocd[16] = (uint8_t)(cdOffset & 0xFF);
    eocd[17] = (uint8_t)((cdOffset >> 8) & 0xFF);
    eocd[18] = (uint8_t)((cdOffset >> 16) & 0xFF);
    eocd[19] = (uint8_t)((cdOffset >> 24) & 0xFF);
    eocd[20] = 0; eocd[21] = 0;

    [zipData appendBytes:eocd length:22];
    return zipData;
}


@implementation JPLogViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"调试日志";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.exportItem = [[UIBarButtonItem alloc] initWithTitle:@"导出"
                                                       style:UIBarButtonItemStylePlain
                                                      target:self
                                                      action:@selector(exportLogs)];
    UIBarButtonItem *copyBtn = [[UIBarButtonItem alloc] initWithTitle:@"复制"
                                                                style:UIBarButtonItemStylePlain
                                                               target:self
                                                               action:@selector(copyLog)];
    self.clearItem = [[UIBarButtonItem alloc] initWithTitle:@"清空"
                                                      style:UIBarButtonItemStylePlain
                                                     target:self
                                                     action:@selector(confirmClearLog)];
    self.navigationItem.rightBarButtonItems = @[self.exportItem, copyBtn, self.clearItem];

    UIView *headerCard = [UIView new];
    headerCard.translatesAutoresizingMaskIntoConstraints = NO;
    headerCard.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    headerCard.layer.cornerRadius = 12;
    headerCard.layer.cornerCurve = kCACornerCurveContinuous;
    headerCard.clipsToBounds = YES;

    UIStackView *headerStack = [UIStackView new];
    headerStack.translatesAutoresizingMaskIntoConstraints = NO;
    headerStack.axis = UILayoutConstraintAxisVertical;
    headerStack.spacing = 6;

    UIStackView *levelRow = [UIStackView new];
    levelRow.translatesAutoresizingMaskIntoConstraints = NO;
    levelRow.axis = UILayoutConstraintAxisHorizontal;
    levelRow.alignment = UIStackViewAlignmentCenter;
    levelRow.distribution = UIStackViewDistributionEqualSpacing;

    UILabel *titleLabel = [UILabel new];
    titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    titleLabel.textColor = UIColor.labelColor;
    titleLabel.text = @"日志等级";

    self.levelButton = [JPExpandHitButton systemButton44];
    self.levelButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.levelButton.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    self.levelButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentTrailing;
    self.levelButton.showsMenuAsPrimaryAction = YES;
    [self updateLevelMenu];

    UILabel *tipLabel = [UILabel new];
    tipLabel.translatesAutoresizingMaskIntoConstraints = NO;
    tipLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    tipLabel.textColor = UIColor.secondaryLabelColor;
    tipLabel.numberOfLines = 0;
    tipLabel.text = @"排查问题时请选 Info 或 Debug；Debug 开启满 24 小时后将自动回落为 Info";

    self.fallbackLabel = [UILabel new];
    self.fallbackLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.fallbackLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightMedium];
    self.fallbackLabel.textColor = UIColor.systemOrangeColor;
    self.fallbackLabel.numberOfLines = 0;
    self.fallbackLabel.text = @"Debug 已满 24 小时自动回落为 Info；重新选择 Debug 即可再次开启 24 小时";
    self.fallbackLabel.hidden = YES;

    [levelRow addArrangedSubview:titleLabel];
    [levelRow addArrangedSubview:self.levelButton];

    [headerStack addArrangedSubview:levelRow];
    [headerStack addArrangedSubview:tipLabel];
    [headerStack addArrangedSubview:self.fallbackLabel];
    [headerCard addSubview:headerStack];

    [NSLayoutConstraint activateConstraints:@[
        [self.levelButton.widthAnchor constraintGreaterThanOrEqualToConstant:44],
        [self.levelButton.heightAnchor constraintGreaterThanOrEqualToConstant:44],
        [headerStack.topAnchor constraintEqualToAnchor:headerCard.topAnchor constant:10],
        [headerStack.leadingAnchor constraintEqualToAnchor:headerCard.leadingAnchor constant:16],
        [headerStack.trailingAnchor constraintEqualToAnchor:headerCard.trailingAnchor constant:-16],
        [headerStack.bottomAnchor constraintEqualToAnchor:headerCard.bottomAnchor constant:-10]
    ]];

    [self.view addSubview:headerCard];

    self.textView = [[UITextView alloc] initWithFrame:CGRectZero];
    self.textView.translatesAutoresizingMaskIntoConstraints = NO;
    self.textView.editable = NO;
    self.textView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
    self.textView.textColor = UIColor.labelColor;
    self.textView.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.textView.alwaysBounceVertical = YES;
    self.textView.textContainerInset = UIEdgeInsetsMake(12, 12, 12, 12);
    self.textView.layoutManager.allowsNonContiguousLayout = NO;

    UIRefreshControl *rc = [UIRefreshControl new];
    [rc addTarget:self action:@selector(loadLog) forControlEvents:UIControlEventValueChanged];
    self.textView.refreshControl = rc;

    [self.view addSubview:self.textView];

    [NSLayoutConstraint activateConstraints:@[
        [headerCard.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:10],
        [headerCard.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:16],
        [headerCard.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-16],

        [self.textView.topAnchor constraintEqualToAnchor:headerCard.bottomAnchor constant:10],
        [self.textView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.textView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.textView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];
}

- (void)updateLevelMenu {
    NSString *current = self.logLevel.lowercaseString ?: @"info";
    NSDictionary *titles = @{
        @"off": @"OFF",
        @"error": @"Error",
        @"warning": @"Warning",
        @"info": @"Info",
        @"debug": @"Debug"
    };
    NSString *display = titles[current] ?: @"Info";
    [self.levelButton setTitle:[NSString stringWithFormat:@"%@  ▾", display] forState:UIControlStateNormal];

    NSArray *keys = @[@"off", @"error", @"warning", @"info", @"debug"];
    NSMutableArray<UIAction *> *actions = [NSMutableArray array];
    __weak typeof(self) weakSelf = self;
    for (NSString *key in keys) {
        NSString *title = titles[key];
        BOOL isSel = [key isEqualToString:current];
        UIAction *act = [UIAction actionWithTitle:title image:nil identifier:nil handler:^(__kindof UIAction * _Nonnull action) {
            [weakSelf selectLogLevel:key];
        }];
        if (isSel) {
            act.state = UIMenuElementStateOn;
        }
        [actions addObject:act];
    }
    self.levelButton.menu = [UIMenu menuWithTitle:@"" children:actions];
}

- (void)refreshFallbackBanner {
    BOOL withinGrace = (self.lastLevelSelectTime > 0 && (CFAbsoluteTimeGetCurrent() - self.lastLevelSelectTime) < 8.0);
    if (withinGrace) return;
    BOOL running = ([JPDaemonManager daemonStateWithLastSpawnTime:0] == JPDaemonStateRunning);
    if (!running) {
        self.fallbackLabel.hidden = YES;
        return;
    }
    JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
    self.fallbackLabel.hidden = !st.loglevelFallback;
}

- (void)selectLogLevel:(NSString *)newLevel {
    NSString *oldLevel = self.logLevel;
    self.logLevel = newLevel;
    [self updateLevelMenu];
    self.lastLevelSelectTime = CFAbsoluteTimeGetCurrent();
    self.fallbackLabel.hidden = YES;
    if (self.onLogLevelChanged) {
        self.onLogLevelChanged(newLevel);
    } else {
        NSError *err = nil;
        NSString *content = [NSString stringWithContentsOfFile:kConfig encoding:NSUTF8StringEncoding error:&err];
        BOOL ok = NO;
        if (content) {
            NSArray *lines = [content componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
            NSMutableArray *newLines = [NSMutableArray array];
            BOOL found = NO;
            for (NSString *line in lines) {
                NSString *trimmed = [line stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
                if ([trimmed hasPrefix:@"loglevel"]) {
                    [newLines addObject:[NSString stringWithFormat:@"loglevel %@", newLevel]];
                    found = YES;
                } else {
                    [newLines addObject:line];
                }
            }
            if (!found) {
                [newLines insertObject:[NSString stringWithFormat:@"loglevel %@", newLevel] atIndex:0];
            }
            NSString *outContent = [newLines componentsJoinedByString:@"\n"];
            ok = JPWriteConfigAndPoke(outContent, &err);
        }
        if (!ok) {
            JPAppLog(@"CFG_SAVE fail file=config.txt_loglevel code=%ld", (long)err.code);
            self.logLevel = oldLevel;
            [self updateLevelMenu];
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                           message:[NSString stringWithFormat:@"日志等级保存失败：%@", err.localizedDescription ?: @"写入错误"]
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
        }
    }
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self refreshFallbackBanner];
    [self loadLog];
}

- (void)loadLog {
    [self refreshFallbackBanner];
    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm fileExistsAtPath:kLogFile]) {
        self.textView.text = @"暂无日志";
        self.textView.textColor = UIColor.secondaryLabelColor;
        self.textView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
        [self.textView.refreshControl endRefreshing];
        return;
    }

    NSError *err = nil;
    NSDictionary<NSFileAttributeKey, id> *attrs = [fm attributesOfItemAtPath:kLogFile error:&err];
    unsigned long long fileSize = [attrs[NSFileSize] unsignedLongLongValue];
    if (fileSize == 0) {
        self.textView.text = @"暂无日志";
        self.textView.textColor = UIColor.secondaryLabelColor;
        self.textView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
        [self.textView.refreshControl endRefreshing];
        return;
    }

    NSFileHandle *handle = [NSFileHandle fileHandleForReadingAtPath:kLogFile];
    if (!handle) {
        self.textView.text = @"暂无日志";
        self.textView.textColor = UIColor.secondaryLabelColor;
        self.textView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
        [self.textView.refreshControl endRefreshing];
        return;
    }

    const unsigned long long kTailLimit = 64 * 1024;
    BOOL seeked = NO;
    if (fileSize > kTailLimit) {
        [handle seekToFileOffset:(fileSize - kTailLimit)];
        seeked = YES;
    }
    NSData *data = [handle readDataToEndOfFile];
    [handle closeFile];

    /* 截断读取时先在原始字节层丢弃首行残行（0x0A 永不出现在多字节 UTF-8 续字节中），
     * 避免 seek 落在多字节字符中间导致整块 UTF-8 解码失败回退 Latin-1 乱码。 */
    BOOL trimmedFirstLine = NO;
    if (seeked && data.length > 0) {
        const uint8_t *bytes = (const uint8_t *)data.bytes;
        NSUInteger len = data.length;
        NSUInteger nlIdx = NSNotFound;
        for (NSUInteger i = 0; i < len; i++) {
            if (bytes[i] == '\n') {
                nlIdx = i;
                break;
            }
        }
        if (nlIdx != NSNotFound && nlIdx + 1 < len) {
            data = [data subdataWithRange:NSMakeRange(nlIdx + 1, len - (nlIdx + 1))];
            trimmedFirstLine = YES;
        } else {
            NSUInteger skip = 0;
            while (skip < len && skip < 3 && (bytes[skip] & 0xC0) == 0x80) {
                skip++;
            }
            if (skip > 0 && skip < len) {
                data = [data subdataWithRange:NSMakeRange(skip, len - skip)];
            }
        }
    }

    NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (!text) {
        text = [[NSString alloc] initWithData:data encoding:NSISOLatin1StringEncoding] ?: @"";
    }

    if (seeked && !trimmedFirstLine) {
        /* 兜底：若前面未能按换行裁剪（例如整块无后续行），保留既有首行裁切 */
        NSRange firstNewline = [text rangeOfString:@"\n"];
        if (firstNewline.location != NSNotFound && firstNewline.location + 1 < text.length) {
            text = [text substringFromIndex:firstNewline.location + 1];
        }
    }

    if (text.length == 0) {
        self.textView.text = @"暂无日志";
        self.textView.textColor = UIColor.secondaryLabelColor;
    } else {
        self.textView.text = text;
        self.textView.textColor = UIColor.labelColor;
        [self scrollToBottom];
    }
    self.textView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
    [self.textView.refreshControl endRefreshing];
}

- (void)scrollToBottom {
    if (self.textView.text.length == 0) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSRange bottom = NSMakeRange(self.textView.text.length - 1, 1);
        [self.textView scrollRangeToVisible:bottom];
    });
}

- (void)copyLog {
    if (self.textView.text.length == 0 || [self.textView.text isEqualToString:@"暂无日志"]) {
        return;
    }
    if (self.presentedViewController) return;
    [UIPasteboard generalPasteboard].string = self.textView.text;
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"已复制"
                                                                   message:nil
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [self presentViewController:alert animated:YES completion:^{
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [alert dismissViewControllerAnimated:YES completion:nil];
        });
    }];
}

- (void)confirmClearLog {
    if (self.presentedViewController) return;
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"清空日志"
                                                                   message:@"确定清空全部调试日志吗？"
                                                            preferredStyle:UIAlertControllerStyleActionSheet];
    UIAlertAction *clearAction = [UIAlertAction actionWithTitle:@"清空"
                                                          style:UIAlertActionStyleDestructive
                                                        handler:^(UIAlertAction * _Nonnull action) {
        [self clearLog];
    }];
    UIAlertAction *cancelAction = [UIAlertAction actionWithTitle:@"取消"
                                                           style:UIAlertActionStyleCancel
                                                         handler:nil];
    [alert addAction:clearAction];
    [alert addAction:cancelAction];

    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.barButtonItem = self.clearItem;
    }

    [self presentViewController:alert animated:YES completion:nil];
}

- (void)clearLog {
    NSFileManager *fm = [NSFileManager defaultManager];
    [fm removeItemAtPath:kLogFile error:nil];
    [fm removeItemAtPath:kLogOldFile error:nil];
    [self loadLog];
}

- (void)exportLogs {
    if (self.isExporting || self.presentedViewController) return;
    self.isExporting = YES;

    UIActivityIndicatorView *spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    [spinner startAnimating];
    self.exportItem.customView = spinner;

    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        NSFileManager *fm = [NSFileManager defaultManager];
        NSMutableArray<NSDictionary *> *entries = [NSMutableArray array];
        NSMutableArray<NSURL *> *fileURLs = [NSMutableArray array];

        // 1. daemon.log (拼接 daemon.log.1 和 daemon.log)
        NSMutableData *logData = [NSMutableData data];
        if ([fm fileExistsAtPath:kLogFile]) {
            [fileURLs addObject:[NSURL fileURLWithPath:kLogFile]];
        }
        if ([fm fileExistsAtPath:kLogOldFile]) {
            [fileURLs addObject:[NSURL fileURLWithPath:kLogOldFile]];
        }
        if ([fm fileExistsAtPath:kLogOldFile]) {
            NSData *oldD = [NSData dataWithContentsOfFile:kLogOldFile];
            if (oldD) [logData appendData:oldD];
        }
        if ([fm fileExistsAtPath:kLogFile]) {
            NSData *curD = [NSData dataWithContentsOfFile:kLogFile];
            if (curD) [logData appendData:curD];
        }
        if (logData.length > 0) {
            [entries addObject:@{@"name": @"daemon.log", @"data": logData}];
        }

        // 2. 附带文件：mempressure_state.txt、config.txt、status.txt、restart.txt、restart_state.txt、pulse.txt、pulse.state、bgkill.txt、diag.txt（测试模式）
        NSArray<NSArray<NSString *> *> *attachFiles = @[
            @[kMemPressureState,     @"mempressure_state.txt"],
            @[kConfig,               @"config.txt"],
            @[kStatus,               @"status.txt"],
            @[kRestartConfig,        @"restart.txt"],
            @[kRestartState,         @"restart_state.txt"],
            @[kPulseConfig,          @"pulse.txt"],
            @[kPulseState,           @"pulse.state"],
            @[kBgKillConfig,         @"bgkill.txt"],
            @[kDiagConfig,           @"diag.txt"],   /* DIAG2 */
            @[kAppLogFile,           @"app.log"],
            @[kAppLogOldFile,        @"app.log.1"]
        ];

        for (NSArray<NSString *> *pair in attachFiles) {
            NSString *filePath = pair[0];
            NSString *entryName = pair[1];
            if ([fm fileExistsAtPath:filePath]) {
                NSData *d = [NSData dataWithContentsOfFile:filePath];
                if (d) {
                    [entries addObject:@{@"name": entryName, @"data": d}];
                    [fileURLs addObject:[NSURL fileURLWithPath:filePath]];
                }
            }
        }

        // 检查并创建 export 目录
        NSString *exportDir = kExportDir;
        if (![fm fileExistsAtPath:exportDir]) {
            [fm createDirectoryAtPath:exportDir withIntermediateDirectories:YES attributes:nil error:nil];
        }

        // 清理 export/ 目录以及 tmp/ 里旧的 JetPilot-logs-*.zip，确保只保留最新 1 个
        NSArray<NSString *> *existingExport = [fm contentsOfDirectoryAtPath:exportDir error:nil];
        for (NSString *fn in existingExport) {
            if ([fn hasPrefix:@"JetPilot-logs-"] && [fn hasSuffix:@".zip"]) {
                [fm removeItemAtPath:[exportDir stringByAppendingPathComponent:fn] error:nil];
            }
        }
        NSString *tmpDir = NSTemporaryDirectory();
        if (tmpDir) {
            NSArray<NSString *> *existingTmp = [fm contentsOfDirectoryAtPath:tmpDir error:nil];
            for (NSString *fn in existingTmp) {
                if ([fn hasPrefix:@"JetPilot-logs-"] && [fn hasSuffix:@".zip"]) {
                    [fm removeItemAtPath:[tmpDir stringByAppendingPathComponent:fn] error:nil];
                }
            }
        }

        NSDateFormatter *df = [NSDateFormatter new];
        df.dateFormat = @"yyyyMMdd-HHmmss";
        NSString *dateStr = [df stringFromDate:[NSDate date]];
        NSString *ver = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"0.7.8";
        NSString *zipFileName = [NSString stringWithFormat:@"JetPilot-logs-%@-v%@.zip", dateStr, ver];
        NSString *zipPath = [exportDir stringByAppendingPathComponent:zipFileName];

        NSData *zipData = (entries.count > 0) ? JPCreateZipArchive(entries) : nil;
        NSError *zipErr = nil;
        BOOL zipOk = NO;
        if (zipData.length > 0) {
            zipOk = [zipData writeToFile:zipPath options:NSDataWritingAtomic error:&zipErr];
        } else {
            zipErr = [NSError errorWithDomain:@"JetPilotExportErrorDomain"
                                         code:-1
                                     userInfo:@{NSLocalizedDescriptionKey: @"未找到可导出的日志或配置文件数据"}];
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;

            strongSelf.isExporting = NO;
            strongSelf.exportItem.customView = nil;
            strongSelf.exportItem.title = @"导出";

            if (zipOk) {
                UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc] initForExportingURLs:@[[NSURL fileURLWithPath:zipPath]] asCopy:YES];
                [strongSelf presentViewController:picker animated:YES completion:nil];
            } else {
                // 打包失败：不要悄悄退回零散文件，弹窗显示「打包失败：<错误描述>」，提供「改为分享单个文件」和「取消」两个选项，并把错误写进 App 侧日志或复制到剪贴板
                NSString *errDesc = zipErr.localizedDescription ?: @"未知错误";
                NSLog(@"[JetPilot] 打包失败: %@", zipErr);
                [UIPasteboard generalPasteboard].string = [NSString stringWithFormat:@"打包失败：%@", errDesc];

                NSString *alertMsg = [NSString stringWithFormat:@"打包失败：%@\n\n（错误信息已复制到剪贴板）", errDesc];
                UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"打包失败"
                                                                               message:alertMsg
                                                                        preferredStyle:UIAlertControllerStyleAlert];

                if (fileURLs.count > 0) {
                    [alert addAction:[UIAlertAction actionWithTitle:@"改为分享单个文件"
                                                              style:UIAlertActionStyleDefault
                                                            handler:^(UIAlertAction * _Nonnull action) {
                        UIDocumentPickerViewController *fallbackPicker = [[UIDocumentPickerViewController alloc] initForExportingURLs:fileURLs asCopy:YES];
                        [strongSelf presentViewController:fallbackPicker animated:YES completion:nil];
                    }]];
                }
                [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];

                [strongSelf presentViewController:alert animated:YES completion:nil];
            }
        });
    });
}

@end


#pragma mark - Controllers: Process Bands


@implementation JPProcessBandsViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"进程档位";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    UIBarButtonItem *refreshItem = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemRefresh target:self action:@selector(refreshBands)];
    self.navigationItem.rightBarButtonItem = refreshItem;

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];

    [self reloadProcessesFromSnapshot];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    if (self.targetBundleId.length == 0) {
        [self reloadProcessesFromSnapshot];
        return;
    }
    if (!self.snapshot) {
        [self refreshBands];
    } else {
        [self reloadProcessesFromSnapshot];
    }
}

- (void)reloadProcessesFromSnapshot {
    NSMutableArray<JPBandsProcess *> *matched = [NSMutableArray array];
    if (self.targetBundleId.length > 0 && self.snapshot.processes.count > 0) {
        for (JPBandsProcess *p in self.snapshot.processes) {
            if ([p.bundleId isEqualToString:self.targetBundleId]) {
                [matched addObject:p];
            }
        }
    }
    [matched sortUsingComparator:^NSComparisonResult(JPBandsProcess *p1, JPBandsProcess *p2) {
        BOOL isMain1 = [p1.procLabel isEqualToString:@"main"];
        BOOL isMain2 = [p2.procLabel isEqualToString:@"main"];
        if (isMain1 && !isMain2) return NSOrderedAscending;
        if (!isMain1 && isMain2) return NSOrderedDescending;
        if (p1.curBand > p2.curBand) return NSOrderedAscending;
        if (p1.curBand < p2.curBand) return NSOrderedDescending;
        if (p1.pid < p2.pid) return NSOrderedAscending;
        if (p1.pid > p2.pid) return NSOrderedDescending;
        return NSOrderedSame;
    }];
    self.processes = [matched copy];
    [self.tableView reloadData];
}

- (void)refreshBands {
    UIActivityIndicatorView *spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    [spinner startAnimating];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithCustomView:spinner];

    __weak typeof(self) weakSelf = self;
    [JPBandsSnapshot requestSnapshotWithCompletion:^(JPBandsSnapshot *snap) {
        weakSelf.snapshot = snap;
        [weakSelf reloadProcessesFromSnapshot];
        UIBarButtonItem *item = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemRefresh target:weakSelf action:@selector(refreshBands)];
        weakSelf.navigationItem.rightBarButtonItem = item;
    }];
}

#pragma mark - Table View

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
    return 1;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    return (self.processes.count > 0) ? self.processes.count : 1;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
    if (self.targetBundleId.length == 0) {
        return @"活跃进程";
    }
    if (self.snapshot.updatedTime.length > 0) {
        return [NSString stringWithFormat:@"快照时间：%@（%lu 个进程）", self.snapshot.updatedTime, (unsigned long)self.processes.count];
    }
    return self.processes.count > 0 ? [NSString stringWithFormat:@"活跃进程（%lu 个）", (unsigned long)self.processes.count] : @"活跃进程";
}

- (NSString *)tableView:(UITableView *)tableView titleForFooterInSection:(NSInteger)section {
    return @"档位会随状态变化（挂起 0、刚切后台 30–40、收推送时会被拉高），这里只是此刻的值。原档位未知 = 守护进程重启前就接管了。";
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    static NSString *const kCellId = @"JPProcessBandCell";
    UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:kCellId];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:kCellId];
    }
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.numberOfLines = 0;
    cell.detailTextLabel.numberOfLines = 0;

    if (self.processes.count == 0) {
        cell.textLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
        cell.textLabel.textColor = UIColor.secondaryLabelColor;
        if (self.targetBundleId.length == 0) {
            cell.textLabel.text = @"无法确定这条规则对应的 App";
            cell.detailTextLabel.text = @"";
        } else if (self.snapshot.timedOut) {
            cell.textLabel.text = @"守护进程未响应";
            cell.detailTextLabel.text = @"获取档位快照超时";
        } else if (!self.snapshot) {
            cell.textLabel.text = @"正在获取快照…";
            cell.detailTextLabel.text = @"请稍候";
        } else {
            cell.textLabel.text = @"未检测到运行中的进程";
            cell.detailTextLabel.text = @"当前 App 没有处于运行中的主程序或扩展进程";
        }
        cell.detailTextLabel.textColor = UIColor.tertiaryLabelColor;
        return cell;
    }

    JPBandsProcess *bp = self.processes[indexPath.row];
    BOOL isMain = [bp.procLabel isEqualToString:@"main"];
    NSString *name = isMain ? [NSString stringWithFormat:@"%@ (主程序)", self.appName ?: @"主程序"] : [NSString stringWithFormat:@"%@ (扩展)", bp.procLabel];
    cell.textLabel.font = [UIFont systemFontOfSize:16 weight:UIFontWeightMedium];
    cell.textLabel.textColor = UIColor.labelColor;
    cell.textLabel.text = name;

    NSString *origStr = bp.hasOrig ? [NSString stringWithFormat:@"原 %ld", (long)bp.origBand] : @"原档位未知";
    NSString *memStr = bp.hasFp ? [NSString stringWithFormat:@"%ld MB", (long)bp.fpMb] : @"内存未知";
    cell.detailTextLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.detailTextLabel.text = [NSString stringWithFormat:@"pid %d · 现 %ld · %@ · %@",
                                 (int)bp.pid, (long)bp.curBand, origStr, memStr];

    return cell;
}

@end


