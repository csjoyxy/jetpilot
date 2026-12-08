# JetPilot 项目交接文档

> 本文档内容全部基于仓库实际文件、Git 历史及最近会话与真机日志记录整理；未核实项均明确标注「未确认」。

---

## 1. 项目是什么

- **一句话目标**：面向非越狱 TrollStore 环境（目标机型 iPhone 11 / 4 GB RAM / iOS 16.4.1）的 iOS 后台保活与内存治理工具，由 UIKit 管理 App（`src/app/main.m`）与常驻 root 守护进程（`src/jetpilotd.c`）协同提供 **Jetsam 档位保护/降级**、**后台无损内存释放（`pulse`）**、**后台定时清理（`bgkill`）** 与 **超内存自动重启静默重拉（`restart`）**。
- **当前状态**：
  - 线上最新正式 Tag：`v0.8.8`（`06f978e`，`origin/main`）；此前本会话主导验收并正式发版 `v0.8.7`（`e9b0e0e`，Build `31`）。
  - 最新开发分支与用户真机当前运行版本：`fix/v0.8.9-safety-batch1`（`2cc6135`，版本号 `0.8.9` / Build `33`，非发版预览包，尚未合入 `main`）。
  - 刚完成跨 5 天真机日志复盘（2026-11-29 ~ 2026-12-04），已定位 `v0.8.9` 的关键误判 Bug 与优化项并获用户拍板开工，但代码尚未开始改动。
- **最后活动时间**：2026-12-04（最近代码提交 `2cc6135` 时间为 `2026-12-02 16:02:32 UTC`；最近真机日志分析与用户确认开工时间为 `2026-12-03` 下午；交接归档时间为 `2026-12-04`）。

---

## 2. 仓库状态

- **当前分支**：`fix/v0.8.9-safety-batch1`（追踪 `origin/fix/v0.8.9-safety-batch1`）
- **最新提交哈希（本 `HANDOVER.md` 提交前）**：`2cc6135`（完整 SHA：`2cc6135...`，`fix(v0.8.9): V9-AUD4 F1/F2 closure — PLS_OVERRIDE category routing + cat_other_dropped (non-release)`）
- **其他关键分支 / Tag 指针**：
  - `origin/main` & Tag `v0.8.8`：`06f978e`
  - 本地 `main`：`e9b0e0e`（落后 `origin/main` 2 个提交，未 fast-forward）
  - Tag `v0.8.7` & `review/v0.8.7`：`e9b0e0e`
  - `origin/review/v0.8.9-safety-batch1`：`7dc3d6d`
  - `origin/preview/0.8.9-pre2-artifacts`：`1fac363`（预发布 `.tipa` 暂存分支，未确认是否仍需保留）
- **未提交 / 未推送的改动**：
  - 新增 `HANDOVER.md` 之前，`git status` 工作区完全干净（`nothing to commit, working tree clean`），无未提交业务改动。
  - 提交 `HANDOVER.md` 后，该提交位于本地 `fix/v0.8.9-safety-batch1` 分支（尚未推送到 `origin`）。

---

## 3. 已完成（做完并验证过的功能）

1. **进程优先级保护 / 降级 + XNU 单 PID 定向查询（`v0.8.5` 及以前）**
   - `jp_read_current_entry()` 统一使用 `MEMORYSTATUS_CMD_GET_PRIORITY_LIST (1)` 单 PID 分支并严格校验返回字节数与 `entry.pid`。
   - **验证方式**：`tests/test_e1e4.c`（ASan+UBSan 通过）；iPhone 11 iOS 16.4.1 真机 25.6h（`v0.8.5`）及后续多日日志确认 `set_fail_total=0`。
2. **`pulse` 后台无损内存释放黄金警告带 + `95%×L` 护栏 + 2 小时熔断冷却（`v0.8.5`）**
   - `target_mb` 仅作后台触发门槛，实际水位 `L = ceil(fp0 / 0.85)` 命中 XNU `[80%, 100%)` 警告带；逼近 `95%×L` 提前恢复；首次 `GONE` 冷却 `7200s`，冷却后同日再 `GONE` 升级当日结束。
   - **验证方式**：`tests/test_v083.c`（ASan+UBSan）；iPhone 11 真机多日日志（微信单次释放 `45~279 MB`，零 `highwater` 误杀）。
3. **XNU 冷冻室 `BAND_FREEZER (75)` 闲置冻结态精确放行清理/重启 + `JETSAM_STATE` 256 槽扩容（`v0.8.6` `633a67e`）**
   - `jp_is_frozen_idle()` / `jp_kill_allowed_with_state()` 仅对 `band==75` 且实时 `state` 同时置位 `Suspended(0x1)|Frozen(0x2)` 且无 `Assertion(0x40)|Active(0x80)` 放行；同步 `rst_update_cached_priority()`。
   - **验证方式**：`tests/test_v086_batch1.c`（ASan+UBSan）；真机实测 `bgkill` 成功清理 75 档冷冻室抖音（`264 MB`）与 LockdownWhitelist（`73 MB`），同时拦截带 `0x40` 断言的进程。
4. **零轮询事件推送抓前后台 `APPMON` + Build 31 三项过夜打磨（`v0.8.7` `e9b0e0e`，已发布 GitHub Release）**
   - 动态加载 `AssertionServices` `BKSApplicationStateMonitor`，`com.apple.springboard` 启动探针自检 + 非阻塞管道 `wait_events_ms()` + `pulse_next_wait_ms()` 精确倒计时 + 解除 20s 慢轮钳制。
   - Build 31 收口：① `PROC_PIDTBSDINFO` 启动时间核验（`applied_same_proc_instance()`）修复锁屏 AP 深睡 `>240s` 后 `band_seen_mono` 永久过期锁死；② 从 `APPMON` 订阅剔除 `restart.txt` 独有慢规则（如 `com.tencent.wetype`）；③ 预检 `JP_MEMSTAT_SUSPENDED (0x1)` 跳过已挂起进程的 `pulse` 并关闭 5s 快轮门控。
   - **验证方式**：`tests/test_v087_appmon.c`（ASan+UBSan 与 TSan 均通过）；`gcc`/`clang -fblocks` 语法检查零报错；`scripts/check-release.sh` 与 GitHub Actions 验签通过；真机 10.3h 过夜 + 2.5h 日间实测（35/35 次切后台 `lag=0`，`wetype` 唤醒降为 0，微信与小米运动成功超内存重启并静默重拉）。
5. **超重启阈值放行 `pulse` + 诊断通道独立预算 + Kill 前核身 + `BL-021` 无响应停用闸（`v0.8.8` `06f978e` & `v0.8.9` `2cc6135`，另一团队交付）**
   - `v0.8.8` 去掉 `over_restart_thr` 跳过 `pulse` 限制、拆分 `JETSAM_STATE` 独立 40/日预算、新增 `FROZEN_OBS` 观察行。
   - `v0.8.9` 增加 `jp_prekill_verify()`、`restart` 读失败 fail-closed、`BL-021` 连续 2 次无降幅当日停用、分通道 DIAG 预算与 `APPMON` 同状态去重。
   - **验证方式**：`tests/test_v088_batch1.c`、`tests/test_v089_safety_batch1.c`、`tests/test_v089_diag_channels.c`（据提交说明跑通，本会话未在本地重跑 `test_v089_*`）；用户真机 2026-12-01 ~ 2026-12-04 实测日志已回收分析（发现下述第 6 节问题）。

---

## 4. 进行中

- **停在哪一步**：
  - 已完成 `v0.8.9`（`2cc6135`）多日真机日志（`JetPilot-logs-20261202-171628`、`20261203-104333`、`20261204-081658`）的根因定位，并向用户提出了 6 项修复/优化方案（见第 6 节与第 9 节）。
  - 用户已明确批准开工（「感觉你说的都很有道理，你去做吧。对的，小米健康好像会跟我手表失联，可能就是这个原因，也去一起把它修复掉。」），但尚未开始修改任何源码。
- **为什么停**：
  - 用户随后发出本条交接指令，要求先将当前仓库与会话实态整理为根目录 `HANDOVER.md` 并提交，因此刻意保持 `src/` 与 `tests/` 零未测改动，完整交由下一棒按已拍板方案实施。
- **另有一项前置已对齐但暂缓的需求**：
  - 开机 / 异常断电自动拉起守护进程开关（用户已预选「方案 A：CoreLocation 重大位置变更 `SLC` 静默唤醒」，明确不做耗电偏高的 Widget 方案 B，且要求「自启先不做」，排在本次修复之后）。

---

## 5. 关键决策及理由（不要推翻重议）

1. **禁止使用 `memorystatus_control` 命令号 `3`**
   - 理由：`3` 是 `MEMORYSTATUS_CMD_GET_JETSAM_SNAPSHOT`，无快照时内核直接返回 `0` 且不写缓冲区，会造出假 `0` 档。单 PID 查询必须走 `MEMORYSTATUS_CMD_GET_PRIORITY_LIST (1)`（`jp_read_current_entry()`）并校验返回字节数与 `entry.pid`。
2. **`pulse` 水位必须保持 `L = ceil(fp0 / 0.85)` + `95%×L` 护栏，严禁把 `memlimit_inactive` 直接设成 `target_mb`**
   - 理由：`L < fp0` 会直接落入 XNU `limit_exceeded` 分支，不仅 UIKit 收不到内存警告，还会触发 `highwater` 误杀保活 App。
3. **不采用亮屏高频轮询抓取前后台，坚持 `APPMON` 零轮询事件推送**
   - 理由：`BKSApplicationStateMonitor` 实测 100% `lag=0` 且刷前台 App 期间守护进程 0 轮询唤醒，同时保留 `APPMON` 探针失败时自动回退 20s 慢轮的安全兜底。
4. **严格发版门禁纪律**
   - 预览构建推 `review/**` 分支自动触发 CI 出 `.tipa`；**未经用户 iPhone 11 真机实测确认前，严禁合入 `main` 或打 `v*` Tag**；严禁 `--amend` / `--force` 改写已推送历史。
5. **开机自启方案已定为方案 A（`SLC`），不做方案 B（Widget）**
   - 理由：用户确认优先省电，且该功能暂缓至 `v0.8.9` 遗留问题修完后再做。
6. **对推特（`com.atebits.Tweetie2`）等轻度缓存不吐的保活 App 采用「关 `pulse` + 开 `restart` 兜底」策略**
   - 理由：真机对照证实其 `210~260 MB` 为业务匿名脏页硬基底，用户已于 12 月 3 日切换该策略并实测 `restart` 静默重拉效果良好。

---

## 6. 已知问题与坑、不能碰的地方

### 已知问题（来自 2026-12-02 ~ 2026-12-04 真机日志，待修复）

1. **[P0 误判 Bug] `pulse_worker_thread()` 在二次 `OVERRIDDEN` 时漏更新 `fp_ovr`，导致真实大幅释放被误判 `unresponsive` 拉黑全天**
   - 位置：`src/jetpilotd.c` 约 `L5462-L5471` 与 `L5755-L5756`。
   - 实锤案例：`2026-12-03 22:07:18` 币安（`pid=15055`）`fp0=485 MB`，`t=1s` 系统首次改写记录 `fp_ovr=485` 后 `PULSE_REASSERT ok=1`，`t=5s` 实际暴降 `91 MB` 至 `394 MB`，随后系统二次改写直接 `break` 未更新 `fp_ovr`，收尾拿旧 `fp_ovr=485` 算出 `0 MB` 降幅并触发 `BL-021` 拉黑币安一整天。另：`TARGET_REACHED` 后若 `<15s` 用户回前台提前结束只读采样，`fp_final` 也会回退 `fp0`。
2. **[P1 窗口过短] 退后台前 2 秒 `runningboardd` 连续切档冲掉限额，`PULSE_REASSERT` 上限仅 `1` 次导致 2 秒即中止**
   - 推特、币安多次在 `t=1s` 重设、`t=2s` 再被刷掉直接退出（`cpu_ms` 仅 `129~262ms`），建议前 15s 允许重设最多 `3` 次，且 `<5s` 被系统二次改写打断的窗口不计入 `no_drop` 惩罚；并考虑对前 5s 活跃但无降幅的进程实施两阶试探（`85% WARN` → `90% CRITICAL`，保持 `95%` 护栏）。
3. **[P1 耗电空转] `BL-021` `unresponsive` 停用闸与冷却期未接入 `pulse_next_wait_ms()`（已于 build 34/35 修复）**
   - 位置：`src/jetpilotd.c` 约 `L6444-L6466`。被标 `unresponsive` 的 App（如币安）每次切后台仍在 `pulse_check_candidate()` 早退，但 `pulse_next_wait_ms()` 仍打开 25 秒快轮门控连续唤醒 6 次扫全表。
4. **[P1 高频唤醒] 纯 `bgkill` 规则（如 `com.lili.jetbrowser`，`min=60`）每次退后台触发全表慢扫描（已于 build 34/35 修复）**
   - 位置：`src/jetpilotd.c` 约 `L8666-L8667`（`appmon_apply_single_event()` 无条件置 `*need_bg_scan_io = 1`）。12 月 3 日全天 `APPMON` 达 916 次，头号来源为高频切换的 `JetBrowser`。应仅在命中 `protect`/`demote`/已启用 `pulse` 时置 `*need_bg_scan_io = 1`。
5. **[P2 性能] `pulse_get_cur_priority()`（`src/jetpilotd.c:5054-5068`）仍在每次 `malloc` 拉全机进程表（已于 build 34/35 修复）**
   - 应直接复用 O(1) 单 PID 查询 `jp_read_current_band()`。
6. **[P2 需核实] 小米运动健康（`com.xiaomi.miwatch.pro`）与手表蓝牙失联问题**
   - 日志显示其长期处于 `band=40` 或 `band=75, state=0x46`（冷冻但持 `0x40` 蓝牙断言），多次触发 `RST skip=band` 跳过重启，且当前 `config.txt` 中用户已移除了小米运动的 `protect` 规则（仅剩微信与推特两条 `protect`），导致其在后台易被系统压缩/冷冻或蓝牙断连；具体是因内存涨高假死还是因缺少 `protect` 档位被系统冻住失联，**需在修复前结合用户预期进一步确认**（未确认具体失联根因是「缺保活档」还是「需允许带 `0x40` 超内存重启」）。

### 不能碰的工程红线

- **Root 写盘安全红线（`INT1` + `M1`）**：`/var/mobile/Library/JetPilot/` 下所有 root 写路径必须过 `jp_secure_precheck()` + `open(O_NOFOLLOW)` + `jp_secure_fd_check()` + `jp_atomic_commit()`，禁止裸 `fopen(..., "w")`。
- **锁序铁律**：`s_rule_lock` 与 `s_pulse_mutex` 严禁互相嵌套；`s_appmon_mutex` / `s_diag_mutex` / `s_log_mutex` 为严格叶锁；`APPMON` GCD 回调线程只写环形队列与非阻塞管道，绝不直接改业务状态。
- **`APPMON` 订阅禁传 `NULL`**：规则为空时必须传空 `CFArray` `@[]`，传 `NULL` 会订阅全机所有进程。
- **版本号三处同步**：`src/app/Info.plist` 的 `CFBundleShortVersionString`、`CFBundleVersion`（正整数递增）与 `src/jetpilotd.c` 的 `#define JP_VERSION` 必须一致（`scripts/check-release.sh` 强校验）。
- **源码静态断言锚点**：`tests/test_v088_batch1.c` 与 `tests/test_v089_safety_batch1.c` 包含对 `src/jetpilotd.c` 源码片段的静态断言（如 `pulse_set_tracked_pid` 唯一赋值点、`jp_prekill_verify` 调用位置等），改动相关代码时必须同步检查并更新测试。

---

## 7. 怎么跑（以仓库实际脚本与文档为准）

### 7.1 本地语法校验（Linux 环境）

```bash
gcc -fsyntax-only -std=gnu11 -Wall -Wextra -Werror -Itests -include tests/jp_apple_compat.h src/jetpilotd.c
clang -fsyntax-only -fblocks -std=gnu11 -Wall -Wextra -Wno-unused-function -Werror -Itests -include tests/jp_apple_compat.h src/jetpilotd.c
```

### 7.2 本地回归测试套件（见 `tests/README.md`）

```bash
mkdir -p /tmp/jp_test_bin
gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread tests/test_v087_appmon.c -o /tmp/jp_test_bin/t87 && /tmp/jp_test_bin/t87
gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=thread -pthread tests/test_v087_appmon.c -o /tmp/jp_test_bin/t87t && setarch $(uname -m) -R /tmp/jp_test_bin/t87t
gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_v086_batch1.c -o /tmp/jp_test_bin/t86 && /tmp/jp_test_bin/t86
gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_v083.c -o /tmp/jp_test_bin/t83 && /tmp/jp_test_bin/t83
gcc -O2 -std=gnu11 -Wall -Wextra tests/test_v088_batch1.c -o /tmp/jp_test_bin/t88 && (cd tests && /tmp/jp_test_bin/t88)
gcc -O2 -std=gnu11 -Wall -Wextra tests/test_v089_safety_batch1.c -o /tmp/jp_test_bin/t89 && (cd tests && /tmp/jp_test_bin/t89)
gcc -std=gnu11 -Wall -fsanitize=address,undefined -Itests tests/test_e1e4.c -o /tmp/jp_test_bin/te1 && /tmp/jp_test_bin/te1
gcc -std=gnu11 -Wall -fsanitize=thread -pthread tests/test_h1_invariants.c -o /tmp/jp_test_bin/th1 && setarch $(uname -m) -R /tmp/jp_test_bin/th1
gcc -std=gnu11 -Wall -fsanitize=thread -pthread tests/test_t2_rwlock.c -o /tmp/jp_test_bin/tt2 && setarch $(uname -m) -R /tmp/jp_test_bin/tt2
# 白盒 diag 通道测试（按 tests/README.md 需 root 权限运行）：
gcc -O1 -g -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -DCONFIG_DIR='"/tmp/jp_diag_t"' -Itests -Isrc tests/test_v089_diag_channels.c -o /tmp/jp_test_bin/t89d -lpthread
```

### 7.3 静态发版门禁与 CI 构建 / 发布

```bash
# 本地静态门禁（跳过 .tipa 验签，因 Linux 无 Xcode）
bash scripts/check-release.sh --skip-artifact

# CI 完整构建 + ldid 签名 + .tipa 打包 + verify-artifacts.py 验签：
# 见 .github/workflows/build-jetpilot.yml
# 推送到 review/** 分支自动触发构建（仅当 src/**、scripts/** 或 workflow 有改动时）；
# 其他分支可手动触发：
gh workflow run build-jetpilot.yml -R csjoyxy/jetpilot --ref <分支名>

# 正式发版（仅在真机实测通过并获用户确认后）：
# 1) 将 main fast-forward 至验收通过的 commit 并推送
# 2) 打 tag v<版本号> 并推送，Actions 校验 STATUS: VERIFIED 后自动挂载 JetPilot.tipa 至 GitHub Release
```

---

## 8. 凭据与外部服务（仅列名称与位置，不含密钥）

| 外部服务 / 凭据 | 用途 | 存放位置 / 接入方式 |
| :--- | :--- | :--- |
| **GitHub (`csjoyxy/jetpilot`)** | 代码托管、Actions macOS Runner 编译签名（`ldid`）、Release 分发 | 本 VM 通过 `/opt/antigravity/bin/gh` 与 `/opt/antigravity/tokens` 代理注入（Antigravity GitHub 插件） |
| **GitHub 私有库 (`csjoyxy/project-handovers`)** | 跨项目交接汇总库（当前 Project 未挂载该私有库，故本环境无访问权限） | 需在 Antigravity Project Resources 中额外挂载并授权 |
| **Google Drive (`gdrive` CLI)** | 曾上传旧版《JetPilot-项目交接文档.md》至用户云盘根目录「Jetpilot交接文件夹」 | 本 VM 通过 `/opt/antigravity/bin/gdrive` 与 `/opt/antigravity/tokens/gdrive/token.json` 接入（目录 ID：`1PpwgQHJuthq125loHIHjAjz1Onno3HxM`，文件 ID：`1bYMb1fFUlfr1hLL9feLT-OM-ilk2cj7z`） |
| **iOS 设备端持久化目录** | App 与 `jetpilotd` 文件契约（`config.txt`/`pulse.txt`/`bgkill.txt`/`restart.txt`/`diag.txt`/`status.txt`/`daemon.log` 等） | 真机路径 `/var/mobile/Library/JetPilot/`（不入 Git） |

---

## 9. 下一步（接手者先做的 3 件事）

1. **基于 `fix/v0.8.9-safety-batch1`（`2cc6135`）落地用户已批准的 5 项核心修复并推 `review/v0.8.9`（或 `review/v0.8.10`，版本号需先与用户确认）出包**：
   - 修复 `pulse_worker_thread()` 中二次 `OVERRIDDEN` 漏更新 `fp_ovr` 及 `TARGET_REACHED` 早退 `fp_final` 误判 `unresponsive` 的 P0 Bug；
   - 将前 15s `PULSE_REASSERT` 上限由 `1` 次提升至 `3` 次（`<5s` 二次打断不计 `no_drop`），并加入「前 5s 活跃无降幅时 `85% WARN -> 90% CRITICAL` 两阶试探（保 `95%` 护栏）」；
   - 将 `unresponsive` 停用态与 `n_min` 冷却期接入 `pulse_next_wait_ms()` 彻底关闭 25s 无效快轮门控；
   - 在 `appmon_apply_single_event()` 中限制仅命中 `protect`/`demote`/已启用 `pulse` 时置 `*need_bg_scan_io = 1`，消除纯 `bgkill` 应用（如 `JetBrowser`）退后台的突发全表扫描；
   - 将 `pulse_get_cur_priority()` 替换为 O(1) `jp_read_current_band()`。
2. **明确并落盘小米运动健康（`com.xiaomi.miwatch.pro`）手表蓝牙失联修复方案**：
   - 核实用户是希望恢复 `protect` 保活防止被系统冻结，还是在 `restart` 中为其增加允许重启带 `0x40` 断言（`band=40` / `75`）进程的可选开关，确认后再落代码，避免破坏既有 `S1-S6` 保护真后台任务的默认安全红线。
3. **补齐本地全量回归与静态断言，走完 CI 验签与真机实测后再决定是否合入 `main` 发版**：
   - 同步更新 `tests/test_v089_safety_batch1.c` / `tests/test_v087_appmon.c`（确保既有源码静态断言不失效且新增上述 5 项修复的回归用例），跑通 `gcc` + `clang -fblocks` + ASan/UBSan/TSan + `scripts/check-release.sh --skip-artifact`，推送预览分支待 GitHub Actions `STATUS: VERIFIED` 后交用户装机实测。
