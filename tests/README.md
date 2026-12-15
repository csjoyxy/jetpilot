# tests/ — 守护进程回归 harness（Linux 侧本地验证）

本目录是批次1（T1/T2/T3）与批次2（E1/E4）关键修复的**可复现回归证据**。四个
主 harness 的被测函数/片段逐字节提取自 `src/jetpilotd.c`（提取锚点见文末），
私有/不可移植 API 用可编程 mock 替换，全部断言可审计。

**stub 头声明**：`notify.h`、`CoreFoundation/`、`dispatch/`、`mach/`、`sys/`、
`jp_apple_compat.h` 仅为 Linux 侧 `gcc -fsyntax-only` 语法校验 `src/jetpilotd.c`
提供的 Darwin 头替身。**它们不参与 iOS App / daemon 的任何构建**（iOS 构建走
theos 真实 SDK，见 `.github/workflows/build-jetpilot.yml`），也不进入 tipa 产物。

## 一、harness 一览与覆盖映射

| 文件 | 对应任务 | 覆盖路径 |
|---|---|---|
| `test_h1_invariants.c` | 批次1 T1 · H1 并发原子性 | pulse spawn/join 守卫与 worker 收尾序列（与源码逐行对应）：running(release/acquire) 权威信号、旧 worker 收尾中绝不 spawn（defer）、句柄永不覆写、running==0 ⇒ 逻辑态已清、defer 时队列条目保留 |
| `test_t2_rwlock.c` | 批次1 T2 · H2 规则数组撕裂读 | 重启阈值读锁片段（锁内只读、锁外判断、单次 unlock）三条路径语义；8 reader × 20000 次三路径轮换 + 2 writer 并发无死锁；结束锁平衡（tryrd/trywr 立即成功） |
| `test_m1_commit.c` | 批次1 T3 · M1 原子写统一 | `jp_atomic_commit` 全行为：成功写入（fsync→rename→目录 fsync）、覆盖、rename 失败（tmp 清理+旧文件完整）、空指针防御、目录 fsync 可用性 |
| `test_e1e4.c` | 批次2 E1/E4（+P2/P3 修复） | A applied 语义回归（set/set_ex/find/prune/remove/creates 计数）；B/B2 快轮漂移矩阵（RAISE/DEMOTE/系统抬档 SKIP/无身份只确认存活）与 sys_band 动作前记录；C/C2 cmd3 立即与**部分进度**异常降级（seen 残留清零、不 prune、下一轮死条目剪除）；D listscan（只遍历已知 pid、get_list 失败→SLEEP）；E 启动探测与 JP_E4_PROBE_FAIL / JP_FAST_SCAN 注入；F SLEEP/LEGACY 纯休眠分发；G P2 恢复路径（慢轮成功回升 LISTSCAN、env 强制除外） |
| `test_v083.c` | v0.8.3 审计返工（自包含逻辑模型） | Ltarget 窗口守卫（含返工前 95%L 首秒 ABORT 负向对照）、self_written 魔数与非法值拒绝、delay_s=0 判定、按 bid 恢复熔断 streak、门控快轮开合。非源码逐字提取，真机行为仍需真机验收 |
| `test_v086_batch1.c` | v0.8.6-batch1（自包含逻辑模型 + 负向对照） | A1 回退链（TTL 过期 + trusted + cur==band 各真假组合）、A2 只取证行格式与零判定字段、A3 慢轮收尾重算后休眠钳 <=5s、A4 off 规则无 BG_EST/rule_off、B0 delay 起点与 too_late 不互相污染、`bg_lag_max=0` 渲染非 NA、C2 两路计数和值兼容、C3 epoch 缓存复用/失效；每项均有"修复前"负向对照。不替代真机日志验收 |
| `test_v087_appmon.c` | v0.8.7 APPMON（自包含逻辑模型） | 零轮询事件订阅名单过滤、空数组订阅语义、fallback 路径、慢轮与 APPMON 事件协同 |
| `test_v088_batch1.c` | v0.8.8 第一批 + R1 返工（自包含逻辑模型 + 负向对照 + 源码静态断言） | BL-016 两处 over_thr 放行 + 25s 死线不放宽 + 原因每 bid 每天可见；BL-015 JETSAM 独立 40/日预算不挤占 PULSE 300/日；R1 P2-1 JETSAM 超限独立计数、`diag_budget` 只反映 PLS；BL-017 daymax 每 bid 每天一行且 status today 不变；`FROZEN_OBS` 只在 75/0x40\|0x80 fail-closed 时输出且不放行 kill；R2/R3 P3-b obs 环 256 槽覆盖 160 键（5 tag×32 bid）零重复；R1 P2-3 源码锚点断言——只改一处 over_restart_thr 必失败。不替代真机日志验收 |
| `test_v089_safety_batch1.c` | v0.8.9 安全批（自包含逻辑模型 + 负向对照 + **源码切片静态断言**） | BL-021 fp 序列三态判定（近目标豁免写进函数本体、连续 2 次无降幅置位到 EOD、单次有效降幅只清连击、不读 PULSE_OVERRIDE）、`tracked_pid` 变更清三字段 + 同 pid 回前台不清 + APPMON-first 先于 pulse_round（A19-a/b/c/d/f 与 C1/C2/C3 负向对照）、配置两阶段只改本 bid 自身字段。**静态断言全部读源码切片**：A1/A2/A5 `jp_prekill_verify` 恰 1 定义 + 恰 2 调用、两调用各在按内容定位的 `kill(main_pid,SIGKILL)` 前 30 行内、函数体禁用符号 0 命中、三个失败返回字面量齐备且 `return e;`/`return errno;` 0 命中、BL-021 闸只在 `pulse_check_candidate`（其余两函数各 0、闸在 delay 之前）；A6①/② `pulse_load_config` 的 wrlock→unlock 窗口无 `s_pulse_mutex` 且清除调用恰 1 次在 unlock 之后；A6③=4；A19-e **全文件按持有者类型**扫描（helper 外 `pulse_app_state_t.tracked_pid` 直接赋值 0，rst 3 / bgkill 4 同名字段排除，空白容忍 `tracked_pid=` 亦命中）；A19-f APPMON 锁内 helper；A3 按内容定位 kill 行（窗口 30 行）；BL-021 三处字面锚点（阈值 2/2、EOD 23:59:59、`time(NULL) < unresponsive_until`）；A14 常量值（25s=25 / 95% / BAND_FREEZER=75）；A20 `state=NA` 二态渲染、obs 256 槽覆盖 160 键（5 tag×32 bid）、version 0.8.9。**已删除恒返回 0 的 `verify_pre_failopen()` 无判别力负向模型**，fail-open 负向改由源码断言判定。不替代真机日志验收 |
| `test_v089_diag_channels.c` | V9-DEV-R2 diag 通道（**白盒** `#include "jetpilotd.c"`，需 root 落盘 daemon.log） | 分路预算（diag_set_cat_caps 随 diag_load_config/diag_reset_day 双接入点生效；500×PLS_SKIP 只压 PLS_SKIP 自己的 300/日，APPMON/JETSAM 不被挤占，dropped=203 精确）、JETSAM 独立 40/日且 `cat_jetsam_dropped` 镜像与 `diag_jetsam_drop` 分离、PLS_SKIP `(bid,bg_session,reason)` 去重（闩锁不进 diag_latch、终态 PLS_FINAL 保留且首态/终态原因齐）、APPMON 只状态变更打行 + **drain 全链路**业务 `need_bg_scan` 无条件推进（日志去重零判定副作用的负向对照：把 apply 短路在日志闸内必 FAIL）、每条 DIAG 行恰一个 `day=`/`hh=`、跨日重置（计数+预算重建）、diag.txt 非法值回落 off 且等级恢复后预算重建。**FIX1（V9-AUD4 闭合）**：[8] PLS_OVERRIDE 专属类别归因——305× 只压本类 300/日（dropped=5）不污染 OTHER，**源码静态断言**唯一发射点必须 `DIAGLOG_PLS_OVERRIDE(` 且禁回退 plain `DIAGLOG(`（MUT-F1 回退必 FAIL）；[9] OTHER 桶丢弃可见——310× plain DIAGLOG 超 300/日 → `cat_other_dropped=10` 计入 diag_budget，DIAG_STATS 行 7 个 `cat_*_dropped` 字段齐备且与桶同值（MUT-F2 删字段必 FAIL）。含 Darwin API 链接桩（stub 头仅声明）。不替代真机日志验收 |
| `test_v089_build34.c` | v0.8.9 Build 34/35 实机日志修复与评审收口（**白盒** `#include "jetpilotd.c"`，含可控 `memorystatus_control` mock + 模型 + 源码静态断言） | `pulse_get_cur_priority()` O(1) 单 PID 定向查询与 `ESRCH` 处理；`calc_pulse_limit_stage2()` `ceil(fp/0.90)` 安全边界；`pulse_next_wait_ms()` 跨日校验、`unresponsive` 有效期及冷却/日上限无对照组配额时关闭 5s 快轮门控；`appmon_is_slow_bgkill_only()` 排除 `protect`/`demote`/`pulse`/`restart` 后对纯慢速 `bgkill(min>0)` 跳过全表慢扫描；`restart_load_config()` 可选 `assert=0|1` 解析与 `[BAND_IDLE, BAND_PROTECT_DEFAULT)` 门禁；二次 `OVERRIDDEN` `fp_final` 真实降幅、早退 `TARGET_REACHED`、`<5s` 豁免 `PD_NO_DROP`、`escalated=1` 回读后置位及 `PLS_OVERRIDE` `reassert=0` 复位源码锚点 |
| `test_invariants_prop.c` | v0.9.0 不变量穷举 + 20 万次随机属性测试（**白盒** `#include "jetpilotd.c"`） | (a) `fp` 穷举 `[1,16384]` 水位与 `<95%` 护栏及单调性；(b) `band[-10..200]×state[0..255]×known[0..1]` 穷举 `jp_kill_allowed_with_state()` fail-closed 语义（含 `band < BAND_IDLE`）；(c) 10 万次随机 `pulse_no_drop_judge()`；(d) 5 万次随机时钟 `pulse_circuit_on_gone()`/`pulse_circuit_skip_reason()` 冷却与跨日过期；(e) 5 万次随机状态 `pulse_next_wait_ms()` 区间 `[1, default_secs*1000]` 与 `unresponsive` 关门 |
| `test_v091_idle.c` | v0.9.1 / Build 36 空转/唤醒修复与 `SELF` 自计量（**白盒** `#include "jetpilotd.c"`，`JP_TEST_LOG_SINK` 编译期测试桩） | F1 `load_config()`/`should_stop()` 共享 `s_config_stamp` 门控与读失败零半更新；F2 缺失配置沿用旧规则与 `g_applied`（零 `RETURN`/零 `sleep(5)`/边沿 1 WARN + 1 INFO）；F3 锁屏退避 `10,10,60,120,180`（`< JP_SNAPSHOT_TTL_SECS`）及 5 类重置、门控优先；`SELF` 7 类唤醒、`DIAG_OFF` 独立输出、`pulse_calc_cpu_ms` 复用、小时清零与 TSan 并发原子累加 |
| `test_v094_changes.c` | v0.9.4 / Build 41–42 冻结门控与 4 项修复回归（**白盒** `#include "jetpilotd.c"`） | A1 全局 `kill_frozen=0\|1` 解析与外层门控；B1 热删规则清理 `g_applied`；B2 慢/快轮 `demote` 跳过 75 冻结态；B3 `jp_flock_ex_nb_retry` 真锁竞争；B4 `protect mainonly=1` 解析/过滤与 24h 回落隔离；App 端源码锚点 |
| `test_v094_build43.c` | v0.9.4 / Build 43 日志修复与省电/O(1) 快检回归（**白盒** `#include "jetpilotd.c"`） | P2 `jp_slow_apply_cfg_rules()` `RAISE`/`LOWER` 同步更新 `plist.cur`；P1 单调时钟 60s/10s worker 截断与采样槽位窗口 + 源码锚点；APPMON 3 层路由（`4->2`/`2->4` Tier 1 轻唤醒与睡眠定时恢复 + TSan 并发入队出队）；`below_target_this_bg` 关闭 5s 快轮门控而不阻断慢轮；`pulse_fast_gate_try_direct()` O(1) 直查（零 `get_list`）及 5 类 fail-closed 回退 + `rst_ensure_app_procs` `n_pidpath` 计量 |
| `test_v095_changes.c` | v0.9.5 / Build 44 省电优化、重启定型与逐规则 `nofreeze`（**白盒** `#include "jetpilotd.c"`） | `TARGET_REACHED` 满 10s 提前交出 worker + `_Atomic g_pulse_queue_nonempty` TSan 并发；`pulse_next_wait_ms` `APPMON` 直睡 `delay_s`、`jp_lock_change_needs_slow` 30s 亮灭屏慢扫节流、已建档纯 `pulse`/`protect mainonly=1` `8->4` 直走 Tier 1；`jp_restart_sm_wait_ms` 10s 定型门控；`bgkill` `nofreeze=0\|1` 解析、cmd 18 施加/防重复/多入口恢复及 PID 复用（系统进程/重启/异 App）负向拒写测试 + App/daemon 源码锚点 |

### v0.8.9 静态断言能力边界（据实声明）

v089 的源码断言是**文本切片判定**，不是编译产物/运行时验证；判定依据为 `JP_SOURCE`
指向的 `src/jetpilotd.c`。已实现的能力见上表；以下为**明确未实现/遗留**，不得按已覆盖理解：

- **P3-4 `jp_obs_fail_closed` 的 once-per-day key 未含 `which`（遗留，需改 daemon）**：
  当前键为 `obs_log_once_per_day(bid, reason)`，同一 bid 同日 RST/BGK 的同名 reason
  （identity_fail / read_fail）只保留首行，取证可能缺一路。本卡只改测试/文档、
  `src/jetpilotd.c` 零 diff，故**不在本卡修复**；留待后续批次改 daemon 的 key 后再同步补断言。
- 行为模型（A7–A11、C1/C2/C3）为自包含逻辑副本，不是源码逐字提取；「半修不可检出」
  由上面的源码静态断言兜底，真机日志判读仍需验收。
- A19-e 的类型解析依赖函数内 `<holder type> *<var>` 声明按列首 `}` 划定函数边界；
  若 daemon 后续引入跨作用域别名/宏生成的持有者指针，需同步维护该解析器。

## 二、负向 / 文档性用例

| 文件 | 性质 | 预期 |
|---|---|---|
| `test_t2_oldbug.c` | **负向用例**（批次1 T2 修复前缺陷复现） | 把 reader 换成旧双解锁变体跑同一并发压力。**运行会挂死（writer 在 wrlock 上永久阻塞）= 预期结果**，证明 T2 harness 具备检出该类 bug 的能力（负向验证：harness 对旧缺陷报挂死、对新代码报通过）。请用 `timeout` 包裹运行 |
| `jp_stale_seen.c` | **文档性用例**（批次2 P2 seen 残留缺陷复现） | 自包含迷你模型（非源码提取）：断言 pre-fix 逻辑下「cmd3 部分进度后异常降级、轮间退出 pid 被 listscan+prune KEPT」的泄漏确实发生，以及 seen 清零后确实剪除。运行通过；生产路径回归在 `test_e1e4.c` 场景 C2 |

## 三、怎么跑（Debian/Ubuntu，gcc ≥ 12；任何有 glibc/pthread 的 Linux 均可）

```bash
cd tests
mkdir -p /tmp/jp_test_bin

# --- 批次1 T1：H1 状态机不变量（普通 + TSan） ---
gcc -O2 -std=gnu11 -Wall -Wextra test_h1_invariants.c -o /tmp/jp_test_bin/h1 -lpthread
/tmp/jp_test_bin/h1
gcc -O1 -g -fsanitize=thread -std=gnu11 test_h1_invariants.c -o /tmp/jp_test_bin/h1t -lpthread
setarch $(uname -m) -R /tmp/jp_test_bin/h1t     # TSan 需关闭 ASLR（vm.mmap_rnd_bits 过高的内核）

# --- 批次1 T2：H2 锁平衡（普通 + TSan） ---
gcc -O2 -std=gnu11 -Wall -Wextra test_t2_rwlock.c -o /tmp/jp_test_bin/t2 -lpthread
/tmp/jp_test_bin/t2
gcc -O1 -g -fsanitize=thread -std=gnu11 test_t2_rwlock.c -o /tmp/jp_test_bin/t2t -lpthread
setarch $(uname -m) -R /tmp/jp_test_bin/t2t     # 退出码 0 且无 ThreadSanitizer 警告

# --- 批次1 T2 负向用例（预期挂死，用 timeout 包裹） ---
gcc -O2 -std=gnu11 test_t2_oldbug.c -o /tmp/jp_test_bin/t2old -lpthread
timeout 20 /tmp/jp_test_bin/t2old; echo "exit=$?"   # exit=124（超时杀）= 预期

# --- 批次1 T3：M1 提交助手 ---
gcc -O2 -std=gnu11 -Wall -Wextra test_m1_commit.c -o /tmp/jp_test_bin/m1
/tmp/jp_test_bin/m1

# --- 批次2 E1/E4：applied/快轮/兜底链/恢复 ---
gcc -O2 -std=gnu11 -Wall -Wextra -Wno-unused-variable -Wno-unused-function \
    test_e1e4.c -o /tmp/jp_test_bin/e1e4
/tmp/jp_test_bin/e1e4     # 九场景 A/B/B2/C/C2/D/E/F/G 全过
# （-Wno-unused-*：E1 块里主循环在用的全局在 harness 内不可达，属提取边界，非告警信号）

# --- v0.8.6-batch1 逻辑模型 + 负向对照 ---
gcc -O2 -std=gnu11 -Wall -Wextra test_v086_batch1.c -o /tmp/jp_test_bin/v086
/tmp/jp_test_bin/v086          # ALL v0.8.6-batch1 MODEL TESTS OK

# --- v0.8.7 APPMON / v0.8.8 第一批可观测性模型 ---
gcc -O2 -std=gnu11 -Wall -Wextra test_v087_appmon.c -o /tmp/jp_test_bin/v087
/tmp/jp_test_bin/v087          # ALL v0.8.7 APPMON TESTS OK
gcc -O2 -std=gnu11 -Wall -Wextra test_v088_batch1.c -o /tmp/jp_test_bin/v088
/tmp/jp_test_bin/v088          # ALL v0.8.8 BATCH1 MODEL TESTS OK
# 注：v088 的 [6] 源码锚点断言需读到 jetpilotd.c：
#   从 tests/ 目录运行会命中 ../src/jetpilotd.c；从仓库根运行命中 src/jetpilotd.c；
#   其他工作目录请用 JP_SOURCE=/abs/path/to/src/jetpilotd.c 指定。读不到即 FAIL（不静默通过）。

# --- v0.8.9 安全批：fp 序列 / tracked_pid / 静态断言 ---
gcc -O2 -std=gnu11 -Wall -Wextra test_v089_safety_batch1.c -o /tmp/jp_test_bin/v089
/tmp/jp_test_bin/v089          # ALL v0.8.9 SAFETY BATCH MODEL TESTS OK
# 同样读取 ../src/jetpilotd.c（或 JP_SOURCE 指定）。源码静态断言读不到即 FAIL，
# 覆盖 A1/A2/A5（jp_prekill_verify 1 定义+2 调用/30 行内/禁用符号/失败字面量）、
# A6①②③、A19-e 全文件按持有者类型、A19-f、A3(30 行)、BL-021 字面锚点、A14 常量值、
# A20 256/160 与 version。半修变异体应全部 FAIL（详见 README「能力边界」）。

# --- V9-DEV-R2 diag 通道（白盒整源码编译，需 root；CONFIG_DIR/LOG_PATH 指向临时目录） ---
cd <仓库根>
gcc -O1 -g -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -DCONFIG_DIR='"/tmp/jp_diag_t"' \
    -Itests -Isrc tests/test_v089_diag_channels.c -o /tmp/jp_test_bin/v089diag -lpthread
sudo rm -rf /tmp/jp_diag_t && sudo /tmp/jp_test_bin/v089diag
#                                # ALL v0.8.9 DIAG CHANNELS TESTS OK
# TSan / ASan+UBSan 同参替换 -fsanitize=thread / -fsanitize=address,undefined 各跑一遍。
# 注意：不要把 gcc 输出管道进 head（SIGPIPE 会留下空产物）；日志断言直接读 /tmp/jp_diag_t/daemon.log。

# --- v0.9.0 不变量穷举 + 20 万次随机属性测试（白盒整源码编译） ---
cd <仓库根>
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -Itests -Isrc tests/test_invariants_prop.c -o /tmp/jp_test_bin/invariants_prop -lpthread
/tmp/jp_test_bin/invariants_prop   # ALL INVARIANT PROPERTY TESTS OK

# --- v0.9.1 / Build 36 空转修复 + SELF 自计量（ASan+UBSan 与 TSan） ---
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v091_t"' -Itests -Isrc \
    tests/test_v091_idle.c -o /tmp/jp_test_bin/v091_idle_asan -lpthread
/tmp/jp_test_bin/v091_idle_asan    # ALL v0.9.1 IDLE TESTS OK
gcc -O1 -g -fsanitize=thread -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v091_tsan"' -Itests -Isrc \
    tests/test_v091_idle.c -o /tmp/jp_test_bin/v091_idle_tsan -lpthread
setarch $(uname -m) -R /tmp/jp_test_bin/v091_idle_tsan   # ALL v0.9.1 IDLE TESTS OK

# --- v0.9.4 / Build 43 日志修复与省电/O(1) 快检（ASan+UBSan 与 TSan） ---
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v094_b43_t"' -Itests -Isrc \
    tests/test_v094_build43.c -o /tmp/jp_test_bin/v094_build43_asan -lpthread
/tmp/jp_test_bin/v094_build43_asan    # ALL V0.9.4 BUILD 43 TESTS OK
gcc -O1 -g -fsanitize=thread -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v094_b43_tsan"' -Itests -Isrc \
    tests/test_v094_build43.c -o /tmp/jp_test_bin/v094_build43_tsan -lpthread
setarch $(uname -m) -R /tmp/jp_test_bin/v094_build43_tsan   # ALL V0.9.4 BUILD 43 TESTS OK

# --- v0.9.5 / Build 44 省电优化、重启定型与逐规则 nofreeze（ASan+UBSan 与 TSan） ---
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v095_t"' -Itests -Isrc \
    tests/test_v095_changes.c -o /tmp/jp_test_bin/v095_changes_asan -lpthread
/tmp/jp_test_bin/v095_changes_asan    # ALL V0.9.5 CHANGES TESTS OK
gcc -O1 -g -fsanitize=thread -std=gnu11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror -DCONFIG_DIR='"/tmp/jp_v095_tsan"' -Itests -Isrc \
    tests/test_v095_changes.c -o /tmp/jp_test_bin/v095_changes_tsan -lpthread
setarch $(uname -m) -R /tmp/jp_test_bin/v095_changes_tsan   # ALL V0.9.5 CHANGES TESTS OK

# --- 批次2 P2 文档性用例 ---
gcc -O2 -std=gnu11 -Wall -Wextra jp_stale_seen.c -o /tmp/jp_test_bin/stale
/tmp/jp_test_bin/stale
```

全部通过的判据：每个程序打印末行 `ALL ... OK` / 明确 OK 行，退出码 0；
TSan 运行除程序自身输出外无任何 `WARNING: ThreadSanitizer` 行。

### src/jetpilotd.c 语法校验（stub 头的用途）

```bash
# 方式一：-include 补 sysctlbyname 等（与 tests/ 同目录的 stub）
gcc -fsyntax-only -std=gnu11 -Wall -Wextra -Itests \
    -include tests/jp_apple_compat.h src/jetpilotd.c
# 方式二：仅 -I（sysctl.h 已含 sysctlbyname）
gcc -fsyntax-only -std=gnu11 -Wall -Wextra -Itests src/jetpilotd.c
```

两种方式均应零输出、退出码 0。

## 四、快照性质与再生成

`test_t2_rwlock.c` / `test_m1_commit.c` / `test_e1e4.c` 的被测片段是从
`src/jetpilotd.c` 逐字节提取的**快照**（用 Python 按下列锚点切片拼接，
mock 段手写）：

| 提取物 | 起始锚点 | 结束锚点 |
|---|---|---|
| test_t2_rwlock | `/* M1: 提交 tmp 内容到 final`（jp_atomic_commit 不需要）→ 重启阈值段 | `/* H2: 重启规则数组读锁` … `if (out_fp) *out_fp = cur_fp;` |
| test_m1_commit | `/* M1: 提交 tmp 内容到 final` | `static void write_status(` |
| test_e1e4 | `#define BAND_IDLE`…`extern int memorystatus_control`；`#define MAX_APPLIED 64`…`#define MAX_OLD_TARGETS`；`proc_label`；`E1 快慢双节奏` 头块 | 各自片段结束标记 |

源码后续改动若触及这些片段，请按相同锚点重新生成快照后再跑——harness 测的是
快照，**不会**随源码漂移自动失败，这是已知限制；互审时请对照锚点确认快照新鲜度。

## 五、与构建/打包的关系（已确认）

- `.github/workflows/build-jetpilot.yml`：打包只取 `src/`（编译产物 + Payload），
  `tests/` 不进 tipa。
- `scripts/check-release.sh`：禁词扫描仅 `src/`，版本/签名检查针对
  `src/app/Info.plist` 与构建产物；`tests/` 不影响任何检查项。
- `scripts/verify-artifacts.py`：验证 tipa 内容，与 `tests/` 无交互。
