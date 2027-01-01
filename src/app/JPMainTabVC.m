#import "JPMainTabVC.h"
#import "JPDaemonManager.h"
#import "JPLaunchDaemonManager.h"
#import "JPSLCManager.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>

#if __has_include(<libproc.h>)
#include <libproc.h>
#endif

#ifndef PROC_PIDPATHINFO_MAXSIZE
#define PROC_PIDPATHINFO_MAXSIZE (4 * 1024)
#endif
extern int proc_pidpath(int pid, void *buffer, uint32_t buffersize);

#ifndef JP_COMMIT
#define JP_COMMIT "dev"
#endif

#pragma mark - Controllers: Rule Edit



@implementation JPRuleEditViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"编辑规则";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.currentBand = self.rule.targetBand;
    if (self.rule.type == JPRuleTypeProtect) {
        if (self.currentBand < 30) self.currentBand = 30;
        if (self.currentBand > 95) self.currentBand = 95;
    } else {
        if (self.currentBand < 0) self.currentBand = 0;
        if (self.currentBand > 30) self.currentBand = 30;
    }
    self.currentFrag = self.rule.pathFragment ?: @"";
    self.currentDisplayName = self.rule.displayName ?: @"";
    self.currentMainOnly = (self.rule.type == JPRuleTypeProtect) ? self.rule.mainOnly : NO;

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
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
    ]];

    __weak typeof(self) weakSelf = self;
    [JPBandsSnapshot requestSnapshotWithCompletion:^(JPBandsSnapshot *snapshot) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        strongSelf.bandsSnapshot = snapshot;
        [strongSelf.tableView reloadData];
    }];
}

- (void)cancelTapped {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)saveTapped {
    self.rule.pathFragment = self.currentFrag;
    self.rule.displayName = self.currentDisplayName;
    self.rule.targetBand = self.currentBand;
    self.rule.mainOnly = (self.rule.type == JPRuleTypeProtect) ? self.currentMainOnly : NO;
    self.rule.isConflict = NO;
    self.rule.conflictAppNames = nil;
    if ([self.delegate respondsToSelector:@selector(ruleEditViewControllerDidSave:)]) {
        [self.delegate ruleEditViewControllerDidSave:self.rule];
    }
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)reselectApp {
    JPAppPickerViewController *picker = [JPAppPickerViewController new];
    picker.allApps = self.installedApps;
    picker.existingRules = self.existingRules;
    __weak typeof(self) weakSelf = self;
    picker.onSelectApp = ^(NSString *pathFragment, NSString *displayName) {
        weakSelf.currentFrag = pathFragment;
        weakSelf.currentDisplayName = displayName;
        [weakSelf.tableView reloadData];
    };
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:picker];
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController *sheet = nav.sheetPresentationController;
        sheet.detents = @[UISheetPresentationControllerDetent.mediumDetent, UISheetPresentationControllerDetent.largeDetent];
        sheet.prefersGrabberVisible = YES;
    }
    [self presentViewController:nav animated:YES completion:nil];
}

- (void)confirmDelete {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"移除规则"
                                                                   message:[NSString stringWithFormat:@"确定要移除对「%@」的规则吗？", self.currentDisplayName]
                                                            preferredStyle:UIAlertControllerStyleActionSheet];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"删除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        if ([weakSelf.delegate respondsToSelector:@selector(ruleEditViewControllerDidDelete:)]) {
            [weakSelf.delegate ruleEditViewControllerDidDelete:weakSelf.rule];
        }
        [weakSelf dismissViewControllerAnimated:YES completion:nil];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMidY(self.view.bounds), 1, 1);
        alert.popoverPresentationController.permittedArrowDirections = 0;
    }
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Table View

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
    return 3;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    if (section == 0) return 4;
    if (section == 1) return (self.rule.type == JPRuleTypeProtect) ? 2 : 1;
    return 1;
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
    if (section == 0) return @"应用信息";
    if (section == 1) {
        return (self.rule.type == JPRuleTypeProtect) ? @"目标保护档位（步进 1）" : @"目标降级档位（步进 1）";
    }
    return nil;
}

- (NSString *)tableView:(UITableView *)tableView titleForFooterInSection:(NSInteger)section {
    if (section == 0) {
        return @"档位会随状态变化（挂起 0、刚切后台 30–40、收推送时会被拉高），这里只是此刻的值。原档位未知 = 守护进程重启前就接管了。";
    }
    if (section == 1 && self.rule.type == JPRuleTypeProtect) {
        return @"开启「仅保护主进程」后不抬升推送通知、小组件等扩展进程（PlugIns）。多进程浏览器慎开。";
    }
    return nil;
}

- (void)updateBandDisplay {
    self.sliderValLabel.text = BandDescription(self.currentBand);
    if (self.rule.type == JPRuleTypeProtect) {
        self.auxTipLabel.text = @"90 是系统前台辅助档。";
        self.auxTipLabel.hidden = (self.currentBand < 90);
    } else {
        self.auxTipLabel.text = @"0 档最先被杀。靠推送唤醒的 App（如微信）会被系统反复拉高，再被压回 0，不建议用。";
        self.auxTipLabel.hidden = (self.currentBand != 0);
    }
}

- (void)bandMinusTapped {
    self.currentBand -= 1;
    NSInteger minBand = (self.rule.type == JPRuleTypeProtect) ? 30 : 0;
    if (self.currentBand < minBand) self.currentBand = minBand;
    self.slider.value = (float)self.currentBand;
    [self updateBandDisplay];
}

- (void)bandPlusTapped {
    self.currentBand += 1;
    NSInteger maxBand = (self.rule.type == JPRuleTypeProtect) ? 95 : 30;
    if (self.currentBand > maxBand) self.currentBand = maxBand;
    self.slider.value = (float)self.currentBand;
    [self updateBandDisplay];
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    if (indexPath.section == 0) {
        if (indexPath.row == 0) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"应用名称";
            cell.detailTextLabel.text = self.currentDisplayName.length > 0 ? self.currentDisplayName : @"未命名";
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            return cell;
        } else if (indexPath.row == 1) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"规则标识";
            cell.detailTextLabel.text = self.currentFrag;
            cell.detailTextLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            return cell;
        } else if (indexPath.row == 2) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
            cell.textLabel.text = @"当前档位";
            cell.detailTextLabel.numberOfLines = 0;
            NSString *desc = nil;
            if (self.bandsSnapshot) {
                if (self.bandsSnapshot.timedOut) {
                    desc = @"守护进程未响应";
                } else {
                    NSString *targetBid = nil;
                    if ([self.currentFrag hasPrefix:@"bid:"]) {
                        targetBid = [self.currentFrag substringFromIndex:4];
                    } else {
                        for (JPInstalledApp *ia in self.installedApps) {
                            if ([ia.pathFragment isEqualToString:self.currentFrag]) {
                                targetBid = ia.bundleId;
                                break;
                            }
                        }
                    }
                    JPBandsProcess *matchedProc = nil;
                    if (targetBid.length > 0) {
                        matchedProc = [self.bandsSnapshot bestProcessForBundleId:targetBid];
                    }
                    if (matchedProc) {
                        desc = [matchedProc bandDescription];
                    } else {
                        desc = @"未运行";
                    }
                }
            } else {
                desc = @"获取中…";
            }
            cell.detailTextLabel.text = desc;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            return cell;
        } else {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.textLabel.text = @"重新选择 App";
            cell.textLabel.textColor = UIColor.systemBlueColor;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            return cell;
        }
    } else if (indexPath.section == 1) {
        if (indexPath.row == 1) {
            UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.textLabel.text = @"仅保护主进程";
            UISwitch *sw = [UISwitch new];
            sw.on = self.currentMainOnly;
            [sw addTarget:self action:@selector(mainOnlySwitchToggled:) forControlEvents:UIControlEventValueChanged];
            cell.accessoryView = sw;
            return cell;
        }
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;

        self.sliderValLabel = [UILabel new];
        self.sliderValLabel.translatesAutoresizingMaskIntoConstraints = NO;
        self.sliderValLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightMedium];
        self.sliderValLabel.textColor = UIColor.systemBlueColor;
        self.sliderValLabel.textAlignment = NSTextAlignmentCenter;

        self.slider = [UISlider new];
        self.slider.translatesAutoresizingMaskIntoConstraints = NO;
        self.slider.minimumValue = (self.rule.type == JPRuleTypeProtect) ? 30.0f : 0.0f;
        self.slider.maximumValue = (self.rule.type == JPRuleTypeProtect) ? 95.0f : 30.0f;
        self.slider.value = (float)self.currentBand;
        [self.slider addTarget:self action:@selector(sliderMoved:) forControlEvents:UIControlEventValueChanged];

        self.auxTipLabel = [UILabel new];
        self.auxTipLabel.translatesAutoresizingMaskIntoConstraints = NO;
        self.auxTipLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        self.auxTipLabel.textColor = UIColor.systemOrangeColor;
        self.auxTipLabel.numberOfLines = 0;

        [self updateBandDisplay];

        UIButton *minusBtn = [JPExpandHitButton systemButton44];
        minusBtn.translatesAutoresizingMaskIntoConstraints = NO;
        [minusBtn setTitle:@"-1" forState:UIControlStateNormal];
        minusBtn.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
        [minusBtn addTarget:self action:@selector(bandMinusTapped) forControlEvents:UIControlEventTouchUpInside];

        UIButton *plusBtn = [JPExpandHitButton systemButton44];
        plusBtn.translatesAutoresizingMaskIntoConstraints = NO;
        [plusBtn setTitle:@"+1" forState:UIControlStateNormal];
        plusBtn.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
        [plusBtn addTarget:self action:@selector(bandPlusTapped) forControlEvents:UIControlEventTouchUpInside];

        [cell.contentView addSubview:minusBtn];
        [cell.contentView addSubview:self.sliderValLabel];
        [cell.contentView addSubview:plusBtn];
        [cell.contentView addSubview:self.slider];
        [cell.contentView addSubview:self.auxTipLabel];

        [NSLayoutConstraint activateConstraints:@[
            [minusBtn.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:16],
            [minusBtn.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:10],
            [minusBtn.widthAnchor constraintEqualToConstant:44],
            [minusBtn.heightAnchor constraintEqualToConstant:32],

            [plusBtn.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16],
            [plusBtn.centerYAnchor constraintEqualToAnchor:minusBtn.centerYAnchor],
            [plusBtn.widthAnchor constraintEqualToConstant:44],
            [plusBtn.heightAnchor constraintEqualToConstant:32],

            [self.sliderValLabel.centerYAnchor constraintEqualToAnchor:minusBtn.centerYAnchor],
            [self.sliderValLabel.leadingAnchor constraintEqualToAnchor:minusBtn.trailingAnchor constant:8],
            [self.sliderValLabel.trailingAnchor constraintEqualToAnchor:plusBtn.leadingAnchor constant:-8],

            [self.slider.topAnchor constraintEqualToAnchor:minusBtn.bottomAnchor constant:8],
            [self.slider.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:16],
            [self.slider.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16],

            [self.auxTipLabel.topAnchor constraintEqualToAnchor:self.slider.bottomAnchor constant:8],
            [self.auxTipLabel.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:16],
            [self.auxTipLabel.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16],
            [self.auxTipLabel.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-12]
        ]];
        return cell;
    } else {
        UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.textLabel.text = @"删除规则";
        cell.textLabel.textColor = UIColor.systemRedColor;
        cell.textLabel.textAlignment = NSTextAlignmentCenter;
        return cell;
    }
}

- (void)sliderMoved:(UISlider *)slider {
    NSInteger stepped = (NSInteger)lroundf(slider.value);
    NSInteger minBand = (self.rule.type == JPRuleTypeProtect) ? 30 : 0;
    NSInteger maxBand = (self.rule.type == JPRuleTypeProtect) ? 95 : 30;
    if (stepped < minBand) stepped = minBand;
    if (stepped > maxBand) stepped = maxBand;
    self.currentBand = stepped;
    [self updateBandDisplay];
}

- (void)mainOnlySwitchToggled:(UISwitch *)sender {
    self.currentMainOnly = sender.isOn;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 0 && indexPath.row == 2) {
        NSString *targetBid = nil;
        if ([self.currentFrag hasPrefix:@"bid:"]) {
            targetBid = [self.currentFrag substringFromIndex:4];
        } else {
            for (JPInstalledApp *ia in self.installedApps) {
                if ([ia.pathFragment isEqualToString:self.currentFrag]) {
                    targetBid = ia.bundleId;
                    break;
                }
            }
        }
        JPProcessBandsViewController *vc = [JPProcessBandsViewController new];
        vc.targetBundleId = targetBid;
        vc.appName = self.currentDisplayName.length > 0 ? self.currentDisplayName : self.currentFrag;
        vc.snapshot = self.bandsSnapshot;
        [self.navigationController pushViewController:vc animated:YES];
    } else if (indexPath.section == 0 && indexPath.row == 3) {
        [self reselectApp];
    } else if (indexPath.section == 2) {
        [self confirmDelete];
    }
}

@end


#pragma mark - Controllers: Main ViewController


BOOL s_restartInProgress = NO;

JPPidCheckResult JPCheckPidJetpilotd(pid_t pid, int *ppRcOut, int *ppErrnoOut) {
    if (ppRcOut) *ppRcOut = 0;
    if (ppErrnoOut) *ppErrnoOut = 0;
    if (pid <= 0) return JPPidCheckNoMatch;
    char path[PROC_PIDPATHINFO_MAXSIZE];
    memset(path, 0, sizeof(path));
    errno = 0;
    int rc = proc_pidpath(pid, path, sizeof(path));
    int e = (rc <= 0) ? errno : 0;
    if (ppRcOut) *ppRcOut = rc;
    if (ppErrnoOut) *ppErrnoOut = e;
    if (rc <= 0) {
        return (e == ESRCH) ? JPPidCheckNoMatch : JPPidCheckUnknown;
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    return (strcmp(name, "jetpilotd") == 0) ? JPPidCheckMatch : JPPidCheckNoMatch;
}

BOOL JPIsPidJetpilotdEx(pid_t pid, int *ppRcOut, int *ppErrnoOut) {
    return JPCheckPidJetpilotd(pid, ppRcOut, ppErrnoOut) == JPPidCheckMatch;
}

BOOL JPIsPidJetpilotd(pid_t pid) {
    return JPCheckPidJetpilotd(pid, NULL, NULL) == JPPidCheckMatch;
}

BOOL JPWaitForDaemonExit(pid_t pid) {
    if (pid <= 0) return YES;
    for (int attempts = 0; attempts < 300; attempts++) {
        if (JPCheckPidJetpilotd(pid, NULL, NULL) == JPPidCheckNoMatch) {
            return YES;
        }
        // 非 ESRCH/proc_pidpath 失败时（如 mobile 查 root 进程权限未知）不得当作进程已走，
        // 须用 pid 文件判断旧进程退出：旧守护进程退出时仅当 pid 文件里还是自己的 pid 才 unlink，
        // 所以 pid 文件消失或内容变化即说明旧进程已走。
        NSString *curPidStr = [NSString stringWithContentsOfFile:kPidFile encoding:NSUTF8StringEncoding error:nil];
        if (curPidStr == nil) {
            return YES;
        }
        NSString *trimmed = [curPidStr stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (trimmed.length == 0 || trimmed.intValue != pid) {
            return YES;
        }
        usleep(100000);
    }
    return NO;
}

@implementation MainViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"进程优先级";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.navigationController.navigationBar.prefersLargeTitles = YES;

    self.rules = [NSMutableArray array];
    self.killStatsQueue = dispatch_queue_create("com.lili.jetpilot.killstats", DISPATCH_QUEUE_SERIAL);

    NSFileManager *fm = NSFileManager.defaultManager;
    [fm createDirectoryAtPath:kDir withIntermediateDirectories:YES
                   attributes:@{NSFilePosixPermissions: @0755} error:nil];
    if (![fm fileExistsAtPath:kConfig]) {
        JPWriteConfigAndPoke(DefaultConfig(), nil);
    }

    self.installedApps = [JPInstalledApp scanInstalledApps];
    [self loadConfig];

    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithImage:[UIImage systemImageNamed:@"arrow.clockwise"]
                                                                              style:UIBarButtonItemStylePlain
                                                                             target:self
                                                                             action:@selector(refreshStatus)];

    [self setupScrollView];
    [self setupSaveNoticeToast];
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
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(refreshSLCCard)
                                                 name:JPSLCManagerStateDidChangeNotification
                                               object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(refreshJBLaunchdCard)
                                                 name:JPLaunchDaemonStateDidChangeNotification
                                               object:nil];
    [[JPLaunchDaemonManager sharedManager] refreshStatusAsyncWithCompletion:nil];
}

- (void)handleDidBecomeActive {
    [[JPLaunchDaemonManager sharedManager] refreshStatusAsyncWithCompletion:nil];
    if (self.isViewLoaded && self.view.window != nil) {
        [self refreshStatus];
        [self startPollingTimer];
    }
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self loadConfig];
    [self rebuildRulesCards];
    [self refreshStatus];
    [self startPollingTimer];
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

    // 0. 守护进程异常未运行时的红条（默认隐藏，UIStackView 自动收起）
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

    // 1. Status Section
    UILabel *statusHeader = [self createSectionHeader:@"运行状态"];
    self.statusCard = [JPStatusCardView new];
    self.statusCard.userInteractionEnabled = YES;
    UILongPressGestureRecognizer *statusLongPress = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(handleStatusCardLongPress:)];
    statusLongPress.minimumPressDuration = 0.8;
    [self.statusCard addGestureRecognizer:statusLongPress];
    __weak typeof(self) weakSelf = self;
    self.statusCard.onActionToggle = ^{
        [weakSelf toggleDaemon];
    };
    self.statusCard.onTapProtected = ^{
        [weakSelf showProtectedList];
    };
    self.statusCard.onTapKilledStats = ^{
        [weakSelf scrollToKilledStatsCard];
    };

    [self.contentStackView addArrangedSubview:statusHeader];
    [self.contentStackView addArrangedSubview:self.statusCard];

    // 2. Rules Section
    self.rulesSectionHeaderLabel = [self createSectionHeader:@"保护规则"];
    UILabel *rulesNote = [UILabel new];
    rulesNote.translatesAutoresizingMaskIntoConstraints = NO;
    rulesNote.font = [UIFont systemFontOfSize:13 weight:UIFontWeightRegular];
    rulesNote.textColor = UIColor.secondaryLabelColor;
    rulesNote.numberOfLines = 0;
    rulesNote.text = @"数值越大越晚被杀。内存真不够时，所有 App 都可能被杀，包括排第一的。";

    self.rulesStackView = [UIStackView new];
    self.rulesStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.rulesStackView.axis = UILayoutConstraintAxisVertical;
    self.rulesStackView.spacing = 12;

    [self.contentStackView addArrangedSubview:self.rulesSectionHeaderLabel];
    [self.contentStackView addArrangedSubview:rulesNote];
    [self.contentStackView addArrangedSubview:self.rulesStackView];

    // 3. Add Rule Card
    self.addRuleCard = [self createAddRuleCard];
    [self.contentStackView addArrangedSubview:self.addRuleCard];

    // 4. Killed Stats Section（卡片挪到主页最底部，放在「关于」上面）
    self.killedStatsCard = [JPKilledStatsCardView new];
    [self.contentStackView addArrangedSubview:self.killedStatsCard];

    // 5. 自动恢复分区：越狱 LaunchDaemon 托管卡片 + SLC 开机/异常自动拉起卡片（位于「关于」上方）
    UILabel *slcHeader = [self createSectionHeader:@"自动恢复"];
    [self.contentStackView addArrangedSubview:slcHeader];
    self.jbLaunchdCard = [self createJBLaunchdCard];
    [self.contentStackView addArrangedSubview:self.jbLaunchdCard];
    UIView *slcCard = [self createSLCCard];
    [self.contentStackView addArrangedSubview:slcCard];

    UILabel *aboutHeader = [self createSectionHeader:@"关于"];
    [self.contentStackView addArrangedSubview:aboutHeader];
    UIView *aboutCard = [self createAboutCard];
    [self.contentStackView addArrangedSubview:aboutCard];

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


- (UIView *)createJBLaunchdCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIStackView *stack = [UIStackView new];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 8;

    UIStackView *topRow = [UIStackView new];
    topRow.translatesAutoresizingMaskIntoConstraints = NO;
    topRow.axis = UILayoutConstraintAxisHorizontal;
    topRow.alignment = UIStackViewAlignmentCenter;
    topRow.distribution = UIStackViewDistributionEqualSpacing;

    UILabel *titleLabel = [UILabel new];
    titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    titleLabel.textColor = UIColor.labelColor;
    titleLabel.text = @"越狱 LaunchDaemon 托管";

    self.jbLaunchdSwitch = [UISwitch new];
    self.jbLaunchdSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    [self.jbLaunchdSwitch addTarget:self action:@selector(jbLaunchdSwitchChanged:) forControlEvents:UIControlEventValueChanged];

    [topRow addArrangedSubview:titleLabel];
    [topRow addArrangedSubview:self.jbLaunchdSwitch];

    self.jbLaunchdStatusLabel = [UILabel new];
    self.jbLaunchdStatusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.jbLaunchdStatusLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.jbLaunchdStatusLabel.numberOfLines = 0;
    self.jbLaunchdStatusLabel.lineBreakMode = NSLineBreakByWordWrapping;

    self.jbLaunchdSyncButton = [JPExpandHitButton systemButton44];
    self.jbLaunchdSyncButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.jbLaunchdSyncButton setTitle:@"同步升级配置 ›" forState:UIControlStateNormal];
    self.jbLaunchdSyncButton.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
    self.jbLaunchdSyncButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeft;
    [self.jbLaunchdSyncButton addTarget:self action:@selector(jbLaunchdSyncTapped) forControlEvents:UIControlEventTouchUpInside];
    NSLayoutConstraint *jbSyncMinH = [self.jbLaunchdSyncButton.heightAnchor constraintGreaterThanOrEqualToConstant:44];
    jbSyncMinH.priority = 999;
    jbSyncMinH.active = YES;

    [stack addArrangedSubview:topRow];
    [stack addArrangedSubview:self.jbLaunchdStatusLabel];
    [stack addArrangedSubview:self.jbLaunchdSyncButton];
    [card addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:card.topAnchor constant:12],
        [stack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:14],
        [stack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-14],
        [stack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-12]
    ]];

    self.jbLaunchdCard = card;
    [self refreshJBLaunchdCard];
    return card;
}

- (void)refreshJBLaunchdCard {
    if (!self.jbLaunchdCard || !self.jbLaunchdSwitch) return;
    JPJBLaunchdSnapshot *snap = [[JPLaunchDaemonManager sharedManager] cachedSnapshot];
    if (snap.envState == JPJBEnvNone) {
        self.jbLaunchdCard.hidden = YES;
        return;
    }

    self.jbLaunchdCard.hidden = NO;
    if (snap.envState == JPJBEnvInactive) {
        self.jbLaunchdSwitch.enabled = NO;
        BOOL installed = (snap.plistState != JPJBPlistNotInstalled);
        if (self.jbLaunchdSwitch.isOn != installed) {
            [self.jbLaunchdSwitch setOn:installed animated:NO];
        }
        self.jbLaunchdStatusLabel.text = @"已检测到越狱目录，当前处于未越狱态 · 已回落 TrollStore 手动启停与 SLC 兜底";
        self.jbLaunchdStatusLabel.textColor = UIColor.systemOrangeColor;
        self.jbLaunchdSyncButton.hidden = YES;
        return;
    }

    self.jbLaunchdSwitch.enabled = !self.jbOpInProgress;
    BOOL isOn = (snap.plistState != JPJBPlistNotInstalled);
    if (!self.jbOpInProgress && self.jbLaunchdSwitch.isOn != isOn) {
        [self.jbLaunchdSwitch setOn:isOn animated:NO];
    }

    BOOL needSync = (snap.plistState == JPJBPlistStalePath || snap.plistState == JPJBPlistCorrupt);
    self.jbLaunchdSyncButton.hidden = !needSync;
    self.jbLaunchdSyncButton.enabled = !self.jbOpInProgress;

    if (self.jbOpInProgress) {
        self.jbLaunchdStatusLabel.text = @"正在操作 LaunchDaemon 配置，请稍候…";
        self.jbLaunchdStatusLabel.textColor = UIColor.secondaryLabelColor;
    } else if (snap.plistState == JPJBPlistNotInstalled) {
        self.jbLaunchdStatusLabel.text = @"未启用 · 开启后越狱激活自动驻留，异常退出 5 秒内自动拉回，零进程注入";
        self.jbLaunchdStatusLabel.textColor = UIColor.secondaryLabelColor;
    } else if (snap.plistState == JPJBPlistStalePath) {
        self.jbLaunchdStatusLabel.text = @"检测到应用升级后路径已变更 · 请点击下方「同步升级配置」更新 LaunchDaemon";
        self.jbLaunchdStatusLabel.textColor = UIColor.systemOrangeColor;
    } else if (snap.plistState == JPJBPlistCorrupt) {
        self.jbLaunchdStatusLabel.text = @"LaunchDaemon 配置文件异常 · 请点击下方「同步升级配置」修复";
        self.jbLaunchdStatusLabel.textColor = UIColor.systemRedColor;
    } else if (snap.jobLoaded) {
        self.jbLaunchdStatusLabel.text = @"已托管运行中 · 越狱激活自动在岗，异常退出由 launchd 自动拉回";
        self.jbLaunchdStatusLabel.textColor = UIColor.systemGreenColor;
    } else {
        self.jbLaunchdStatusLabel.text = @"已安装配置（当前手动已停）· 点击上方「启动」后立即恢复 launchd 托管";
        self.jbLaunchdStatusLabel.textColor = UIColor.secondaryLabelColor;
    }
}

- (void)jbLaunchdSwitchChanged:(UISwitch *)sender {
    if (self.jbOpInProgress) return;
    if (sender.isOn) {
        self.jbOpInProgress = YES;
        [self refreshJBLaunchdCard];
        __weak typeof(self) weakSelf = self;
        [[JPLaunchDaemonManager sharedManager] installOrSyncAndStart:YES completion:^(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot) {
            (void)snapshot;
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf.jbOpInProgress = NO;
            if (ok) {
                strongSelf.lastSpawnTime = CFAbsoluteTimeGetCurrent();
            } else {
                [strongSelf.jbLaunchdSwitch setOn:NO animated:YES];
                UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"启用 LaunchDaemon 失败"
                                                                               message:(errorMessage ?: @"未知错误")
                                                                        preferredStyle:UIAlertControllerStyleAlert];
                [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
                [strongSelf presentViewController:alert animated:YES completion:nil];
            }
            [strongSelf refreshStatus];
        }];
    } else {
        __weak typeof(self) weakSelf = self;
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"关闭越狱 LaunchDaemon 托管"
                                                                       message:@"将执行 bootout 并删除 LaunchDaemon 配置；守护进程将停止，所有规则不受影响，之后可随时点上方「启动」以 TrollStore 模式运行。"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:^(UIAlertAction * _Nonnull action) {
            (void)action;
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            [strongSelf.jbLaunchdSwitch setOn:YES animated:YES];
            [strongSelf refreshJBLaunchdCard];
        }]];
        [alert addAction:[UIAlertAction actionWithTitle:@"卸载并停止" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
            (void)action;
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf.jbOpInProgress = YES;
            [strongSelf refreshJBLaunchdCard];
            [[JPLaunchDaemonManager sharedManager] uninstallWithCompletion:^(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot) {
                (void)snapshot;
                __strong typeof(weakSelf) innerSelf = weakSelf;
                if (!innerSelf) return;
                innerSelf.jbOpInProgress = NO;
                if (!ok) {
                    [innerSelf.jbLaunchdSwitch setOn:YES animated:YES];
                    UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"卸载失败"
                                                                                      message:(errorMessage ?: @"未知错误")
                                                                               preferredStyle:UIAlertControllerStyleAlert];
                    [errAlert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
                    [innerSelf presentViewController:errAlert animated:YES completion:nil];
                }
                [innerSelf refreshStatus];
            }];
        }]];
        [self presentViewController:alert animated:YES completion:nil];
    }
}

- (void)jbLaunchdSyncTapped {
    if (self.jbOpInProgress) return;
    BOOL wantStart = ([self daemonState] != JPDaemonStateStopped);
    self.jbOpInProgress = YES;
    [self refreshJBLaunchdCard];
    __weak typeof(self) weakSelf = self;
    [[JPLaunchDaemonManager sharedManager] installOrSyncAndStart:wantStart completion:^(BOOL ok, NSString *errorMessage, JPJBLaunchdSnapshot *snapshot) {
        (void)snapshot;
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        strongSelf.jbOpInProgress = NO;
        if (ok) {
            if (wantStart) {
                strongSelf.lastSpawnTime = CFAbsoluteTimeGetCurrent();
            }
        } else {
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"同步升级配置失败"
                                                                           message:(errorMessage ?: @"未知错误")
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:alert animated:YES completion:nil];
        }
        [strongSelf refreshStatus];
    }];
}

- (UIView *)createSLCCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIStackView *stack = [UIStackView new];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 8;

    UIStackView *topRow = [UIStackView new];
    topRow.translatesAutoresizingMaskIntoConstraints = NO;
    topRow.axis = UILayoutConstraintAxisHorizontal;
    topRow.alignment = UIStackViewAlignmentCenter;
    topRow.distribution = UIStackViewDistributionEqualSpacing;

    UILabel *titleLabel = [UILabel new];
    titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    titleLabel.textColor = UIColor.labelColor;
    titleLabel.text = @"开机 / 异常自动拉起";

    self.slcSwitch = [UISwitch new];
    self.slcSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    [self.slcSwitch addTarget:self action:@selector(slcSwitchChanged:) forControlEvents:UIControlEventValueChanged];

    [topRow addArrangedSubview:titleLabel];
    [topRow addArrangedSubview:self.slcSwitch];

    self.slcStatusLabel = [UILabel new];
    self.slcStatusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.slcStatusLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
    self.slcStatusLabel.numberOfLines = 0;

    self.slcSettingsButton = [JPExpandHitButton systemButton44];
    self.slcSettingsButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.slcSettingsButton setTitle:@"前往系统设置开启「始终」定位 ›" forState:UIControlStateNormal];
    self.slcSettingsButton.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
    self.slcSettingsButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeft;
    [self.slcSettingsButton addTarget:self action:@selector(openSLCSettings) forControlEvents:UIControlEventTouchUpInside];
    NSLayoutConstraint *slcBtnMinH = [self.slcSettingsButton.heightAnchor constraintGreaterThanOrEqualToConstant:44];
    slcBtnMinH.priority = 999;
    slcBtnMinH.active = YES;

    [stack addArrangedSubview:topRow];
    [stack addArrangedSubview:self.slcStatusLabel];
    [stack addArrangedSubview:self.slcSettingsButton];
    [card addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:card.topAnchor constant:12],
        [stack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:14],
        [stack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-14],
        [stack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-12]
    ]];

    [self refreshSLCCard];
    return card;
}

- (void)refreshSLCCard {
    if (!self.slcSwitch) return;
    JPSLCManager *mgr = [JPSLCManager sharedManager];
    BOOL enabled = [mgr isEnabled];
    if (self.slcSwitch.isOn != enabled) {
        [self.slcSwitch setOn:enabled animated:NO];
    }
    self.slcStatusLabel.text = [mgr statusSummaryText];
    self.slcStatusLabel.textColor = [mgr statusSummaryColor];
    self.slcSettingsButton.hidden = ![mgr needsAlwaysPermissionPrompt];
}

- (void)slcSwitchChanged:(UISwitch *)sender {
    __weak typeof(self) weakSelf = self;
    [[JPSLCManager sharedManager] setEnabled:sender.isOn fromViewController:self completion:^(BOOL effectiveEnabled) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        if (strongSelf.slcSwitch.isOn != effectiveEnabled) {
            [strongSelf.slcSwitch setOn:effectiveEnabled animated:YES];
        }
        [strongSelf refreshSLCCard];
    }];
}

- (void)openSLCSettings {
    [[JPSLCManager sharedManager] openSystemSettings];
}

- (UIView *)createAboutCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    card.layer.cornerRadius = 14;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.clipsToBounds = YES;

    UIStackView *stack = [UIStackView new];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 0;
    stack.alignment = UIStackViewAlignmentFill;

    UILabel *versionLabel = [UILabel new];
    versionLabel.translatesAutoresizingMaskIntoConstraints = NO;
    versionLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    versionLabel.textColor = UIColor.labelColor;
    NSString *version = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"";
    NSString *build = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleVersion"] ?: @"";
    NSString *commit = [NSString stringWithUTF8String:JP_COMMIT] ?: @"dev";
    if (build.length > 0) {
        versionLabel.text = [NSString stringWithFormat:@"JetPilot v%@ (%@) · %@", version, build, commit];
    } else {
        versionLabel.text = [NSString stringWithFormat:@"JetPilot v%@ · %@", version, commit];
    }

    UIButton *repoButton = [JPExpandHitButton systemButton44];
    repoButton.translatesAutoresizingMaskIntoConstraints = NO;
    [repoButton setTitle:@"开源仓库：github.com/csjoyxy/jetpilot" forState:UIControlStateNormal];
    [repoButton setTitleColor:UIColor.systemBlueColor forState:UIControlStateNormal];
    repoButton.titleLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
    repoButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeft;
    [repoButton addTarget:self action:@selector(openGitHubRepo) forControlEvents:UIControlEventTouchUpInside];

    UIButton *logButton = [JPExpandHitButton systemButton44];
    logButton.translatesAutoresizingMaskIntoConstraints = NO;
    [logButton setTitle:@"调试日志 ›" forState:UIControlStateNormal];
    logButton.titleLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
    logButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeft;
    [logButton addTarget:self action:@selector(openLogViewer) forControlEvents:UIControlEventTouchUpInside];

    [stack addArrangedSubview:versionLabel];
    [stack addArrangedSubview:repoButton];
    [stack addArrangedSubview:logButton];
    [stack setCustomSpacing:4 afterView:versionLabel];
    [card addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [repoButton.heightAnchor constraintGreaterThanOrEqualToConstant:44],
        [logButton.heightAnchor constraintGreaterThanOrEqualToConstant:44],
        [stack.topAnchor constraintEqualToAnchor:card.topAnchor constant:12],
        [stack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:12],
        [stack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-12],
        [stack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-6]
    ]];

    return card;
}

- (void)openGitHubRepo {
    [[UIApplication sharedApplication] openURL:[NSURL URLWithString:@"https://github.com/csjoyxy/jetpilot"] options:@{} completionHandler:nil];
}

- (void)openLogViewer {
    JPLogViewController *vc = [JPLogViewController new];
    vc.logLevel = self.logLevel.length > 0 ? self.logLevel : @"info";
    __weak typeof(self) weakSelf = self;
    __weak typeof(vc) weakVC = vc;
    vc.onLogLevelChanged = ^(NSString *newLevel) {
        NSString *oldLevel = weakSelf.logLevel;
        weakSelf.logLevel = newLevel;
        NSError *err = nil;
        if (![weakSelf saveConfigWithError:&err]) {
            weakSelf.logLevel = oldLevel;
            weakVC.logLevel = oldLevel;
            [weakVC updateLevelMenu];
            UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"保存失败"
                                                                           message:[NSString stringWithFormat:@"日志等级保存失败：%@", err.localizedDescription ?: @"写入错误"]
                                                                    preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [weakVC presentViewController:alert animated:YES completion:nil];
        }
    };
    if (self.navigationController) {
        [self.navigationController pushViewController:vc animated:YES];
    } else {
        UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:vc];
        vc.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"关闭"
                                                                               style:UIBarButtonItemStylePlain
                                                                              target:self
                                                                              action:@selector(dismissPresentedController)];
        [self presentViewController:nav animated:YES completion:nil];
    }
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

- (NSString *)resolveDisplayNameForFragment:(NSString *)frag {
    return ResolveDisplayNameHelper(frag, self.installedApps);
}

- (void)evaluateRuleConflict:(JPRule *)r {
    if (![r.pathFragment hasPrefix:@"bid:"]) {
        NSMutableArray<NSString *> *matching = [NSMutableArray array];
        for (JPInstalledApp *app in self.installedApps) {
            if ([app.pathFragment isEqualToString:r.pathFragment]) {
                [matching addObject:app.displayName];
            }
        }
        if (matching.count >= 2) {
            r.isConflict = YES;
            r.conflictAppNames = [matching copy];
        } else {
            r.isConflict = NO;
            r.conflictAppNames = nil;
        }
    } else {
        r.isConflict = NO;
        r.conflictAppNames = nil;
    }
}

/* 与 src/jetpilotd.c load_config() 对齐：纯十进制全匹配且拒绝 strtol ERANGE 溢出 */
static BOOL JPParseStrictDecimalBand(NSString *tok, NSInteger *outVal) {
    if (tok.length == 0) return NO;
    NSScanner *sc = [NSScanner scannerWithString:tok];
    sc.charactersToBeSkipped = nil;
    NSInteger v = 0;
    if (![sc scanInteger:&v] || ![sc isAtEnd]) return NO;
    const char *s = tok.UTF8String;
    if (!s || s[0] == '\0') return NO;
    errno = 0;
    char *end = NULL;
    long lv = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') return NO;
    if (outVal) *outVal = (NSInteger)lv;
    return YES;
}

- (void)loadConfig {
    [self.rules removeAllObjects];
    self.configExtraLines = [NSMutableArray array];
    self.logLevel = @"info";
    self.configReadFailed = NO;

    NSFileManager *fm = NSFileManager.defaultManager;
    NSError *err = nil;
    NSString *content = nil;
    if (![fm fileExistsAtPath:kConfig]) {
        content = DefaultConfig();
        JPWriteConfigAndPoke(content, nil);
    } else {
        content = [NSString stringWithContentsOfFile:kConfig encoding:NSUTF8StringEncoding error:&err];
        if (!content) {
            self.configReadFailed = YES;
            return;
        }
        if (content.length == 0) {
            content = DefaultConfig();
            JPWriteConfigAndPoke(content, nil);
        }
    }

    NSArray<NSString *> *lines = [content componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
    for (NSString *rawLine in lines) {
        NSString *line = [rawLine stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if (line.length == 0 || [line hasPrefix:@"#"]) continue;

        NSArray<NSString *> *tokens = [line componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        NSMutableArray<NSString *> *cleanTokens = [NSMutableArray array];
        for (NSString *t in tokens) {
            if (t.length > 0) [cleanTokens addObject:t];
        }
        if (cleanTokens.count == 0) continue;

        NSString *verb = cleanTokens[0];
        if ([verb isEqualToString:@"protect"]) {
            if (cleanTokens.count < 2) continue;
            NSString *frag = cleanTokens[1];
            if ([frag hasPrefix:@"#"]) continue;
            NSInteger band = 90;
            BOOL hasBand = NO;
            BOOL mainOnly = NO;
            for (NSUInteger ti = 2; ti < cleanTokens.count; ti++) {
                NSString *tok = cleanTokens[ti];
                if ([tok hasPrefix:@"#"]) break;
                if (!hasBand) {
                    NSInteger v = 0;
                    if (JPParseStrictDecimalBand(tok, &v)) {
                        band = v;
                        hasBand = YES;
                        continue;
                    }
                }
                if ([tok isEqualToString:@"mainonly=1"]) {
                    mainOnly = YES;
                } else if ([tok isEqualToString:@"mainonly=0"]) {
                    mainOnly = NO;
                }
            }
            if (!hasBand || band <= 0) band = 90;
            if (band < 30) band = 30;
            if (band > 95) band = 95;

            JPRule *r = [JPRule new];
            r.type = JPRuleTypeProtect;
            r.pathFragment = frag;
            r.targetBand = band;
            r.mainOnly = mainOnly;
            r.displayName = [self resolveDisplayNameForFragment:frag];
            [self evaluateRuleConflict:r];
            [self.rules addObject:r];
        } else if ([verb isEqualToString:@"demote"]) {
            if (cleanTokens.count < 2) continue;
            NSString *frag = cleanTokens[1];
            if ([frag hasPrefix:@"#"]) continue;
            NSInteger band = 30;
            if (cleanTokens.count >= 3 && ![cleanTokens[2] hasPrefix:@"#"]) {
                NSInteger v = 30;
                if (JPParseStrictDecimalBand(cleanTokens[2], &v)) {
                    band = v;
                }
            }
            if (band < 0) band = 0;
            if (band > 30) band = 30;

            JPRule *r = [JPRule new];
            r.type = JPRuleTypeDemote;
            r.pathFragment = frag;
            r.targetBand = band;
            r.displayName = [self resolveDisplayNameForFragment:frag];
            [self evaluateRuleConflict:r];
            [self.rules addObject:r];
        } else if ([verb isEqualToString:@"loglevel"]) {
            if (cleanTokens.count >= 2) {
                NSString *val = cleanTokens[1].lowercaseString;
                if ([val isEqualToString:@"off"]) {
                    self.logLevel = @"off";
                } else if ([val isEqualToString:@"error"] || [val isEqualToString:@"err"]) {
                    self.logLevel = @"error";
                } else if ([val isEqualToString:@"warning"] || [val isEqualToString:@"warn"] || [val isEqualToString:@"1"]) {
                    self.logLevel = @"warning";
                } else if ([val isEqualToString:@"info"] || [val isEqualToString:@"2"]) {
                    self.logLevel = @"info";
                } else if ([val isEqualToString:@"debug"] || [val isEqualToString:@"3"]) {
                    self.logLevel = @"debug";
                } else {
                    self.logLevel = @"info";
                }
            } else {
                self.logLevel = @"info";
            }
        } else {
            [self.configExtraLines addObject:rawLine];
        }
    }
}

- (BOOL)saveConfigWithError:(NSError **)errorOut {
    if (self.configReadFailed) {
        if (errorOut) {
            *errorOut = [NSError errorWithDomain:@"JetPilot"
                                            code:1001
                                        userInfo:@{NSLocalizedDescriptionKey: @"config.txt 读取失败，已禁止写入以保护原文件"}];
        }
        JPAppLog(@"CFG_SAVE fail file=config.txt code=%ld", (long)1001);
        return NO;
    }
    NSMutableString *outStr = [NSMutableString string];
    [outStr appendString:@"# JetPilot 规则（iOS 16 档位：后台 30，前台 100）\n"];
    [outStr appendString:@"# protect <路径片段> <档位，最高 95>\n"];
    [outStr appendString:@"# demote  <路径片段> [档位] （降到指定档位，默认 30）\n"];

    NSString *lvl = self.logLevel.length > 0 ? self.logLevel : @"info";
    [outStr appendFormat:@"loglevel %@\n", lvl];

    for (JPRule *r in self.rules) {
        if (r.type == JPRuleTypeProtect) {
            NSInteger band = r.targetBand;
            if (band < 30) band = 30;
            if (band > 95) band = 95;
            if (r.mainOnly) {
                [outStr appendFormat:@"protect %@ %ld mainonly=1\n", r.pathFragment, (long)band];
            } else {
                [outStr appendFormat:@"protect %@ %ld\n", r.pathFragment, (long)band];
            }
        } else if (r.type == JPRuleTypeDemote) {
            NSInteger band = r.targetBand;
            if (band < 0) band = 0;
            if (band > 30) band = 30;
            [outStr appendFormat:@"demote %@ %ld\n", r.pathFragment, (long)band];
        }
    }

    for (NSString *extra in self.configExtraLines) {
        [outStr appendFormat:@"%@\n", extra];
    }

    NSError *err = nil;
    BOOL ok = JPWriteConfigAndPoke(outStr, &err);
    if (errorOut) *errorOut = err;
    if (ok) {
        [self showSaveNotice];
    } else {
        JPAppLog(@"CFG_SAVE fail file=config.txt code=%ld", (long)err.code);
    }
    return ok;
}

- (void)saveConfig {
    [self saveConfigWithError:nil];
}

- (void)checkAndMigrateLegacyRulesIfNeeded:(JPStatusInfo *)status {
    // 必改 3-1: installedApps 没加载完时先尝试补扫；若仍为空则直接返回，且不置位本次尝试
    if (self.installedApps.count == 0) {
        self.installedApps = [JPInstalledApp scanInstalledApps];
        if (self.installedApps.count > 0) {
            for (JPRule *r in self.rules) {
                [self evaluateRuleConflict:r];
            }
            [self rebuildRulesCards];
        }
    }
    if (self.installedApps.count == 0) return;

    NSFileManager *fm = NSFileManager.defaultManager;
    // 必改 3-4: 撤销持久化标记检查，若用户此前撤销过则不再自动迁移
    if ([fm fileExistsAtPath:kMigrationDeclined]) return;

    if (!status.bidSupport || [self daemonState] != JPDaemonStateRunning) return;
    if (self.migrationAttemptedThisSession) return;
    self.migrationAttemptedThisSession = YES;

    // 先检查是否有可迁移规则，不提前污染 self.rules 内存
    NSMutableArray<NSString *> *migratedNames = [NSMutableArray array];
    NSInteger conflictCount = 0;
    BOOL hasChanges = NO;

    for (JPRule *r in self.rules) {
        if ([r.pathFragment hasPrefix:@"bid:"]) {
            continue; // 已是 bid 的跳过
        }
        NSMutableArray<JPInstalledApp *> *matches = [NSMutableArray array];
        for (JPInstalledApp *app in self.installedApps) {
            if ([app.pathFragment isEqualToString:r.pathFragment]) {
                [matches addObject:app];
            }
        }
        if (matches.count == 1) {
            JPInstalledApp *app = matches.firstObject;
            if (app.bundleId.length > 0) {
                [migratedNames addObject:app.displayName];
                hasChanges = YES;
            }
        } else if (matches.count >= 2) {
            conflictCount++;
        }
    }

    if (!hasChanges) {
        return;
    }

    // 终审: 每次迁移前都覆盖备份，备份含义为"本次迁移之前"，撤销永远只撤这一次
    NSError *backupErr = nil;
    NSString *configContent = [NSString stringWithContentsOfFile:kConfig encoding:NSUTF8StringEncoding error:&backupErr];
    if (!configContent || ![configContent writeToFile:kConfigBackup atomically:YES encoding:NSUTF8StringEncoding error:&backupErr]) {
        NSLog(@"[JetPilot] 规则备份失败，取消迁移: %@", backupErr);
        return;
    }

    // 备份成功后再修改规则对象
    for (JPRule *r in self.rules) {
        if ([r.pathFragment hasPrefix:@"bid:"]) continue;

        NSMutableArray<JPInstalledApp *> *matches = [NSMutableArray array];
        for (JPInstalledApp *app in self.installedApps) {
            if ([app.pathFragment isEqualToString:r.pathFragment]) {
                [matches addObject:app];
            }
        }
        if (matches.count == 1) {
            JPInstalledApp *app = matches.firstObject;
            if (app.bundleId.length > 0) {
                r.pathFragment = [NSString stringWithFormat:@"bid:%@", app.bundleId];
                r.displayName = app.displayName;
                r.isConflict = NO;
                r.conflictAppNames = nil;
            }
        } else if (matches.count >= 2) {
            r.isConflict = YES;
            r.conflictAppNames = [matches valueForKey:@"displayName"];
        }
    }

    NSError *saveErr = nil;
    if (![self saveConfigWithError:&saveErr]) {
        [self loadConfig];
        [self rebuildRulesCards];
        UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"规则升级失败"
                                                                          message:[NSString stringWithFormat:@"规则升级失败，已保持原样：%@", saveErr ? saveErr.localizedDescription : @"写入错误"]
                                                                   preferredStyle:UIAlertControllerStyleAlert];
        [errAlert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:errAlert animated:YES completion:nil];
        return;
    }

    [self rebuildRulesCards];

    NSString *msg;
    NSString *namesStr = [migratedNames componentsJoinedByString:@"、"];
    if (conflictCount > 0) {
        msg = [NSString stringWithFormat:@"已把 %lu 条规则升级为按 App 识别，更准确：%@。另有 %ld 条会同时命中多个 App，需要你重新选择。",
               (unsigned long)migratedNames.count, namesStr, (long)conflictCount];
    } else {
        msg = [NSString stringWithFormat:@"已把 %lu 条规则升级为按 App 识别，更准确：%@。",
               (unsigned long)migratedNames.count, namesStr];
    }

    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"规则升级提示"
                                                                   message:msg
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];

    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"撤销" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        NSFileManager *fileMgr = NSFileManager.defaultManager;
        if (![fileMgr fileExistsAtPath:kConfigBackup]) {
            UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"撤销失败"
                                                                              message:@"未找到备份文件，无法撤销。"
                                                                       preferredStyle:UIAlertControllerStyleAlert];
            [errAlert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:errAlert animated:YES completion:nil];
            return;
        }

        // 必改 3-3: 撤销原子化，读取备份写回，失败弹窗且保持现状
        NSError *readErr = nil;
        NSString *backupContent = [NSString stringWithContentsOfFile:kConfigBackup encoding:NSUTF8StringEncoding error:&readErr];
        NSError *writeErr = nil;
        BOOL ok = NO;
        if (backupContent) {
            ok = JPWriteConfigAndPoke(backupContent, &writeErr);
        }
        if (!ok) {
            UIAlertController *errAlert = [UIAlertController alertControllerWithTitle:@"撤销失败"
                                                                              message:[NSString stringWithFormat:@"恢复规则备份失败，规则文件保持不变：%@", writeErr ? writeErr.localizedDescription : (readErr ? readErr.localizedDescription : @"未知错误")]
                                                                       preferredStyle:UIAlertControllerStyleAlert];
            [errAlert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:errAlert animated:YES completion:nil];
            return;
        }

        // 必改 3-4: 撤销成功后写入持久标记，下次打开不再自动迁移
        [@"declined" writeToFile:kMigrationDeclined atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [strongSelf loadConfig];
        [strongSelf rebuildRulesCards];
        [strongSelf showSaveNotice];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)rebuildRulesCards {
    for (UIView *v in self.rulesStackView.arrangedSubviews) {
        [self.rulesStackView removeArrangedSubview:v];
        [v removeFromSuperview];
    }

    // Mark duplicates and conflictWithDemote
    NSMutableSet<NSString *> *seenProtect = [NSMutableSet set];
    NSMutableSet<NSString *> *seenDemote = [NSMutableSet set];
    for (JPRule *r in self.rules) {
        r.isDuplicate = NO;
        r.isConflictWithDemote = NO;
        NSString *key = r.pathFragment ?: @"";
        if (r.type == JPRuleTypeProtect) {
            if ([seenProtect containsObject:key]) {
                r.isDuplicate = YES;
            } else {
                [seenProtect addObject:key];
            }
            if ([seenDemote containsObject:key]) {
                r.isConflictWithDemote = YES;
            }
        } else {
            if ([seenDemote containsObject:key]) {
                r.isDuplicate = YES;
            } else {
                [seenDemote addObject:key];
            }
            if ([seenProtect containsObject:key]) {
                r.isConflictWithDemote = YES;
            }
        }
    }

    NSMutableArray<JPRule *> *protectRules = [NSMutableArray array];
    NSMutableArray<JPRule *> *demoteRules = [NSMutableArray array];
    for (JPRule *r in self.rules) {
        if (r.type == JPRuleTypeProtect) [protectRules addObject:r];
        else [demoteRules addObject:r];
    }

    [protectRules sortUsingComparator:^NSComparisonResult(JPRule *a, JPRule *b) {
        if (a.targetBand > b.targetBand) return NSOrderedAscending;
        if (a.targetBand < b.targetBand) return NSOrderedDescending;
        return [a.displayName localizedStandardCompare:b.displayName];
    }];

    NSCountedSet *bandCounts = [NSCountedSet new];
    for (JPRule *r in protectRules) {
        [bandCounts addObject:@(r.targetBand)];
    }
    for (JPRule *r in protectRules) {
        r.hasSameBand = ([bandCounts countForObject:@(r.targetBand)] > 1);
    }

    if (self.configReadFailed) {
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
        badge.text = @"配置文件读取失败 (config.txt)";
        [errCard addSubview:badge];

        UILabel *tip = [UILabel new];
        tip.translatesAutoresizingMaskIntoConstraints = NO;
        tip.font = [UIFont systemFontOfSize:12 weight:UIFontWeightRegular];
        tip.textColor = UIColor.secondaryLabelColor;
        tip.numberOfLines = 0;
        tip.text = @"文件存在但编码非 UTF-8 或无法读取。已禁止写入以保护原文件，请修复后重新打开本页面。";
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
        self.rulesSectionHeaderLabel.text = @"保护规则 (读取失败)";
        self.addRuleCard.alpha = 0.5;
        self.addRuleCard.userInteractionEnabled = NO;
        return;
    }
    self.addRuleCard.alpha = 1.0;
    self.addRuleCard.userInteractionEnabled = YES;

    if (self.rules.count == 0) {
        UIView *emptyCard = [UIView new];
        emptyCard.translatesAutoresizingMaskIntoConstraints = NO;
        emptyCard.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
        emptyCard.layer.cornerRadius = 14;
        emptyCard.layer.cornerCurve = kCACornerCurveContinuous;

        UILabel *emptyLabel = [UILabel new];
        emptyLabel.translatesAutoresizingMaskIntoConstraints = NO;
        emptyLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightRegular];
        emptyLabel.textColor = UIColor.secondaryLabelColor;
        emptyLabel.text = @"暂无规则，点击下方「添加规则」进行配置";
        emptyLabel.textAlignment = NSTextAlignmentCenter;
        [emptyCard addSubview:emptyLabel];

        [NSLayoutConstraint activateConstraints:@[
            [emptyLabel.centerXAnchor constraintEqualToAnchor:emptyCard.centerXAnchor],
            [emptyLabel.centerYAnchor constraintEqualToAnchor:emptyCard.centerYAnchor],
            [emptyCard.heightAnchor constraintEqualToConstant:64]
        ]];
        [self.rulesStackView addArrangedSubview:emptyCard];
    } else {
        JPStatusInfo *st = self.lastLoadedStatus ?: [JPStatusInfo loadCurrentStatus];
        BOOL isRunning = ([self daemonState] == JPDaemonStateRunning);

        for (JPRule *rule in protectRules) {
            JPRuleCardView *card = [[JPRuleCardView alloc] initWithRule:rule delegate:self installedApps:self.installedApps];
            [card updateStatusWithInfo:st daemonRunning:isRunning];
            [self.rulesStackView addArrangedSubview:card];
        }

        if (demoteRules.count > 0) {
            UILabel *demoteHeader = [self createSectionHeader:@"降级规则"];
            [self.rulesStackView addArrangedSubview:demoteHeader];
            for (JPRule *rule in demoteRules) {
                JPRuleCardView *card = [[JPRuleCardView alloc] initWithRule:rule delegate:self installedApps:self.installedApps];
                [card updateStatusWithInfo:st daemonRunning:isRunning];
                [self.rulesStackView addArrangedSubview:card];
            }
        }
    }

    self.rulesSectionHeaderLabel.text = [NSString stringWithFormat:@"保护规则 (%lu)", (unsigned long)self.rules.count];
    if (self.killedStatsCard) {
        [self refreshKilledStatsIfNeeded:YES];
    }
}

#pragma mark - Daemon Control

- (JPDaemonState)daemonState {
    return [JPDaemonManager daemonStateWithLastSpawnTime:self.lastSpawnTime];
}

- (BOOL)isDaemonRunning {
    return [self daemonState] == JPDaemonStateRunning;
}

- (void)toggleDaemon {
    if ([self daemonState] == JPDaemonStateRunning) {
        [self stopDaemon];
    } else {
        [self startDaemon];
    }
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

        [strongSelf stopDaemon];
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

- (void)handleStatusCardLongPress:(UILongPressGestureRecognizer *)gesture {
    if (gesture.state != UIGestureRecognizerStateBegan) return;
    [JPDaemonManager runProbeDiagnosticsFromViewController:self];
}

- (void)startDaemon {
    if ([self daemonState] == JPDaemonStateRunning) {
        [self restartDaemon];
        return;
    }
    if ([self daemonState] == JPDaemonStateDead)
        [NSFileManager.defaultManager removeItemAtPath:kPidFile error:nil];
    [self saveConfig];
    CFAbsoluteTime t = 0;
    int rc = [JPDaemonManager startDaemonWithLastSpawnTime:&t];
    if (rc == 0) self.lastSpawnTime = t;

    if (rc != 0) {
        [JPDaemonManager handleSpawnFailure:rc fromViewController:self];
    }
    [self refreshStatus];
}

- (void)stopDaemon {
    [JPDaemonManager stopDaemon];
    [self refreshStatus];
}

- (void)scrollToKilledStatsCard {
    if (!self.killedStatsCard) return;
    CGRect rect = [self.contentStackView convertRect:self.killedStatsCard.bounds fromView:self.killedStatsCard];
    rect.origin.y += 12; // 算上 contentStackView 顶部 12pt 偏移，卡片底边完整露出 (P8)
    [self.scrollView scrollRectToVisible:rect animated:YES];
}

- (void)refreshKilledStatsIfNeeded:(BOOL)force {
    if (!self.killedStatsCard) return;

    NSCalendar *cal = [NSCalendar currentCalendar];
    NSDateComponents *dc = [cal components:(NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay)
                                  fromDate:[NSDate date]];
    NSString *day = [NSString stringWithFormat:@"%ld-%02ld-%02ld",
                     (long)dc.year, (long)dc.month, (long)dc.day];
    NSArray *files = [[NSFileManager.defaultManager contentsOfDirectoryAtPath:kCrashReporterDir error:nil]
        filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"SELF BEGINSWITH 'JetsamEvent-'"]];
    NSString *newest = [[files sortedArrayUsingSelector:@selector(compare:)] lastObject] ?: @"";
    NSString *sig = [NSString stringWithFormat:@"%@|%lu|%@|%lu", day,
                     (unsigned long)files.count, newest, (unsigned long)self.rules.count];
    if (!force && [sig isEqualToString:self.killStatsLastSig]) return;

    self.killStatsLastSig = sig;
    self.killStatsGeneration++;
    NSInteger gen = self.killStatsGeneration;
    NSArray *rulesCopy = [self.rules copy];
    NSArray *appsCopy = [self.installedApps copy];
    __weak typeof(self) weakSelf = self;
    dispatch_async(self.killStatsQueue, ^{
        JPKilledStatsInfo *stats = [JPKilledStatsInfo loadStatsForRules:rulesCopy installedApps:appsCopy];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf || strongSelf.killStatsGeneration != gen) return;
            [strongSelf.killedStatsCard updateWithStats:stats];
            [strongSelf.statusCard updateKilledCount:stats.totalKills available:stats.available];
        });
    });
}

- (BOOL)hasBidRules {
    for (JPRule *r in self.rules) {
        if ([r.pathFragment hasPrefix:@"bid:"]) return YES;
    }
    return NO;
}

- (void)refreshStatus {
    if (self.configReadFailed) {
        [self loadConfig];
        if (!self.configReadFailed) {
            [self rebuildRulesCards];
        }
    }
    JPDaemonState state = [self daemonState];
    BOOL running = (state == JPDaemonStateRunning);
    self.deadBanner.hidden = (state != JPDaemonStateDead);
    JPStatusInfo *st = [JPStatusInfo loadCurrentStatus];
    self.lastLoadedStatus = st;
    NSString *appVersion = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"0.7.8";
    NSString *appCommit = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"JPGitCommit"] ?: @"";
    BOOL versionMismatch = running && (JPCheckVersionOrCommitMismatch(st, appVersion, appCommit) || ([self hasBidRules] && !st.bidSupport));
    self.versionWarningBanner.hidden = !versionMismatch;
    [self.statusCard updateWithStatus:st isRunning:running];
    [self refreshJBLaunchdCard];
    [self refreshSLCCard];
    [self refreshKilledStatsIfNeeded:NO];
    for (UIView *v in self.rulesStackView.arrangedSubviews) {
        if ([v isKindOfClass:[JPRuleCardView class]]) {
            [(JPRuleCardView *)v updateStatusWithInfo:st daemonRunning:running];
        }
    }
    if (running && st.bidSupport && !self.configReadFailed) {
        [self checkAndMigrateLegacyRulesIfNeeded:st];
    }
}

#pragma mark - JPRuleCardViewDelegate

- (void)ruleCardViewDidRequestDelete:(JPRuleCardView *)card {
    JPRule *rule = card.rule;
    NSString *name = rule.displayName.length > 0 ? rule.displayName : rule.pathFragment;
    NSString *msg = [NSString stringWithFormat:@"确定要移除对「%@」的规则吗？", name];
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"移除规则"
                                                                   message:msg
                                                            preferredStyle:UIAlertControllerStyleActionSheet];

    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"移除" style:UIAlertActionStyleDestructive handler:^(UIAlertAction * _Nonnull action) {
        [weakSelf.rules removeObject:rule];
        [weakSelf rebuildRulesCards];
        [weakSelf saveConfig];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];

    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = card;
        alert.popoverPresentationController.sourceRect = card.bounds;
    }

    [self presentViewController:alert animated:YES completion:nil];
}

- (void)ruleCardViewDidTap:(JPRuleCardView *)card {
    if (card.rule.isConflict) {
        [self reselectAppForRule:card.rule];
    } else {
        [self openEditRuleController:card.rule];
    }
}

- (void)reselectAppForRule:(JPRule *)rule {
    JPAppPickerViewController *picker = [JPAppPickerViewController new];
    picker.allApps = self.installedApps;
    picker.existingRules = self.rules;
    __weak typeof(self) weakSelf = self;
    picker.onSelectApp = ^(NSString *pathFragment, NSString *displayName) {
        rule.pathFragment = pathFragment;
        rule.displayName = displayName;
        rule.isConflict = NO;
        rule.conflictAppNames = nil;
        [weakSelf rebuildRulesCards];
        [weakSelf saveConfig];
    };
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:picker];
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController *sheet = nav.sheetPresentationController;
        sheet.detents = @[UISheetPresentationControllerDetent.mediumDetent, UISheetPresentationControllerDetent.largeDetent];
        sheet.prefersGrabberVisible = YES;
    }
    [self presentViewController:nav animated:YES completion:nil];
}

- (void)openEditRuleController:(JPRule *)rule {
    JPRuleEditViewController *vc = [JPRuleEditViewController new];
    vc.rule = rule;
    vc.installedApps = self.installedApps;
    vc.existingRules = self.rules;
    vc.delegate = self;
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:vc];
    [self presentViewController:nav animated:YES completion:nil];
}

#pragma mark - JPRuleEditViewControllerDelegate

- (void)ruleEditViewControllerDidSave:(JPRule *)rule {
    [self rebuildRulesCards];
    [self saveConfig];
}

- (void)ruleEditViewControllerDidDelete:(JPRule *)rule {
    [self.rules removeObject:rule];
    [self rebuildRulesCards];
    [self saveConfig];
}

#pragma mark - Add Rule Action

- (BOOL)status:(JPStatusInfo *)status hasMatchingAppForRule:(JPRule *)rule {
    if (!status || status.protectedApps.count == 0) return NO;
    for (JPProtectedApp *pApp in status.protectedApps) {
        if ([rule.pathFragment hasPrefix:@"bid:"]) {
            NSString *bid = [rule.pathFragment substringFromIndex:4];
            if ([pApp.bundleId isEqualToString:bid] || [pApp.pathFragment isEqualToString:rule.pathFragment]) {
                return YES;
            }
        } else {
            if ([pApp.pathFragment isEqualToString:rule.pathFragment]) {
                return YES;
            }
        }
    }
    return NO;
}

- (void)checkRuleRunStateAfterAdd:(JPRule *)rule
                          appName:(NSString *)appName
                       targetBand:(NSInteger)band
                             type:(JPRuleType)type
                         saveTime:(NSDate *)saveTime {
    NSString *name = appName.length > 0 ? appName : rule.displayName;
    if (name.length == 0) name = rule.pathFragment;

    // 必改 4-2: 守护进程未运行 / 版本过低时按规则卡片同等优先级直接提示，不轮询
    BOOL running = ([self daemonState] == JPDaemonStateRunning);
    if (!running) {
        NSString *actionDesc = (type == JPRuleTypeDemote) ? @"降级" : @"保护";
        NSString *msg = [NSString stringWithFormat:@"已添加。守护进程没在运行，启动守护进程后才会%@。点卡片可以改档位。", actionDesc];
        [self showAddResultAlert:msg];
        return;
    }

    JPStatusInfo *initSt = self.lastLoadedStatus ?: [JPStatusInfo loadCurrentStatus];
    if ([rule.pathFragment hasPrefix:@"bid:"] && (!initSt || !initSt.bidSupport)) {
        [self showAddResultAlert:@"已添加，但守护进程是旧版本，这条规则不会生效。请停止守护进程再启动。"];
        return;
    }

    // 必改 4-3: 降级规则固定提示，不轮询（status.txt 仅记录保护规则）
    if (type == JPRuleTypeDemote) {
        NSInteger targetBand = (rule ? rule.targetBand : band);
        if (targetBand < 0) targetBand = 0;
        if (targetBand > 30) targetBand = 30;
        NSString *msg = [NSString stringWithFormat:@"已添加。%@ 不在前台时会降到 %ld。点卡片可以改档位。", name, (long)targetBand];
        [self showAddResultAlert:msg];
        return;
    }

    // 必改 4-1: 保护规则按 status.txt 的 mtime 是否已反映新规则轮询判定，最长等 15 秒
    NSDate *t0 = saveTime ?: [NSDate date];
    __block NSInteger checksRemaining = 30; // 30 * 0.5s = 15.0s
    __weak typeof(self) weakSelf = self;
    NSTimer *timer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer * _Nonnull t) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) { [t invalidate]; return; }

        NSFileManager *fm = NSFileManager.defaultManager;
        NSDictionary *attrs = [fm attributesOfItemAtPath:kStatus error:nil];
        NSDate *mtime = attrs.fileModificationDate;

        // mtime > t0，说明守护进程已在规则保存后写出新的 status.txt
        if (mtime && [mtime compare:t0] == NSOrderedDescending) {
            [t invalidate];
            [strongSelf refreshStatus];
            JPStatusInfo *currentSt = strongSelf.lastLoadedStatus ?: [JPStatusInfo loadCurrentStatus];
            if ([strongSelf status:currentSt hasMatchingAppForRule:rule]) {
                NSString *msg = [NSString stringWithFormat:@"已添加，%@ 正在运行，已立即保护到 %ld。点卡片可以改档位。", name, (long)band];
                [strongSelf showAddResultAlert:msg];
            } else {
                NSString *msg = [NSString stringWithFormat:@"已添加。%@ 现在没运行，你打开它时会自动保护（不会替你打开）。点卡片可以改档位。", name];
                [strongSelf showAddResultAlert:msg];
            }
            return;
        }

        checksRemaining--;
        if (checksRemaining <= 0) {
            [t invalidate];
            [strongSelf refreshStatus];
            NSString *msg = @"已添加，守护进程还没处理到这条规则，稍后在规则卡片上看状态。点卡片可以改档位。";
            [strongSelf showAddResultAlert:msg];
        }
    }];
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
}

- (void)showAddResultAlert:(NSString *)msg {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"提示"
                                                                   message:msg
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)showAddRuleSheet {
    if (self.configReadFailed) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"配置读取失败"
                                                                       message:@"config.txt 读取失败或损坏，已禁止写入。请修复后重试。"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    if (self.rules.count >= 32) {
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"规则已达上限"
                                                                       message:@"最多支持添加 32 条保护规则"
                                                                preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    JPAppPickerViewController *picker = [JPAppPickerViewController new];
    picker.allApps = self.installedApps;
    picker.existingRules = self.rules;

    __weak typeof(self) weakSelf = self;
    picker.onSelectApp = ^(NSString *pathFragment, NSString *displayName) {
        JPRule *existing = nil;
        for (JPRule *r in weakSelf.rules) {
            if ([r.pathFragment isEqualToString:pathFragment]) {
                existing = r;
                break;
            }
        }
        if (existing) {
            [weakSelf openEditRuleController:existing];
            return;
        }

        NSString *title = displayName.length > 0 ? displayName : pathFragment;
        UIAlertController *actionSheet = [UIAlertController alertControllerWithTitle:title
                                                                             message:nil
                                                                      preferredStyle:UIAlertControllerStyleActionSheet];
        [actionSheet addAction:[UIAlertAction actionWithTitle:@"保护（50 档）"
                                                        style:UIAlertActionStyleDefault
                                                      handler:^(UIAlertAction * _Nonnull action) {
            JPRule *r = [JPRule new];
            r.type = JPRuleTypeProtect;
            r.pathFragment = pathFragment;
            r.targetBand = 50;
            r.displayName = displayName;
            [weakSelf evaluateRuleConflict:r];
            [weakSelf.rules addObject:r];
            [weakSelf rebuildRulesCards];
            NSDate *t0 = [NSDate date];
            [weakSelf saveConfig];
            [weakSelf checkRuleRunStateAfterAdd:r appName:displayName targetBand:50 type:JPRuleTypeProtect saveTime:t0];
        }]];
        [actionSheet addAction:[UIAlertAction actionWithTitle:@"降级（30 档）"
                                                        style:UIAlertActionStyleDefault
                                                      handler:^(UIAlertAction * _Nonnull action) {
            JPRule *r = [JPRule new];
            r.type = JPRuleTypeDemote;
            r.pathFragment = pathFragment;
            r.targetBand = 30;
            r.displayName = displayName;
            [weakSelf evaluateRuleConflict:r];
            [weakSelf.rules addObject:r];
            [weakSelf rebuildRulesCards];
            NSDate *t0 = [NSDate date];
            [weakSelf saveConfig];
            [weakSelf checkRuleRunStateAfterAdd:r appName:displayName targetBand:30 type:JPRuleTypeDemote saveTime:t0];
        }]];
        [actionSheet addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];

        if (actionSheet.popoverPresentationController) {
            actionSheet.popoverPresentationController.sourceView = weakSelf.view;
            actionSheet.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(weakSelf.view.bounds), CGRectGetMidY(weakSelf.view.bounds), 1, 1);
            actionSheet.popoverPresentationController.permittedArrowDirections = 0;
        }
        [weakSelf presentViewController:actionSheet animated:YES completion:nil];
    };

    picker.onManualAdd = ^(NSString *pathFragment, JPRuleType type, NSInteger band) {
        JPRule *existing = nil;
        for (JPRule *r in weakSelf.rules) {
            if ([r.pathFragment isEqualToString:pathFragment]) {
                existing = r;
                break;
            }
        }
        if (existing) {
            [weakSelf openEditRuleController:existing];
            return;
        }

        JPRule *r = [JPRule new];
        r.type = type;
        r.pathFragment = pathFragment;
        r.targetBand = band;
        r.displayName = [weakSelf resolveDisplayNameForFragment:pathFragment];
        [weakSelf evaluateRuleConflict:r];
        [weakSelf.rules addObject:r];
        [weakSelf rebuildRulesCards];
        NSDate *t0 = [NSDate date];
        [weakSelf saveConfig];
        [weakSelf checkRuleRunStateAfterAdd:r appName:r.displayName targetBand:band type:type saveTime:t0];
    };

    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:picker];
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController *sheet = nav.sheetPresentationController;
        sheet.detents = @[UISheetPresentationControllerDetent.mediumDetent, UISheetPresentationControllerDetent.largeDetent];
        sheet.prefersGrabberVisible = YES;
    }
    [self presentViewController:nav animated:YES completion:nil];
}

- (void)showProtectedList {
    JPProtectedListViewController *vc = [JPProtectedListViewController new];
    vc.installedApps = self.installedApps;
    __weak typeof(self) weakSelf = self;
    vc.nameResolver = ^NSString *(NSString *frag) {
        return [weakSelf resolveDisplayNameForFragment:frag];
    };
    if (self.navigationController) {
        [self.navigationController pushViewController:vc animated:YES];
    } else {
        UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:vc];
        vc.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"关闭"
                                                                               style:UIBarButtonItemStylePlain
                                                                              target:self
                                                                              action:@selector(dismissPresentedController)];
        [self presentViewController:nav animated:YES completion:nil];
    }
}

- (void)dismissPresentedController {
    [self dismissViewControllerAnimated:YES completion:nil];
}

@end



