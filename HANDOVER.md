# JetPilot 项目交接文档

> 本文档内容全部基于仓库实际文件、Git 历史及真机日志验收记录整理；未核实或未走真机路径的项均已明确标注。

---

## 1. 项目是什么

- **一句话目标**：面向非越狱 TrollStore 环境（目标机型 iPhone 11 / 4 GB RAM / iOS 16.4.1）的 iOS 后台保活与内存治理工具，由拆分后的 UIKit 管理 App（`src/app/`，8 组 Objective-C 源码）与常驻 root 守护进程（`src/jetpilotd.c`）协同工作，两进程以 `/var/mobile/Library/JetPilot/` 纯文本文件为契约（无 IPC socket）。
- **核心能力**：Jetsam 档位保护/降级（`protect [mainonly=1]` / `demote`）、后台温和内存释放（`pulse`）、超内存自动重启静默重拉（`restart`）、后台定时清理（`bgkill`，支持全局 `kill_frozen=0|1` 与逐规则 `nofreeze=0|1`）、`BKSApplicationStateMonitor` 零轮询前后台监听（`APPMON`）、默认关闭的 `CoreLocation` 重大位置变更静默自启（`SLC`），以及 `diag` / `loglevel debug` 24 小时内存侧自动回落。
- **App 模块布局（`src/app/`）**：`main.m`、`JPModels.{h,m}`、`JPDaemonManager.{h,m}`、`JPSLCManager.{h,m}`、`JPSharedViews.{h,m}`、`JPMainTabVC.{h,m}`、`JPRestartPulseTabVC.{h,m}`、`JPBgKillTabVC.{h,m}`。
- **当前状态**：
  - 线上最新正式 Tag：**`v0.9.7`**（`bb39443`，`main` / `origin/main`；Build `49`，2026-12-23 正式发布）。
  - 当前处于 **`v0.11.2`（Build `58`）正式版**（守护自身防杀三层真机实证：plist 三键退出 idle-exit 名单、band 40→90、memlimit 18→32；B1 autolaunch 搁置观察一周，2027-01-02 定）。
- **最后活动时间**：2027-01-02（`v0.11.2` Build `58` 正式发版；SELF_JETSAM prio=40->90 dirty=0x0 rc=22/0/0 为设计内正常）。

---

## 2. 仓库状态

- **主线指针**：`main` & `origin/main` @ `bb39443`（`tag: v0.9.7`，Build `49`；本次文档同步在 `docs/v0.9.7-sync` 完成）
- **历史关键分支 / Tag 指针**：
  - `main` & `origin/main` & Tag **`v0.9.7`**：`bb39443`（Build `49`；`SELF locked_min` 本地整点精确切分与边界回归测试）
  - Tag `v0.9.6`：`6472315`（Build `48`；含 Build `46–48` 锁屏慢扫收口、规则卡片双行换行与 5 项轻量修复）
  - Tag `v0.9.5`：`763f317`（Build `45`；含 Build `44–45` 完整特性、加固与回归套件）
  - Tag `v0.9.4`：`37a17ea`（Build `43`；含 Build `41–43` 完整特性与回归套件）
  - Tag `v0.9.3`：`f8e0016`（Build `40`）
  - Tag `v0.9.2`：`77b333f`（含 Build `37` 代码 `f19f212` 与 `docs/bench-design.md`）
  - Tag `v0.9.1`：`fee55f6`（Build `36`）
  - `origin/review/v0.9.0-ci-gate`：`987c4b3`（Linux CI 门禁与 20 万次属性测试）
  - Tag `v0.8.9`：`52f78be`（Build `35`）
  - Tag `v0.8.8`：`06f978e`
  - Tag `v0.8.7`：`e9b0e0e`（Build `31`）
  - Tag `v0.8.5`：历史稳态基线

---

## 3. 已完成（做完并验证过的功能）

1. **核心守护、温和释放、冷冻室精确放行与 `APPMON`（`v0.8.5` ~ `v0.8.9`）**
   - `v0.8.5`：单 PID 定向查询 `MEMORYSTATUS_CMD_GET_PRIORITY_LIST (1)`（`jp_read_current_entry()`）；`pulse` 黄金警告带 `L = ceil(fp0 / 0.85)` + `<95%×L` 护栏 + 2 小时/当日 `GONE` 熔断。
   - `v0.8.6`：XNU 冷冻室 `BAND_FREEZER (75)` 闲置冻结态精确放行（`jp_is_frozen_idle()` / `jp_kill_allowed_with_state()` 仅对 `Suspended(0x1)|Frozen(0x2)` 且无 `Assertion(0x40)|Active(0x80)` 放行）。
   - `v0.8.7`（`e9b0e0e`，Build `31`）：`AssertionServices` `BKSApplicationStateMonitor` 零轮询监听 + 启动探针 + 非阻塞唤醒管道；同进程启动时间核验（`applied_same_proc_instance()`）；`APPMON` 排除 `restart.txt` 独有慢规则；预检 `JP_MEMSTAT_SUSPENDED`。
   - `v0.8.8`（`06f978e`）& `v0.8.9`（`52f78be`，Build `35`）：超重启阈值放行 `pulse`、`FROZEN_OBS` 纯观测、kill 前核身 `jp_prekill_verify()`、`restart` 读失败 fail-closed、`BL-021` 连续 2 次无降幅当日停用、分通道 DIAG 预算、二次 `OVERRIDDEN` `fp_ovr` 刷新、前 30s 最多 3 次 `PULSE_REASSERT`、Stage-2 `ceil(fp / 0.90)` 试探、纯慢速 `bgkill` 跳过全表慢扫描、O(1) `pulse_get_cur_priority()` 与 `restart.txt` 可选 `assert=0|1`。
2. **CI 门禁与属性测试（`v0.9.0` `987c4b3`）**
   - 接入 GitHub Actions Linux `test-linux` 门禁、20 万次不变量/属性测试（`tests/test_invariants_prop.c`）、fail-closed 档位守卫与 App 零告警编译。
3. **`SELF` 功耗观测与锁屏退避（`v0.9.1` `fee55f6`，Build `36`）**
   - 小时级 `SELF` 唤醒/CPU/能耗汇总、`config.txt` `stat` 门控消除缺失空转、锁屏退避封顶低于 240s 快照 TTL 与 `tests/test_v091_idle.c` 回归套件。
4. **`pulse` 90 档支持与版本对比设计（`v0.9.2` `77b333f`，Build `37`）**
   - `PULSE_REASSERT` / `PULSE_ESCALATE` 改用 `jp_is_candidate(0..95)`；`config.txt` 临时缺失沿用旧规则；修正锁屏门控退避；落盘 `docs/bench-design.md`。
5. **SLC 默认关闭自启、24h 自动回落与高档保护修复（`v0.9.3` `f8e0016`，Build `38→40`）**
   - 新增 `src/app/JPSLCManager.{h,m}`（默认关闭、仅 `AuthorizedAlways` 启用）；`diag` / `loglevel debug` 24h 内存侧自动回落；修复 `90–95` 保护档误判前台及 `APPMON` 前台清 `restart` 计时。
6. **冻结区外层门控、4 项存量修复、单调时钟截断与 O(1) 快检（`v0.9.4` `37a17ea`，Build `41→43`，已发正式版）**
   - **Build `41–42`（`tests/test_v094_changes.c`）**：
     - `bgkill` 全局开关 `kill_frozen=0|1`（默认 `0` 跳过 75 档及 `>=75` 已冻结进程，位于 `jp_kill_allowed_with_state()` 外层）；App Tab 3 新增「清理已冻结进程」开关。
     - 修复热删规则残留 `g_applied`、慢/快轮 `demote` 跳过 75 冻结态、`flock` 300ms 短退避重试消除重启偶发 `DUP_INSTANCE`、新增 `protect mainonly=1` 过滤 `/PlugIns/` / `/Extensions/` / `/XPCServices/`（App 卡片显示 `· 仅主进程`）。
   - **Build `43`（`28f7a47` / `8a23ca8` / `37a17ea`，`tests/test_v094_build43.c`）**：
     - P2：`jp_slow_apply_cfg_rules()` 在 `RAISE`/`LOWER` 成功后同步更新 `plist[i].cur`，消除 `status.txt` 过时低档。
     - P1：`pulse_worker_thread()` 与 `pulse_ctrl_worker_thread()` 的 60s 采样与 10s 存活监控改为 `CLOCK_MONOTONIC` 真实流逝截断，杜绝锁屏深睡把单次 worker 拉长到 5~6 分钟。
     - 省电重构：`APPMON` 3 层路由（`4->2`/`2->4` 走 Tier 1 `fast_round`，无动作事件走轻量休眠续期）、`below_target_this_bg` 立即关 5s 快轮门控、`pulse_fast_gate_try_direct()` O(1) 单 PID 直查替代全表 `get_list()` + `rst_ensure_app_procs` 补齐 `n_pidpath` 计量。
   - **Build `43` 15.2 小时真机验收结果（iPhone 11 / iOS 16.4.1，`2026-12-14 17:19:53 → 2026-12-15 08:38:38`）**：
     - 零 `WARN`/`ERR`/`FAIL`、零 `ABORT`/`GONE`/`PID_REUSED`/`DUP_INSTANCE`、`set_fail_total=0`、`cfg_bad=0`、`wk_g250=0`。
     - 过夜纯锁屏深睡（`h=1..h=6`，6 小时）：`slow=128`（~21 次/h）、`cpu_ms` 仅 `173~307 ms/h`（均值 ~206 ms/h）、`energy=0`、`idle_wk=0`。
     - `pulse` 20 次实效优异（微信 14 次释放最高 `245 MB`，零误杀）；`RST kill` 在 `06:16:37` 成功清零微信并静默重拉；`mainonly=1` 零插件误抬。
7. **早交 worker、亮屏瘦身、重启定型与逐规则 `nofreeze=0|1`（`v0.9.5` `763f317`，Build `44→45`，已发正式版）**
   - **Build `44`（`8de10ce` / `6b5c60e` / `83c620a`，`tests/test_v095_changes.c`）**：
     - `TARGET_REACHED` / `ABORT` 满 10s 存活监控后，队列非空（`_Atomic g_pulse_queue_nonempty`）或 `DIAG_OFF` 提前交出 worker；
     - `pulse_next_wait_ms()` `APPMON` 直睡 `delay_s`、`jp_lock_change_needs_slow()` 30s 亮灭屏慢扫节流、`appmon_can_fast_only_bg_enter()` 已建档纯 `pulse`/`protect mainonly=1` `8->4` 直走 Tier 1 快轮；
     - `jp_restart_sm_wait_ms()` 约束 `RST_STATE_WAIT_PID` / `RST_STATE_WAIT_SETTLE` 及时定型；
     - `bgkill` 逐规则 `nofreeze=0|1`（`cmd 18` 跃迁施加 + 防 PID 复用核验恢复 `flags=1` + `--probe-freeze` + App Tab 3 开关）。
   - **Build `45`（`763f317`）**：
     - `bgkill_nofreeze_apply()` 排除后台 90/120 系统抬升误标 `nf_was_fg`、跳过 `>=75` 且带 `FROZEN` 位已冻结进程、增加同 PID 30s 冷却（`BGKILL_NOFREEZE_COOLDOWN_SEC`）；
     - `bgkill_nofreeze_clear_bid_pid()` 按 `(bid, pid)` 精确清理 `APPMON TERMINATED` 与 `BGK kill`；
     - `JPBgKillTabVC.m` 规则关闭时隐藏 `· 禁冻结` 标签；
     - `pulse_ctrl_worker_thread()` 新增 `jp_pulse_ctrl_should_yield()` 队列非空提前交出 worker。
   - **Build `45` 真机验收结果（iPhone 11 / iOS 16.4.1，`2026-12-17 23:59:17 → 2026-12-18 18:05:11`，18.10h + 支付宝专项验证）**：
     - `nofreeze` 同 PID 刷屏彻底消除（8 个独立 PID 各恰 1 次 `rc=0`，0 重复）；过夜 6h `energy=0`、`wk_g250=0`；`PULSE_LATE=0`、`PULSE_GONE=0`、`ABORT=0`；亮屏 `RST relaunch` 3 次均 13–14s 定型；支付宝 `nofreeze_restore` 恢复闭环与禁用态 UI 隐藏标签均实测通过。
8. **锁屏慢扫收口、规则卡片双行换行与 5 项轻量修复（`v0.9.6` `6472315`，Build `46→48`，已发正式版）**
   - **Build `46`（`b0e5722`）**：对照组提前让出 `PULSE_SKIP_CTRL` 标 `yield=1` 且不递增日配额；`bgkill_nofreeze_restore_idx()` PID 复用拦截升 `JP_WARN`、`ESRCH` 留 `JP_DEBUG`、失败统一 `rc=-1 errno=%d`；`RST_STATE_WAIT_PID` 强制慢扫阈值放宽至 4s 且等待期不误推进 `g_locked_passes`；UI「· 禁冻结」标签防截断；`M2` `set_priority()` 区分 `ESRCH`（不累计 `g_set_fail_total`）与 `EPERM`。
   - **Build `47`（`1259409`）**：`JPBgKillTabVC` 与 `JPRestartPulseTabVC` 规则卡片副标题支持双行换行显示，避免长规则信息截断。
   - **Build `48`（`6472315`）**：`jp_e2_round_is_idle()` 收口锁屏且 APPMON 启用时对已建档进程的常规重断言不再把全表慢扫压回 30s；`SELF locked_min` 增加跨单整点初步结转。
   - **实机观察记要**：锁屏低功耗达标；`com.xiaomi.miwatch.pro` 活跃夜场景尚未获独立对照样本（留作后续观察项）；同时实机过夜日志（2026-12-21/22）暴露混合亮灭屏跨整点后 `locked_min` 存在 2–10 分钟残余误差（如纯锁屏 `h=2=58`、`h=4=50`），已于 `v0.9.7` 根治。
9. **`SELF locked_min` 本地整点精确切分（`v0.9.7` `bb39443`，Build `49`，已发正式版）**
   - 精修 `SELF locked_min` 统计口径（`src/jetpilotd.c` + `tests/test_v091_idle.c`）：`jp_self_stats_t` 新增本地整点基准 `emit_hour_start_wall` 与单槽结转桶 `carry_hour_start_wall` / `locked_carry_sec`，按 `CLOCK_MONOTONIC` 定段长并在本地 `:00:00` 边界精确切分归属（含 `|skew|<=60s` 边界防越界、`>60s` 墙钟大跳变保护及 `<=60s` 跨整点 NTP 回拨抑制），纯展示统计、零调度干预改动；新增 7 组跨整点/过夜复现/边界回归单测（ASan/UBSan + TSan）。
   - **Build `49` 真机过夜验收实证**（iPhone 11 / iOS 16.4.1，`2026-12-23 00:04:38 → 08:26:23`，约 8.4h）：0 `WARN`/`ERR`/`ABORT`/`PULSE_LATE`/熔断/`set_fail`；`h=0`（00:04 启动含约 1 分钟亮屏）报 `54`，纯锁屏 `h=1..h=6`（`wk_lock=0`，含 `04:40:51 → 05:01:01` 前长后短冲刷）**全部精确输出 `locked_min=60`**，6 小时纯锁屏合计 `slow=18`、`fast=13`、`cpu_ms=302 ms`（约 `50 ms/h`）、`energy=0`；`h=7` 报 `57`。

---

## 4. 进行中

- **当前无进行中的守护逻辑/功能改单，处于 `v0.9.9`（Build `51`）稳跑观察期**（本分支 `docs/v0.9.7-sync` 仅做文档同步）。

---

## 5. 关键决策及理由（不要推翻重议）

1. **禁止使用 `memorystatus_control` 命令号 `3`**：`3` 实为 `MEMORYSTATUS_CMD_GET_JETSAM_SNAPSHOT`，无快照时返回 `0` 且不写缓冲，会读出假 `0` 档。单 PID 查询必须走命令号 `1`（`jp_read_current_entry()`）并校验返回字节数与 `entry.pid`。
2. **`pulse` 水位保持 `L = ceil(fp0 / 0.85)`（Stage-2 `ceil(fp / 0.90)`）+ `<95%×L` 护栏**：严禁直接把 `memlimit_inactive` 设为 `target_mb`，否则触发 XNU `highwater` 误杀。
3. **坚持 `APPMON` 零轮询事件推送**：不引入亮屏高频轮询，保留探针失败回退 20s 慢轮兜底。
4. **严格发版门禁纪律**：预览迭代走 `review/**` 分支自动出包；未经真机验收确认严禁合入 `main` 或打 `v*` Tag；严禁 `--amend` / `--force` 改写已推送历史。
5. **开机/异常自启采用默认关闭的 `SLC` 方案**：仅在用户开启且授予 `AuthorizedAlways` 权限时注册监听。
6. **对推特（`com.atebits.Tweetie2`）等硬基底保活 App 采用「关 `pulse` + 开 `restart` 兜底」**。
7. **4 GB 设备日常保护档位策略**：日常轻保活建议 `32–39`，核心主保活建议 `36–50`，仅在频繁被冲掉时让单个 App 升至 `76–79`（礼让 `UI_SUPPORT 80`）。
8. **iOS 16.4.1 XNU (`xnu-8796.101.5`) `nofreeze` 内核实证约束**：
   - `MEMORYSTATUS_CMD_SET_PROCESS_IS_FREEZABLE (18)` 支持 root / `com.apple.private.memorystatus` 跨 PID 设置 `P_MEMSTAT_FREEZE_DISABLED`（无需新 entitlement），但 XNU 每次调用均写 `os_log`，故只允许在状态跃迁时调用；
   - `MEMORYSTATUS_CMD_GET_PROCESS_IS_FREEZABLE (19)` 仅允许自查（`p == current_proc()`），跨 PID 即使 root 也必返 `EPERM`，严禁跨 PID 调用；
   - 系统守护进程（`isSysProc`）默认带 `P_MEMSTAT_FREEZE_DISABLED`，故恢复 `flags=1` 前必须核验 `uniqueid` + `start_sec/usec` + `memp_is_main_app_binary` + `bid`，杜绝 PID 复用误把系统进程改成可冻结。
9. **`ri_billed_energy` 能耗尖峰处理**：`START` 冷启或 `RST relaunch` 整点会出现 `5×10⁶ ~ 7×10⁷` 级尖峰，后续 `docs/bench-design.md` 版本对比须做尖峰过滤并与 CPU / 唤醒 / 磁盘写入交叉展示。

---

## 6. 已知问题、待办与不能碰的工程红线

### 已在 `v0.9.4` 闭环的历史存量问题
- ~~热删规则残留 `g_applied`~~（已于 `v0.9.4` Build 41 修复）
- ~~`demote` 对 `band=75` 已冻结进程无效拉扯~~（已于 `v0.9.4` Build 41 修复）
- ~~`protect bid:` 未区分主进程与 `/PlugIns/` 扩展~~（已于 `v0.9.4` Build 41 新增 `mainonly=1`）
- ~~守护进程重启偶发 `DUP_INSTANCE`~~（已于 `v0.9.4` Build 41 增加 `flock` 300ms 短退避重试）

### 已知观察项与后续待办
- 观察项：`com.xiaomi.miwatch.pro` 活跃夜场景尚未获独立对照样本，留作 `v0.9.7` 稳跑期间继续观察。
- 第 4 Tab「应用版本对比（性能体检）」：按 `docs/bench-design.md` 分步落地（先守护进程只读采集与单测，再接 `JPBenchTabVC.{h,m}`）。
- 其余未闭环低优技术债：见 `docs/ROADMAP.md`（`L2–L4`、`scripts/verify-artifacts.py` 签名与清单校验加固等）。

### 不能碰的工程红线

- **Root 写盘安全红线（`INT1` + `M1`）**：`/var/mobile/Library/JetPilot/` 下所有 root 写路径必须过 `jp_secure_precheck()` + `open(O_NOFOLLOW)` + `jp_secure_fd_check()` + `jp_atomic_commit()`，禁止裸 `fopen(..., "w")`。
- **锁序铁律**：`s_rule_lock` 与 `s_pulse_mutex` 严禁互相嵌套；`s_appmon_mutex` / `s_diag_mutex` / `s_log_mutex` 为严格叶锁；`APPMON` GCD 回调只写环形队列与非阻塞管道，绝不直接改业务状态。
- **`APPMON` 订阅约束**：规则为空时必须传空 `CFArray` `@[]`，禁传 `NULL`；不订阅 `restart.txt` 独有慢规则防键盘频繁唤醒。
- **`jp_kill_allowed_with_state()` 本体不改**：`tests/test_invariants_prop.c` 穷举校验其 `BAND_FREEZER (75)` 掩码语义；`bgkill` 的 `kill_frozen` 门控必须加在其外层 `bgkill_round()` 调用处。
- **版本号三处同步**：`src/app/Info.plist` 的 `CFBundleShortVersionString`、`CFBundleVersion`（正整数递增）、`src/jetpilotd.c` 的 `#define JP_VERSION` 与 `tests/test_v089_safety_batch1.c` 静态断言必须一致（`scripts/check-release.sh` + CI 强校验）。
- **源码静态断言锚点**：`tests/test_v088_batch1.c`、`tests/test_v089_safety_batch1.c`、`tests/test_v089_build34.c`、`tests/test_v091_idle.c`、`tests/test_v093_fallback.c`、`tests/test_v094_changes.c`、`tests/test_v094_build43.c`、`tests/test_v095_changes.c` 包含精确源码切片断言（含 `tracked_pid` 赋值计数 `pulse=1(helper内)/0(外), rst=3, bgk=4, unk=0`、`jp_prekill_verify(main_pid, main_path)` 距 `kill(main_pid, SIGKILL)` ≤ 30 行、`unresponsive = 0` 恰 4 处、`jp_locked_backoff_next_passes(g_locked_passes, g_locked, wait_reason)` 与 `self_hourly_check(diag_t, &diag_tm, now_mono_start);` 字面）；新字段严禁命名为 `tracked_pid`。
- **禁用词零命中**：`src/` 不得出现 `scripts/check-release.sh` 拦截的历史禁用标识符。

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
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -Itests -Isrc tests/test_invariants_prop.c -o /tmp/jp_test_bin/invariants_prop -lpthread && /tmp/jp_test_bin/invariants_prop
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v094_t"' -Itests -Isrc tests/test_v094_changes.c -o /tmp/jp_test_bin/v094_changes_asan -lpthread && /tmp/jp_test_bin/v094_changes_asan
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v094_b43_t"' -Itests -Isrc tests/test_v094_build43.c -o /tmp/jp_test_bin/v094_build43_asan -lpthread && /tmp/jp_test_bin/v094_build43_asan
gcc -O1 -g -fsanitize=thread -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v094_b43_tsan"' -Itests -Isrc tests/test_v094_build43.c -o /tmp/jp_test_bin/v094_build43_tsan -lpthread && setarch "$(uname -m)" -R /tmp/jp_test_bin/v094_build43_tsan
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v095_t"' -Itests -Isrc tests/test_v095_changes.c -o /tmp/jp_test_bin/v095_changes_asan -lpthread && /tmp/jp_test_bin/v095_changes_asan
gcc -O1 -g -fsanitize=thread -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v095_tsan"' -Itests -Isrc tests/test_v095_changes.c -o /tmp/jp_test_bin/v095_changes_tsan -lpthread && setarch "$(uname -m)" -R /tmp/jp_test_bin/v095_changes_tsan
```

完整全套测试列表见 `.github/workflows/build-jetpilot.yml` 与 `tests/README.md`。

### 7.3 静态发版门禁与 CI 构建 / 发布

```bash
bash scripts/check-release.sh --skip-artifact
gh workflow run build-jetpilot.yml -R csjoyxy/jetpilot --ref <分支名>
```

---

## 8. 凭据与外部服务（仅列名称与位置，不含密钥）

| 外部服务 / 凭据 | 用途 | 存放位置 / 接入方式 |
| :--- | :--- | :--- |
| **GitHub (`csjoyxy/jetpilot`)** | 代码托管、Actions macOS Runner 编译签名（`ldid`）、Release 分发 | VM 通过 `/opt/antigravity/bin/gh` 与 `/opt/antigravity/tokens` 代理注入 |
| **GitHub 私有库 (`csjoyxy/project-handovers`)** | 跨项目交接汇总库（需额外挂载授权） | Antigravity Project Resources |
| **Google Drive (`gdrive` CLI)** | 旧版《JetPilot-项目交接文档.md》备份（「Jetpilot交接文件夹」） | VM `/opt/antigravity/bin/gdrive`（目录 ID：`1PpwgQHJuthq125loHIHjAjz1Onno3HxM`，文件 ID：`1bYMb1fFUlfr1hLL9feLT-OM-ilk2cj7z`） |
| **iOS 设备端持久化目录** | App 与 `jetpilotd` 文件契约（`config.txt` / `pulse.txt` / `bgkill.txt` / `restart.txt` / `diag.txt` / `status.txt` / `daemon.log` 等） | 真机路径 `/var/mobile/Library/JetPilot/`（不入 Git） |

---

## 9. 下一步

1. **稳跑观察**：持续观察 `v0.9.7`（Build `49`）日间与过夜稳定性、`SELF` 指标及 `com.xiaomi.miwatch.pro` 活跃夜对照样本；
2. **第 4 Tab「应用版本对比（性能体检）」**：按 `docs/bench-design.md` 分步落地（先守护进程只读采集与单测，再接 `JPBenchTabVC.{h,m}`）；
3. **低优技术债**：按需清理 `docs/ROADMAP.md` 中残余低优项（`L2–L4`、`scripts/verify-artifacts.py` 签名与清单校验加固等）。
