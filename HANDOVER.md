# JetPilot 项目交接文档

> 本文档内容全部基于仓库实际文件、Git 历史及真机日志验收记录整理；未核实或未走真机路径的项均已明确标注。

---

## 1. 项目是什么

- **一句话目标**：面向非越狱 TrollStore 环境（目标机型 iPhone 11 / 4 GB RAM / iOS 16.4.1）的 iOS 后台保活与内存治理工具，由拆分后的 UIKit 管理 App（`src/app/`，8 组 Objective-C 源码）与常驻 root 守护进程（`src/jetpilotd.c`）协同工作，两进程以 `/var/mobile/Library/JetPilot/` 纯文本文件为契约（无 IPC socket）。
- **核心能力**：Jetsam 档位保护/降级（`protect` / `demote`）、后台温和内存释放（`pulse`）、超内存自动重启静默重拉（`restart`）、后台定时清理（`bgkill`）、`BKSApplicationStateMonitor` 零轮询前后台监听（`APPMON`）、默认关闭的 `CoreLocation` 重大位置变更静默自启（`SLC`），以及 `diag` / `loglevel debug` 24 小时内存侧自动回落。
- **App 模块布局（`src/app/`）**：`main.m`、`JPModels.{h,m}`、`JPDaemonManager.{h,m}`、`JPSLCManager.{h,m}`、`JPSharedViews.{h,m}`、`JPMainTabVC.{h,m}`、`JPRestartPulseTabVC.{h,m}`、`JPBgKillTabVC.{h,m}`。
- **当前状态**：
  - 线上最新正式 Tag：`v0.9.2`（`77b333f`，`main` / `origin/main`；Build `37` 代码位于 `f19f212`）。
  - 待合入预览分支：`review/v0.9.3`（版本号 `0.9.3` / Build `40`，已验收代码提交 **`f8e0016`**；已完成 17.5 小时连续 + 过夜真机验收，获准合入 `main` 并打 `v0.9.3` Tag 指向 `f8e0016`；本交接文档同步作为纯文档提交附于 `f8e0016` 之后，尚未执行合入与推送）。
- **最后活动时间**：2026-12-12（北京时区；完成 Build `40` `f8e0016` 过夜 `SELF` 基线验收、清理本地 `tmp_logs/` 并同步 `HANDOVER.md`）。

---

## 2. 仓库状态

- **当前分支**：`review/v0.9.3`（基于 `main` / `77b333f` 切出）
- **`review/v0.9.3` 提交链**：
  - `3dcc34b` — `feat(v0.9.3): Build 38 default-off SLC background autostart and 24h diag/debug auto-fallback`
  - `d753bdd` — `fix(v0.9.3): Build 39 fix 90-95 band restart/bgkill guard and P2 hardening`
  - `f8e0016` — `fix(v0.9.3): Build 40 reset restart bg timer on APPMON foreground event`（**已真机验收，Tag `v0.9.3` 建议指向此提交**）
  - 本次 `docs(v0.9.3): sync HANDOVER.md to v0.9.3 (Build 40, f8e0016)`（纯文档更新，不改动代码与 CI 路径）
- **历史关键分支 / Tag 指针**：
  - `main` & `origin/main` & Tag `v0.9.2`：`77b333f`（含 Build `37` 代码 `f19f212` 与 `docs/bench-design.md`）
  - Tag `v0.9.1`：`fee55f6`（Build `36`）
  - `origin/review/v0.9.0-ci-gate`：`987c4b3`（Linux CI 门禁与 20 万次属性测试）
  - Tag `v0.8.9`：`52f78be`（Build `35`）
  - Tag `v0.8.8`：`06f978e`
  - Tag `v0.8.7`：`e9b0e0e`（Build `31`）
  - Tag `v0.8.5`：历史稳态基线
- **工作区清理态**：本地 `tmp_logs/` 已删除；仅保留原有未跟踪的 `.agents/` 与 `AGENTS.md`（不入 Git）。

---

## 3. 已完成（做完并验证过的功能）

1. **核心守护、温和释放、冷冻室精确放行与 `APPMON`（`v0.8.5` ~ `v0.8.9`）**
   - `v0.8.5`：单 PID 定向查询 `MEMORYSTATUS_CMD_GET_PRIORITY_LIST (1)`（`jp_read_current_entry()`）；`pulse` 黄金警告带 `L = ceil(fp0 / 0.85)` + `<95%×L` 护栏 + 2 小时/当日 `GONE` 熔断。
   - `v0.8.6`：XNU 冷冻室 `BAND_FREEZER (75)` 闲置冻结态精确放行（`jp_is_frozen_idle()` / `jp_kill_allowed_with_state()` 仅对 `Suspended(0x1)|Frozen(0x2)` 且无 `Assertion(0x40)|Active(0x80)` 放行）。
   - `v0.8.7`（`e9b0e0e`，Build `31`）：`AssertionServices` `BKSApplicationStateMonitor` 零轮询监听 + 启动探针 + 非阻塞唤醒管道；同进程启动时间核验（`applied_same_proc_instance()`）；`APPMON` 排除 `restart.txt` 独有慢规则（如 `com.tencent.wetype`）；预检 `JP_MEMSTAT_SUSPENDED`。
   - `v0.8.8`（`06f978e`）& `v0.8.9`（`52f78be`，Build `35`）：超重启阈值放行 `pulse`、`FROZEN_OBS` 纯观测、kill 前核身 `jp_prekill_verify()`、`restart` 读失败 fail-closed、`BL-021` 连续 2 次无降幅当日停用、分通道 DIAG 预算、二次 `OVERRIDDEN` `fp_ovr` 刷新、前 30s 最多 3 次 `PULSE_REASSERT`、Stage-2 `ceil(fp / 0.90)` 试探、纯慢速 `bgkill` 跳过全表慢扫描、O(1) `pulse_get_cur_priority()` 与 `restart.txt` 可选 `assert=0|1`。
2. **CI 门禁与属性测试（`v0.9.0` `987c4b3`）**
   - 接入 GitHub Actions Linux `test-linux` 门禁、20 万次不变量/属性测试（`tests/test_invariants_prop.c`）、fail-closed 档位守卫与 App 零告警编译。
3. **`SELF` 功耗观测与锁屏退避（`v0.9.1` `fee55f6`，Build `36`）**
   - 小时级 `SELF` 唤醒/CPU/能耗汇总（`56f12ec`）、`config.txt` `stat` 门控消除缺失空转（`71580bb`）、锁屏退避封顶低于 240s 快照 TTL（`1a9babf`）与 `tests/test_v091_idle.c` 回归套件（`dcd6510`）。
4. **`pulse` 90 档支持与版本对比设计（`v0.9.2` `f19f212` / Tag `77b333f`，Build `37`）**
   - `pulse_worker_thread()` 的 `PULSE_REASSERT` / `PULSE_ESCALATE` 改用 `jp_is_candidate(0..95)`；`config.txt` 临时缺失时延续已有内存规则（`g_config_ever_loaded`）；修正锁屏门控退避（`jp_locked_backoff_next_passes()`）；修复 App 端配置与生命周期问题。
   - 落盘第 4 Tab 应用版本对比设计文档 `docs/bench-design.md`（`77b333f`）。
5. **SLC 默认关闭自启、24h 自动回落与三项核心修复（`v0.9.3`，Build `38→40`，待合 `main` 打 Tag）**
   - **Build `38`（`3dcc34b`）**：
     - 新增 `src/app/JPSLCManager.{h,m}`：`jp_slc_autostart_enabled` 默认 `NO`（关闭态零 `CLLocationManager`、零后台开销）；`UIApplicationLaunchOptionsLocationKey` 后台冷启极简路径跳过 Tab UI 与轮询，仅在 `JPDaemonStateDead` 时 30 秒节流拉起；Tab 1 新增「自动恢复」卡片与「始终」定位权限引导；`Info.plist` 补齐 `UIBackgroundModes: location` 与用途说明。
     - `diag`（`detailed` / `full`，`basic` 豁免）与 `loglevel debug` 满 24 小时内存侧自动回落 + 挂钟回拨保护（不回写用户配置；改规则不续期/不误重启，显式重选恢复）；`diag_load_config()` 上移至主循环顶部消除重复 `stat`；`write_status()` 输出 `diag_effective` / `diag_fallback` / `loglevel_effective` / `loglevel_fallback` 4 字段；App 端增加橙色回落提示与 8 秒写盘宽限期防闪烁。
     - 新增白盒回归测试 `tests/test_v093_fallback.c` 并接入 CI（ASan+UBSan）。
   - **Build `39`（`d753bdd`）**：
     - 修复 `restart_round()` 与 `bgkill_round()` 将己方 `90–95` 保护档误判为前台（`>= BAND_PROTECT_DEFAULT(90)`）导致后台计时无限清零的 Bug；新增 `jp_is_fg_or_sys_elevated()` 与 `jp_high_protect_kill_safe()`（原始 `90–95` 档与 `JETSAM_PRIORITY_FOREGROUND_SUPPORT` 数值重叠时，额外要求实时 `state` 确认为 `Suspended(0x1)` 且无 `Assertion(0x40)|Active(0x80)`）。
     - P2 加固：`PULSE_REASSERT` 仅在 `ovr_val` / `ovr_attr` 变更时落盘 `pulse.state` 消除冗余 `fsync`；`PULSE_REASSERT` / `PULSE_ESCALATE` 改为独立 `entry_ok` / `esc_entry_ok` fail-closed 门控；`get_list()` 返回逼近缓冲上限时翻倍扩容重试（最多 3 次，封顶 `16 MiB`）；`g_locked` 改 `_Atomic int` 并经 `jp_locked_now()` 原子读；`g_pulse_in_progress` 全 6 处写点统一为 `memory_order_release`（spawn 路径先写 `g_pulse_current_pid`）；`JPSLCManager` 收紧为仅 `kCLAuthorizationStatusAuthorizedAlways` 启动监听并移除废弃 `synchronize`；调试日志页 `refreshFallbackBanner` 接入 `JPDaemonStateRunning` 门控。
   - **Build `40`（`f8e0016`）**：
     - 修复 `appmon_apply_single_event()` 收到 `JP_BKS_STATE_FOREGROUND` 时漏清 `restart` 后台计时与采样（此前短时回前台落在慢轮间隙会导致退后台约 2 分钟即触发超内存重启）；仅做 `rst->tracked_pid == ev->pid` 比较，不扩 `APPMON` 订阅、不新增 `tracked_pid` 赋值、保留 `last_skip_*` 去重字段。
   - **真机验收结果（iPhone 11 / iOS 16.4.1，`2026-12-11 14:31:31 → 2026-12-12 07:58:28`，连续 17.5 小时）**：
     - 单实例 `pid=30426` 稳定运行 17h27m，零崩溃、零 `DUP_INSTANCE`、零 `WARN`/`ERR`/`FAIL`，`set_fail_total=0`，`reasserts_total=163`，`cfg_bad=0`，`wk_g250=0`，`wk_cfgmiss=0`。
     - `APPMON` 清零 `restart` 计时获实锤：微信 `pid=29325` 于 `15:09:41` 退后台，`15:36:43` 触发 `RST kill` 上报 `bg=1622`（误差 0 秒）并静默重拉为 `pid=30694`；晚间 `22:17:58` 测得 `fp60=627 MB`，次日 `08:31` 实测 `Phys=580.3 MB`（`RMem 3 MB`），回落至 `thr=600` 以下未误杀。
     - 过夜纯锁屏深睡 `SELF`（`2026-12-12 h=1..h=5`，`wk_lock=0`）：总轮次 `51`（约 `9.7 次/h`；含 `h=6` 约 `11.9 次/h`），`cpu_ms` 合计 `532 ms`（约 `101 ms/h`，归一化 `0.0412 ms/pidpath`，与 Build `38` 的 `0.0411` 一致），`idle_wk=0`，`energy=0`。
     - `PULSE` 完成 18 次（3 次 `TARGET_REACHED + RESTORE_OK`，零 `GONE`/零 `ABORT`，多次同值 `inactive=2348/0x1` 重设命中免冗余写盘路径）；`BGK` 8 次 `kill`（全为 `band=0/30`）+ 16 次 `prewarm_skip`。
     - **未走真机路径（已由白盒单测覆盖）**：`90–95` 档重启护栏（微信当前 `protect 36`）、24h 自动回落（当前 `diag=off` + `loglevel info`）、`SLC` 开启态冷启唤醒（当前默认关闭）。

---

## 4. 进行中

- `review/v0.9.3`（Build `40` · `f8e0016`）已验收通过并获准发版，等待用户在本地终端执行 `main` fast-forward 合入并推送 `v0.9.3` Tag（指向 `f8e0016`），确认 GitHub Actions Release 挂载验签产物 `JetPilot.tipa`。
- 正式合入后即可基于 `main` 新建 `review/v0.9.4` 分支推进下一阶段开发。

---

## 5. 关键决策及理由（不要推翻重议）

1. **禁止使用 `memorystatus_control` 命令号 `3`**：`3` 实为 `MEMORYSTATUS_CMD_GET_JETSAM_SNAPSHOT`，无快照时返回 `0` 且不写缓冲，会读出假 `0` 档。单 PID 查询必须走命令号 `1`（`jp_read_current_entry()`）并校验返回字节数与 `entry.pid`。
2. **`pulse` 水位保持 `L = ceil(fp0 / 0.85)`（Stage-2 `ceil(fp / 0.90)`）+ `<95%×L` 护栏**：严禁直接把 `memlimit_inactive` 设为 `target_mb`，否则会触发 XNU `highwater` 误杀。
3. **坚持 `APPMON` 零轮询事件推送**：不引入亮屏高频轮询，同时保留探针失败回退 20s 慢轮的安全兜底。
4. **严格发版门禁纪律**：预览迭代走 `review/**` 分支自动出包；未经真机验收确认严禁合入 `main` 或打 `v*` Tag；严禁 `--amend` / `--force` 改写已推送历史。
5. **开机/异常自启采用默认关闭的 `SLC` 方案**：仅在用户开启且授予 `AuthorizedAlways` 权限时注册监听，不做高耗电 Widget 方案。
6. **对推特（`com.atebits.Tweetie2`）等硬基底保活 App 采用「关 `pulse` + 开 `restart` 兜底」**。
7. **4 GB 设备日常保护档位策略**：`90` 档为 XNU `JETSAM_PRIORITY_FOREGROUND_SUPPORT`（后台音频/外设 `AUDIO_AND_ACCESSORY` 在 `120` 档）。日常轻保活建议 `32–39`，核心主保活建议 `36–50`，仅在频繁被冲掉时让单个 App 升至 `76–79`（礼让 `UI_SUPPORT 80`）；避免把多个大内存 App 钉在 `90–95` 挤压系统 UI 组件。
8. **`v0.9.4` 冻结区（`BAND_FREEZER = 75`）控制方案已对齐**：
   - `bgkill` 复用 `bgkill.txt` 扩展 2 个可选字段（4–6 token，缺省 `0` 向下兼容）：`kill_frozen=0|1`（默认 `0` 跳过 75 档闲置冻结态，避免刚换出到闪存就被杀）与 `nofreeze=0|1`（对「用完即走」App 调 `memorystatus_control` 命令号 `18`/`19` 关闭可冻结资格，已有 `com.apple.private.memorystatus` 权限无需改 entitlement；关开关或删规则时写回 `flags=1`）。
   - `restart` 保持默认允许重启闲置冻结态（无断言），以清除长期保活 App 的内存膨胀。
   - 实现完整 UI 前先用 `--probe-freeze <pid>` 在 iOS 16.4.1 真机核实 cmd `18`/`19` 返回值及前后台切换后 `runningboardd` 是否重置 `freezable`。
9. **`ri_billed_energy` 能耗尖峰处理**：真机日志证实 `energy=` 有真实非零读数，但在 `START` 冷启或 `RST relaunch` 整点会出现 `5×10⁶ ~ 7×10⁷` 级尖峰（常规活跃小时 `3~7×10⁴`）。实施 `docs/bench-design.md` 版本对比时禁止对裸值直接求和，须做尖峰过滤并与 CPU / 唤醒 / 磁盘写入交叉展示。

---

## 6. 已知问题、待办与不能碰的工程红线

### 已知存量问题（均不阻塞 `v0.9.3`，建议合入 `v0.9.4`）

1. **`[P2 逻辑缺陷]` 热删 `protect`/`demote` 规则后 `g_applied` 残留旧条目，可触发快轮短暂幽灵重断言**
   - 证据：2026-12-12 `07:58:28` 移除 `com.tencent.wetype 50`（`pid=28253`）后，`status.txt` 仍残留 `applied_orig=28253|40|50` 且未出 `RETURN`。
   - 根因：慢轮收口分支（`src/jetpilotd.c` 约 `L10046–L10072`）仅在 `prev->band == cur` 时调 `applied_remove(pid)`；若删规则时进程已漂离旧目标，条目保留 `has_identity=1`，快轮 `fast_reassert_one()` 会短暂再次抬回旧档位。
   - 建议：在 `L10072` 后追加 `else if (run_cfg_rules && prev) { applied_remove(pid); prev = NULL; }` 并补热删/改档单测。
2. **`[P2 唤醒 / 省电]` `demote` 规则对 `band=75` 已冻结进程无效拉扯**
   - 证据：2026-12-05 高德地图（`com.autonavi.amap`）18 分钟内出现 `75->30` 空打 170 次（XNU 对 `P_MEMSTAT_FROZEN` 进程将 `<= 75` 优先级请求钳回 `75` 且返回 `0`）。当前 `demote_rules=0` 未触发；后续应在慢/快轮 `demote` 分支跳过 `band == 75 && (state & JP_MEMSTAT_FROZEN)`。
3. **`[P2 内存 / 日志]` `protect bid:` 未区分主进程与 `/PlugIns/` 扩展及浏览器 Helper**
   - 证据：`TwitterNotificationServiceExtension` 整夜反复 `RAISE ->33`；`Reynard` 多 Helper 同抬。计划为 `protect` 增加可选 `mainonly=1`（默认兼容现有行为）。
4. **`[P2 竞态]` 守护进程重启偶发 `DUP_INSTANCE`**
   - 证据：2026-12-11 `11:19:38` 录得 1 次无害 `DUP_INSTANCE pid=29061 running=28984`（`JPWaitForDaemonExit()` 见 `kPidFile` 消失即返回，略早于进程退出释放 `flock`）。后续可在 `jetpilotd` 争抢 `flock` 返回 `EWOULDBLOCK` 时加 300ms 短退避重试（`50ms × 6`）。
5. **其余低优技术债**：见 `docs/ROADMAP.md`（`M2` `set_priority` 区分 `EPERM`、`L2–L4`、CI 脚本加固 `F2–F5` / `G2–G4` 等）。

### 不能碰的工程红线

- **Root 写盘安全红线（`INT1` + `M1`）**：`/var/mobile/Library/JetPilot/` 下所有 root 写路径必须过 `jp_secure_precheck()` + `open(O_NOFOLLOW)` + `jp_secure_fd_check()` + `jp_atomic_commit()`，禁止裸 `fopen(..., "w")`。
- **锁序铁律**：`s_rule_lock` 与 `s_pulse_mutex` 严禁互相嵌套；`s_appmon_mutex` / `s_diag_mutex` / `s_log_mutex` 为严格叶锁；`APPMON` GCD 回调只写环形队列与非阻塞管道，绝不直接改业务状态。
- **`APPMON` 订阅约束**：规则为空时必须传空 `CFArray` `@[]`，禁传 `NULL`；不订阅 `restart.txt` 独有慢规则防键盘频繁唤醒。
- **`jp_kill_allowed_with_state()` 本体不改**：`tests/test_invariants_prop.c` 穷举校验其 `BAND_FREEZER (75)` 掩码语义；`bgkill` 的 `kill_frozen` 门控必须加在其外层 `bgkill_round()` 调用处。
- **版本号三处同步**：`src/app/Info.plist` 的 `CFBundleShortVersionString`、`CFBundleVersion`（正整数递增）与 `src/jetpilotd.c` 的 `#define JP_VERSION` 必须一致（`scripts/check-release.sh` 强校验）。
- **源码静态断言锚点**：`tests/test_v088_batch1.c`、`tests/test_v089_safety_batch1.c`、`tests/test_v089_build34.c`、`tests/test_v091_idle.c`、`tests/test_v093_fallback.c` 包含精确源码切片断言（含 `tracked_pid` 赋值计数 `pulse=1(helper内)/0(外), rst=3, bgk=4, unk=0`、`jp_prekill_verify(main_pid, main_path)` 距 `kill(main_pid, SIGKILL)` ≤ 30 行、`rule->allow_assert && ... < BAND_PROTECT_DEFAULT`、`unresponsive = 0` 恰 4 处、`jp_locked_backoff_next_passes(g_locked_passes, g_locked, wait_reason)` 字面）；`bgkill_rule_state_t` 新字段禁命名为 `tracked_pid`。
- **禁用词零命中**：`src/` 不得出现 `scripts/check-release.sh` 拦截的 5 个历史禁用标识符。

---

## 7. 怎么跑

### 7.1 本地语法校验（Linux 环境）

```bash
gcc -fsyntax-only -std=gnu11 -Wall -Wextra -Werror -Itests -include tests/jp_apple_compat.h src/jetpilotd.c
clang -fsyntax-only -fblocks -std=gnu11 -Wall -Wextra -Wno-unused-function -Werror -Itests -include tests/jp_apple_compat.h src/jetpilotd.c
```

### 7.2 核心回归测试套件（对齐 `.github/workflows/build-jetpilot.yml`）

```bash
mkdir -p /tmp/jp_test_bin
gcc -O2 -std=gnu11 -Wall -Wextra -Werror tests/test_v089_safety_batch1.c -o /tmp/jp_test_bin/v089_safety && (cd tests && /tmp/jp_test_bin/v089_safety)
gcc -O2 -std=gnu11 -Wall -Wextra tests/test_v088_batch1.c -o /tmp/jp_test_bin/v088 && (cd tests && /tmp/jp_test_bin/v088)
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v093_t"' -Itests -Isrc tests/test_v093_fallback.c -o /tmp/jp_test_bin/v093_fallback_asan -lpthread && /tmp/jp_test_bin/v093_fallback_asan
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v091_t"' -Itests -Isrc tests/test_v091_idle.c -o /tmp/jp_test_bin/v091_idle_asan -lpthread && /tmp/jp_test_bin/v091_idle_asan
gcc -O1 -g -fsanitize=thread -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v091_tsan"' -Itests -Isrc tests/test_v091_idle.c -o /tmp/jp_test_bin/v091_idle_tsan -lpthread && setarch "$(uname -m)" -R /tmp/jp_test_bin/v091_idle_tsan
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-function -Wno-unused-variable -Wno-format-truncation -DCONFIG_DIR='"/tmp/jp_build34_t"' -Itests -Isrc tests/test_v089_build34.c -o /tmp/jp_test_bin/v089_b34 -lpthread && /tmp/jp_test_bin/v089_b34
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Itests -Isrc tests/test_invariants_prop.c -o /tmp/jp_test_bin/invariants_prop -lpthread && /tmp/jp_test_bin/invariants_prop
```

其余专项历史用例（`test_v083.c`、`test_v086_batch1.c`、`test_v087_appmon.c`、`test_e1e4.c`、`test_h1_invariants.c`、`test_t2_rwlock.c`、`test_m1_commit.c`、`test_v089_diag_channels.c`）说明见 `tests/README.md`。

### 7.3 静态发版门禁与 CI 构建 / 发布

```bash
# 本地静态门禁（Linux 无 Xcode，跳过 .tipa 验签）
bash scripts/check-release.sh --skip-artifact

# 预览分支推送到 review/** 且命中 src/**、tests/**、scripts/** 或 workflow 时自动出包；
# 手动触发：
gh workflow run build-jetpilot.yml -R csjoyxy/jetpilot --ref <分支名>
```

---

## 8. 凭据与外部服务（仅列名称与位置，不含密钥）

> 注：下表外部 VM / 云盘路径沿用既有记录，2026-12-12 同步时未重新登录核验。

| 外部服务 / 凭据 | 用途 | 存放位置 / 接入方式 |
| :--- | :--- | :--- |
| **GitHub (`csjoyxy/jetpilot`)** | 代码托管、Actions macOS Runner 编译签名（`ldid`）、Release 分发 | VM 通过 `/opt/antigravity/bin/gh` 与 `/opt/antigravity/tokens` 代理注入 |
| **GitHub 私有库 (`csjoyxy/project-handovers`)** | 跨项目交接汇总库（需额外挂载授权） | Antigravity Project Resources |
| **Google Drive (`gdrive` CLI)** | 旧版《JetPilot-项目交接文档.md》备份（「Jetpilot交接文件夹」） | VM `/opt/antigravity/bin/gdrive`（目录 ID：`1PpwgQHJuthq125loHIHjAjz1Onno3HxM`，文件 ID：`1bYMb1fFUlfr1hLL9feLT-OM-ilk2cj7z`） |
| **iOS 设备端持久化目录** | App 与 `jetpilotd` 文件契约（`config.txt` / `pulse.txt` / `bgkill.txt` / `restart.txt` / `diag.txt` / `status.txt` / `daemon.log` 等） | 真机路径 `/var/mobile/Library/JetPilot/`（不入 Git） |

---

## 9. 下一步（接手者先做的 3 件事）

1. **完成 `v0.9.3` 正式发版**：将 `main` fast-forward 至 `review/v0.9.3` 最新提交，在已验收提交 **`f8e0016`** 上打 Annotated Tag `v0.9.3` 并推送，确认 GitHub Actions 校验 `STATUS: VERIFIED` 且 `JetPilot.tipa` 已挂载至 Release。
2. **切出 `review/v0.9.4`，落地冻结区控制与 3 个高性价比存量修复**：
   - 先挂 `--probe-freeze <pid>` 实机核验 iOS 16.4.1 下 `memorystatus_control` 命令号 `18` / `19` 行为及切前后台后 `runningboardd` 是否重置 `freezable`；
   - 在 `bgkill` 实现按规则可选的 `kill_frozen=0|1`（默认 `0` 跳过 75 档冻结态）与 `nofreeze=0|1`（禁冻并在关闭/删规则时恢复 `flags=1`），同步更新 `JPModels` 与 `JPBgKillTabVC`；
   - 顺手补修 `g_applied` 热删规则残留兜底、`demote` 跳过 75 冻结态与 `flock` 300ms 短重试。
3. **推进第 4 Tab「版本对比（性能体检）」与 `protect` 扩展过滤**：按 `docs/bench-design.md` 分两步落地（先守护进程采集与 `tests/test_bench.c`，注意对 `ri_billed_energy` 做冷启/重拉尖峰过滤，再接 `JPBenchTabVC.{h,m}`）；按需补充 `protect` 的 `mainonly=1` 过滤 `/PlugIns/` 扩展。
