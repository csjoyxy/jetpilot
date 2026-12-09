# JetPilot 应用版本对比（性能体检）设计文档

> **状态**：方案已定稿，待 `v0.9.2` 过夜验收合入 `main` 并确认 `SELF` 日志中 `ri_billed_energy` 实机读数后启动开发（规划归属 `v0.9.3` / `v0.10.0`）。  
> **日期**：2026-12-09  
> **目标机型与环境**：iPhone 11（4 GB RAM / iOS 16.4.1 / TrollStore 非越狱环境）

---

## 1. 背景与目标

在 4 GB 内存的老旧 iOS 设备上，新版 App 往往伴随更高的内存驻留、后台唤醒与磁盘 I/O 开销。用户需要在「新版功能」与「老设备流畅度/续航」之间做量化权衡，决定保留旧版还是升级新版。

本功能在 JetPilot 现有 `APPMON` 零轮询前后台事件推送与 `proc_pid_rusage(RUSAGE_INFO_V4)` 机制之上，提供**可开关、零常态损耗、纯只读观测**的版本资源归档与新旧版本并排对比能力：

- **默认关闭，零开销**：总开关关闭时，0 额外系统调用、0 磁盘写入、0 电量消耗。
- **自动按版本号分桶**：覆盖升级或降级 App 后自动识别新版本并独立建桶，无需手动建档。
- **归一化横向对比**：消除两次测试时长不一致的偏差，直接给出旧版 vs 新版的红绿涨跌幅。
- **严守只读边界**：绝不修改目标 App 的 Jetsam 档位、内存限额或触发任何 kill/restart 动作。

---

## 2. 核心指标与 XNU 数据来源

所有指标均通过单一 `O(1)` 系统调用 `proc_pid_rusage(pid, RUSAGE_INFO_V4)` 配合 `APPMON` 前后台边界采集，不引入额外私有 API 或新 entitlements：

| 对比维度 | XNU 内核字段（`rusage_info_v4`） | 归一化决策指标 | 说明 |
| :--- | :--- | :--- | :--- |
| **前台内存** | `ri_phys_footprint` + `ri_lifetime_max_phys_footprint` | 前台时间加权均值 (MB) / 内核历史峰值 (MB) | 内核自带进程级历史峰值，低频采样不漏尖峰 |
| **后台稳态内存** | 后台慢轮 `ri_phys_footprint` | 后台时间加权均值 (MB) | 反映切后台后的常驻内存压力 |
| **前台 CPU 负荷** | 前台会话区间 `ri_user_time + ri_system_time` 增量 | 前台每分钟 CPU 耗时（`ms/min`） | 衡量同场景滑动/操作下的性能与发热开销 |
| **后台安分度** | 后台区间 CPU 增量 + `ri_pkg_idle_wkups` + `ri_interrupt_wkups` | 后台每小时 CPU（`ms/h`）+ 每小时唤醒次数 | 识别新版后台常驻偷跑与定时器唤醒暴增 |
| **磁盘写入** | `ri_diskio_byteswritten` 增量 | 活跃期磁盘写入速率（`MB/min`） | 抓新版频繁写缓存、埋点或日志问题 |
| **进程能耗** | `ri_billed_energy`（待实机确认） | 每活跃分钟能耗 / 综合能耗指数 | **待 `v0.9.2` 过夜日志核验**：若 `energy=` 有真实非零读数则直用；若恒为 `0`，改用 QoS 加权 CPU + 唤醒 + 磁盘 I/O 综合指数 |

---

## 3. 文件契约与历史版本存储

复用 `/var/mobile/Library/JetPilot/` 下既有的纯文本文件契约模式，新增 3 个文件：

### 3.1 `bench.txt`（配置契约：App 写，守护进程只读）

守护进程通过 `jp_file_stat_changed()` 门控加载，文件未变时 0 `fopen`。

```text
global on|off
until <unix_ts>
bid:com.tencent.xin
bid:com.atebits.Tweetie2
```

- `global`：总开关，缺省或文件缺失视为 `off`。
- `until`：自动停止时间戳（例如开启后默认 `+86400` 秒即 24 小时自动关闭，防止忘关耗电）；`0` 表示不自动停止，到点后守护进程自动停采并落盘。
- `bid:<bundle_id>`：监控白名单，上限建议 8 个（UI 引导勾选 1–5 个）。

### 3.2 `bench_state.txt`（历史归档：守护进程 `root` 写 `0644`，App 只读）

严格走 `INT1 + M1` 安全写盘链（`jp_secure_precheck` → `open(O_NOFOLLOW)` → `jp_secure_fd_check(..., 0644)` → `jp_atomic_commit`），禁止裸 `fopen(..., "w")`。

按 `(bid, ver, build)` 作为复合主键存储**原始累加量**，确保跨天、跨 App 重启、跨手机重启均可无损续接：

```text
v1
bid|ver|build|first_ts|last_ts|sessions|fg_sec|fg_fp_mb_sec|fg_fp_max|fg_cpu_ms|fg_disk_kb|fg_energy|bg_sec|bg_fp_mb_sec|bg_cpu_ms|bg_wkups|bg_energy
```

- **派生公式**（App 端计算展示）：
  - 前台均内存 = `fg_fp_mb_sec / fg_sec`
  - 后台均内存 = `bg_fp_mb_sec / bg_sec`
  - 前台 CPU 负荷 = `fg_cpu_ms * 60 / fg_sec`（`ms/min`）
  - 后台偷跑 CPU = `bg_cpu_ms * 3600 / bg_sec`（`ms/h`）
  - 后台唤醒频次 = `bg_wkups * 3600 / bg_sec`（次/时）
- **容量封顶**：最多保留 **64 个版本桶**（整文件 `< 8 KB`），满槽时按 `last_ts` 淘汰最久未更新的历史桶。

### 3.3 `bench.req`（App → 守护进程单向指令通道）

与现有 `bands.req` / `bands.req.taken` 同构，避免 App（`mobile`）直接改写 `root` 属主的 `bench_state.txt`：

- `flush`：用户打开第 4 Tab 时发送，守护进程下一轮立即将内存脏数据原子落盘。
- `del|<bid>|<ver>|<build>`：用户在 App 端删除指定旧版本记录时发送，守护进程从内存删除对应桶并立刻落盘。

---

## 4. 省电采样与落盘策略

### 4.1 零额外唤醒采样

- **绝不新增独立定时器或秒级轮询**。
- **前台会话**：利用现有 `APPMON` 推送，收到 `FOREGROUND` 记起点快照，收到 `BG_RUNNING`/`BG_SUSPENDED` 记终点快照并累加差值；若 `APPMON` 不可用则自动降级为慢轮差值采样。
- **后台采样**：直接搭车守护进程已有慢轮扫描，对白名单内运行中进程做一次 `proc_pid_rusage()` 差值累加。
- **零成本版本号读取**：利用 iOS 每次覆盖安装/升级/降级都会更换 `/var/containers/Bundle/Application/<UUID>/` 目录的特性，将 `CFBundleShortVersionString` / `CFBundleVersion` 挂入现有 `app_bid_for_path()` 路径缓存——容器路径不变时 **0 次读 `Info.plist`**，换版本后自动切桶。

### 4.2 搭车落盘时机（内存累加 + `dirty` 脏标记）

| 场景 | 触发条件 | 预期磁盘开销 |
| :--- | :--- | :--- |
| **亮屏采集中** | `dirty == 1` 且距上次落盘 **≥ 15 分钟**，搭车慢轮写入 | ≤ 4 次/小时（每次 ~2–4 KB） |
| **锁屏期间（`g_locked == 1`）** | 推迟至 **≥ 60 分钟**，或在**亮屏解锁首轮**集中落盘 | 锁屏过夜 0–1 次 `fsync`，不打断 AP 深睡 |
| **用户查看页面** | 收到 `bench.req`（`flush` / `del`）时下一轮立即落盘 | 打开页面即见最新数据 |
| **收口事件** | 开关切 `off`、到达 `until` 自动停止、或 `SIGTERM`/退出时 | 绝不丢失最后一截样本 |

---

## 5. App 端 UI 设计（第 4 个独立 Tab）

新增模块 `src/app/JPBenchTabVC.{h,m}`，挂入 `src/app/main.m` 作为底部第 4 个 Tab（名称：**「版本对比」**，图标如 `chart.bar.xaxis` 或 `gauge.medium`），保持前 3 个干预类 Tab 零侵入。

### 5.1 第一层：Tab 主页

1. **顶部「采集总开关」卡片**
   - 关闭态：灰态提示「已关闭 · 零后台开销」。
   - 开启态：显示自动停止时长选择（默认 24 小时 / 可选 12h / 48h / 手动）与剩余倒计时、监控中 App 数量。
2. **监控中的 App 卡片列表**
   - 展示：App 图标 + 名称 + 当前检测版本号（如 `微信 · v8.0.50`）。
   - 摘要行：前台均内存（含峰值）+ 前台 CPU 负荷（`ms/分`）。
   - 多版本速览标签：当该 App 已有 `>= 2` 个版本桶时，底部直接亮出与基准旧版的红绿变化摘要（如 `对比 v8.0.48：内存 +18% · 后台唤醒 +2.1x`）。
3. **底部「添加对比 App」按钮**
   - 复用现有 `JPAppPickerViewController`，支持勾选 1–5 个目标 App。

### 5.2 第二层：单 App「旧版 vs 新版」对比页

1. **顶部双版本选择器**：左侧选基准版（默认最早版本），右侧选对比版（默认最新/当前版本），支持多版本任意两两对比。
2. **核心指标并排对照表**：三列展示「旧版 | 新版 | 变化」；下降标绿、上涨标红、波动 `±5%` 以内标灰。
3. **样本可信度提示**：展示两侧各自的前台分钟数与后台小时数；任一侧前台累计 `< 10 分钟` 时显示浅橙色提示「样本偏少，建议多使用一段时间再对比」。
4. **管理操作**：右上角一键复制纯文本对比报告；底部支持删除指定历史版本记录（通过 `bench.req` `del|...` 执行）。

---

## 6. 工程红线与避坑清单

1. **防 `rusage` 进程重启/PID 复用倒退**：内存中每个监控 App 的基线快照必须绑定 `(pid, ri_proc_start_abstime)`；若任一字段变化，视为新进程实例，重置基线而不做减法，杜绝无符号整数下溢脏数据。
2. **锁序零新增**：采集、累加与落盘全部运行在主循环中，不进入 `APPMON` GCD 回调，也不触碰 `s_pulse_mutex` 与 `s_rule_lock`。
3. **不破坏既有静态断言**：新增代码不得在 `src/jetpilotd.c` 中引入额外的 `unresponsive = 0`、`tracked_pid =` 裸写或禁用词；保持 `tests/test_v089_safety_batch1.c`、`test_v089_build34.c`、`test_v091_idle.c` 全绿。
4. **单测覆盖计划**：新增 `tests/test_bench.c`，纳入 `.github/workflows/build-jetpilot.yml` 的 Linux ASan/UBSan 门禁，覆盖：
   - `bench.txt` / `bench_state.txt` 解析、容错与 64 桶 LRU 淘汰；
   - PID / `start_abstime` 变更重置基线（防倒退）；
   - `until` 到期自动停采与 `bench.req` `flush`/`del` 指令处理；
   - 锁屏延迟落盘与 `global off` 零采样路径。

---

## 7. 后续推进步骤

1. 完成 `v0.9.2 (37)` 真机过夜日志验收并合入 `main`、打 `v0.9.2` Tag。
2. 根据 `v0.9.2` 过夜日志中 `SELF` 行的 `energy=` 实测值，拍板进程能耗列采用 `ri_billed_energy` 直读还是综合能耗指数。
3. 从 `main` 切出预览分支 `review/v0.9.3-bench`，按本文档分两步落地（先守护进程采集与单测，再接第 4 Tab UI），走完 CI 门禁与真机验收。
