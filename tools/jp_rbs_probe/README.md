# `jp_rbs_probe` — JetPilot B2 Phase 1 真机探针操作手册

独立原生 arm64 Objective-C (ARC) CLI 探针，用于在 **iPhone 11 / iOS 16.4.1（Dopamine RootHide + TrollStore）** 上 10 分钟内完成 **路线 A（零注入 root CLI 持 `RunningBoardServices` 权限）** 可行性实测，不改动现网 `jetpilotd` / `JetPilot.app`。

## 内置安全护栏（不可绕过）

- 运行期 `dlopen` 加载 `RunningBoardServices.framework`，零静态链接私有框架；
- 超时仅用 `RBSDurationAttribute +invalidateAfterInterval:`，绝不终止目标进程；
- 硬拒绝**真正冻结在闪存**的进程（`F=1 T=0`，即 `0x002` 置位且 `0x004 kMemorystatusWasThawed` 未置位，如 `0x3`）、前台进程（`band >= 100`）、非用户 App 路径、系统内存高压（`pressure >= 2`）；
- 对已解冻回 RAM 的进程（`F=1 T=1`，如 `0x7`：`SUSPENDED | FROZEN | WAS_THAWED`，因 XNU `0x002` 在首次冻结后终身粘滞不清除，解冻回 RAM 会置位 `0x004`）正常放行，不误拒；
- 绝不修改 Jetsam `band`；`--pulse` 严守非 fatal `L = ceil(fp / 0.85)` 且 `< 95%` 硬护栏；`SIGINT`/`SIGTERM` 或退回前台时无条件恢复 `memlimit` 并 `invalidateSyncWithError:`。

## 实测基线结论（v2 更新）

- iPhone 11（iOS 16.4.1 / Dopamine RootHide）已实机验通 **路线 A（零注入）**：`com.apple.runningboard.assertions.frontboard` + `com.apple.frontboard:Bootstrap-Background` → `T_ACQ ok=1 (0–3ms)`、`0.5s` 解挂 `S=0 / ACT=0`、`overrides=0`、`kgyouth` 实降 `17.2 MB`（`370ms` CPU、`3.5s` 判稳、`restore_ok=1`、`0.5s` 秒回 `S=1`）；
- `com.apple.runningboard.primitiveattribute` 会被 `RBEntitlementManager._restrictedEntitlements` 过滤拦截，实测真正放行的是 **`com.apple.runningboard.assertions.frontboard`**（包含于 `jp_rbs_probe`；本分支保持 CI workflow 与 `entitlements-probe-min.plist` 不变，验证最小增量 `+1 assertions.frontboard` 时可直接在手机上用 `ldid` 对临时副本签名验证）；
- `--mode auto` 默认优先尝试 `domain`（默认 `com.apple.frontboard:Bootstrap-Background`）→ `primitive` → `legacy`。

---

## 一、部署到 iPhone 11（RootHide 环境）

1. 从 GitHub Actions `build-b2-probe` 下载 artifact **`jp-rbs-probe-arm64`**（含 `jp_rbs_probe`、`jp_rbs_probe_min`、`SHA256SUMS.txt`）。
2. 通过 SSH / Filza 放入 RootHide 临时目录（例如 `$(jbroot)/tmp/jp_probe/` 或 `/var/mobile/tmp/jp_probe/`），以 **root** 身份执行校验与赋权：

```bash
cd /var/mobile/tmp/jp_probe   # 或你的 <jbroot>/tmp/jp_probe
sha256sum -c SHA256SUMS.txt   # 若无 sha256sum 可用 shasum -a 256 -c SHA256SUMS.txt
chmod 755 jp_rbs_probe jp_rbs_probe_min
```

> 提示：请用 `sudo` 或 root shell 运行（启动头 `PROBE_START` 应显示 `uid=0 euid=0`）。

---

## 二、4 步真机实测（10 分钟拿齐全部硬数据）

### 第 1 步：枚举存活用户 App，挑选测试目标

```bash
./jp_rbs_probe --list
```

寻找满足以下条件的非关键 App（建议先测 **Swiftgram**，确认安全后再测 **微信 WeChat**）：
- `BAND < 100`（如 `30` 或 JetPilot 保护的 `90`）；
- `STATE` 为 `S=1` 且**未真冻结在闪存**（`F=0` 如 `0x1`，或已解冻回 RAM 的 `F=1 T=1` 如 `0x7` 均可放行；仅 `F=1 T=0` 如 `0x3` 属于真冻结在闪存，会被硬拒绝）；
- `FP_MB >= 120`（便于观察真实内存下降）。

> 可选只读检查单进程基线（不申请任何断言）：
> ```bash
> ./jp_rbs_probe --app Swiftgram --mode inspect
> ```

### 第 2 步：探针 1 — 完整权限集只读唤醒（不改 `memlimit`）

先对非关键 App（如 Swiftgram）执行 8 秒短唤醒 + 5 秒释放后观察：

```bash
./jp_rbs_probe --app Swiftgram --mode auto --duration 8 --post 5
```

重点记录输出行：
- `T_TRY` / `T_ACQ`：`primitive` / `domain` / `legacy` 哪一种返回 `ok=1`；若失败保留完整 `err="domain=... code=... desc=..."`；
- `TICK`：`S` 是否从 `1 → 0`、`ACT` 是否变 `1`、`A` 是否变 `1`、`band` 是否被 `runningboardd` 改写、`act`/`inact` 限额有无被改写；
- `POST`：释放后几秒 `S` 回到 `1`（`susp_back_s`）、`band` 与 `memlimit` 最终值。

确认 Swiftgram 表现正常后，再对微信跑一次同样只读探测：

```bash
./jp_rbs_probe --app WeChat --mode auto --duration 8 --post 5
```

### 第 3 步：探针 1b — 最小增量权限对照（可选：验证仅加 1 项 `assertions.frontboard`）

用完整版 `./jp_rbs_probe` 测通后，如需验证生产 `jetpilotd` 是否仅需新增 1 项 `com.apple.runningboard.assertions.frontboard`，可在手机 `/tmp/` 复制一份用 `ldid` 仅签 6 项基线 + `com.apple.runningboard.assertions.frontboard` 实跑对照。

### 第 4 步：探针 2 — 完整版验证非 fatal `--pulse`（先 Swiftgram，后微信）

**前置条件**：确认 `acq_ok=1` 且 `woke_susp0=1`（确实解挂 `S=0`），且目标状态非真冻结（`0x3` 拒，`0x7` 已解冻在 RAM 放行）。

1. 先在 Swiftgram 上实测 `--pulse inactive`（默认 `--mode auto` 直走 `com.apple.frontboard:Bootstrap-Background`）：
   ```bash
   ./jp_rbs_probe --app Swiftgram --duration 10 --post 5 --pulse inactive
   ```
   关注 `PULSE_SET readback_ok=1`、`PULSE_OVERRIDE` 次数、`fp_pre → fp_min → fp_post`、`drop_mb`、`cpu_ms`、`MEMLIMIT_RESTORE ok=1`。

2. **仅当** Swiftgram 在 `TICK` 中出现 `ACT=1`（内核按 `memlimit_active` 判定）且 `--pulse inactive` 释放量为 0 时，再在 **Swiftgram** 上对照测试非 fatal `active-soft`（切勿直接首发在微信）：
   ```bash
   ./jp_rbs_probe --app Swiftgram --duration 10 --post 5 --pulse active-soft
   ```

3. Swiftgram 确认 `MEMLIMIT_RESTORE ok=1`、无崩溃、无异常 CPU 飙升后，再测试微信：
   ```bash
   ./jp_rbs_probe --app WeChat --duration 10 --post 5 --pulse inactive
   ```

---

## 三、路线 A / B / C 判定矩阵

| 实测现象（对照 `SUMMARY` 与 `T_ACQ`/`TICK`/`POST`） | 结论 | 下一步决策 |
|---|---|---|
| `jp_rbs_probe_min` `acq_ok=1`、`woke_susp0=1`、`--pulse inactive`（或 `active-soft`）稳定 `drop_mb >= 20–50MB`、`MEMLIMIT_RESTORE ok=1`、释放后 `susp_back_s <= 5s` 且 `band` 无异常降档 | **路线 A（最优，最小权限 0 注入）直通** | 仅向 `jetpilotd` 增加 1 个 `com.apple.runningboard.assertions.frontboard` entitlement，进入 B2 守护进程集成设计 |
| `jp_rbs_probe`（完整权限集）`acq_ok=1` 且 `woke_susp0=1`，但 `jp_rbs_probe_min` 被拒（`EPERM` / entitlement missing） | **路线 A（完整权限集 0 注入）可行** | 复核精确缺失的 1–2 个 entitlement，再评估是否纳入 `jetpilotd` |
| 两版 `T_ACQ` 均被 `runningboardd` 拒绝（如校验 `SpringBoard` / 系统进程身份或 code-signing identity，无法通过 standalone root CLI 申请） | **路线 A 不可行 → 转路线 B** | 评估轻量越狱侧桥接（由受信任系统宿主代签短时 RBS 断言）或停止唤醒路线 |
| `T_ACQ ok=1` 且 `woke_susp0=1`，但目标 App 被 `runningboardd` 强行改写 `band` / `memlimit`（高频 `PULSE_OVERRIDE`）或唤醒后 CPU 暴涨且 `drop_mb ≈ 0` | **收益不足 → 转路线 C** | 放弃对已挂起 App 强行唤醒脉冲，保留现有「刚退后台未挂起窗口内脉冲 + 保护白名单 / 超限静默重启」策略 |

> 测完请直接把终端完整日志（含 `PROBE_START` 到 `SUMMARY`）发回分析，用于拍板 B2 第二阶段方案。
