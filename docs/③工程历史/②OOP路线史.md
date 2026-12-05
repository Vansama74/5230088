# 31 OOP 路线史

> 状态：**v4 裁决落定版**（2026-12-04：五项裁决全部定案，§5；按本册实施 P0→M7）。
> **P0→M11 全部实施完成（2026-12-05）**：Common/ 单一来源、四目标构建全绿、check_sync 全绿；M8~M11 路线与 29+4 条裁决在 docs/②架构契约/①架构与总规划.md（§2/§6，本册 §4 有 M8~M12 行）；**M12 pl_* 本体类化已排期待实施**（docs/②架构契约/①架构与总规划.md §4.16）。
> 定位：本册是「以面向对象思想完成整个项目构建」的**对象模型、类契约与路线**的单一真源；后续设计以本册为准。
> 背景一句话：M4/M5 翻译版已落地为可回滚基线；自审确认「翻译 ≠ OOP」，本册给出目标路线。历史细节不再保留。

> **参考基准声明**：契约/接口/分层以 3833024 Project-STD 为参考，与本项目冲突时保留本项目约定并注明裁决理由（裁决 6）；3833024 格式条款对照结论存档于 docs/③工程历史/①工程规范与构建.md §14.7（历史存档）。

---

## 1. 目标对象模型

### 1.1 类清单总表

| 层 | 类 | 状态 | 契约 |
|---|---|---|---|
| L3 | `hal::Gpio<Port,Pin>` / `hal::Tick` / `hal::Irq` / `hal::Clock` / `hal::Usart<N>` | ✅ 已实现 | docs/②架构契约/②接口契约.md（附录卷 II） §3.1~§3.3 |
| L3 | `hal::Flash` / `hal::Iwdg` / `hal::Crc` / `hal::Log` / `hal::Rtt` / `hal::Assert` | ✅ 已实现（M6） | docs/②架构契约/②接口契约.md §1.4/§2.1/§2.2/§9.1~§9.3 |
| L3 | `hal::Crc::selftest()` / `hal::Fault` | ✅ 已实现（M8-a/b，2026-12-04） | docs/②架构契约/②接口契约.md（附录卷 II） §3.5 |
| L4 | `dev::Led` / `dev::DipSwitch` / `dev::TestKey` | ✅ 已实现 | docs/②架构契约/②接口契约.md（附录卷 II） §4.1 |
| L4 | `dev::Eth` | ✅ 已实现（M4'） | docs/②架构契约/②接口契约.md（附录卷 II） §4.2 |
| L5 | `svc::Net` | ✅ 已实现（M4'） | docs/②架构契约/②接口契约.md（附录卷 II） §5.1 |
| L6 | 五个 QP AO 类 | ✅ 已实现 | docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §4、docs/②架构契约/②接口契约.md（附录卷 II） §6 |
| L6 | `app::Startup` / `ao::Stats` | ✅ 已实现（M8-c，2026-12-04） | docs/②架构契约/②接口契约.md（附录卷 II） §1.3、docs/②架构契约/①架构与总规划.md §4.15.2 |
| L3 | `hal::Dma` / `hal::Adc` / `hal::LedBlinker` / `common::StartupBase` | ✅ 已实现（M9-a/b，2026-12-05） | docs/②架构契约/①架构与总规划.md §4.1~§4.3、§4.15.2（契约冻结入 ②接口契约 待办） |
| L4 | `dev::Di` / `dev::Do` / `dev::Adc` / `dev::Dac` / `dev::Pwm` / `dev::SpiBus` / `dev::UartPort` / `dev::InputMonitor` / `dev::IEth` / `iap::Command` / `IUsart` / `HseMonitor` | ✅ 已实现（M9-b，2026-12-05） | docs/②架构契约/①架构与总规划.md §4.4~§4.10（契约冻结入 ②接口契约 待办） |
| — | `RecordStore<T>` CRTP（BootMeta/Param 归一） | ✅ 已实现（M11，2026-12-05） | docs/②架构契约/①架构与总规划.md #24 |

类化覆盖率口径：11 个模块（附录 B）；M6~M8 已完成六模块类化与角色层收尾，宽松口径 11/11（附录 B 注：UART 严格口径待测试件删除后复核）；M9~M11 通道层与记录层全量类化（上两行），M12 pl_* 本体类化为余量（docs/②架构契约/①架构与总规划.md §4.16）。

### 1.2 三工程使用面矩阵（目标态）

| 类 | App | Recovery | Bootloader |
|---|---|---|---|
| Gpio/Tick/Irq/Clock | ● | ● | ● |
| Usart\<N\> | N=1,3,7,8 | N=1,3,7,8 | N=1（仅日志口） |
| Led/DipSwitch/TestKey | ● | — | — |
| dev::Eth / svc::Net | ●（NetAO 消费 svc::Net） | ●（分层直调） | — |
| Flash/Iwdg/Crc/Log | ● | ● | ● |
| Rtt/Assert | ● | ● | 视体积（§3 兜底） |
| QP AO | ● | — | — |

### 1.3 公共类库目录（Common/，裁决 4=B）——**P0 已落地（2026-12-04）**

三工程**共享单一来源的自研公共层**，取代三副本拷贝模型：

```text
仓库根/
├── Common/                  # 自研公共类库（单一来源；hal/dev/svc 类 + 契约头）
│   ├── Kernel/  Platform/  Device/  Config/
├── App/  Bootloader/  Recovery/    # 角色工程：eide.yml 经 ../Common 引用
└── ThirdParty 各副本维持三份       # vendor 拷贝纪律不变（LwIP/WCH/QP）
```

- **入 Common**：Kernel（initcall/crc_utils）、Platform（hal_* 类与全部类化模块）、
  Device（dev::* 类）、Config（board_config/board_pins 等——三工程当前逐字节一致）。
- **不入 Common**：ThirdParty（vendor 拷贝纪律）、Compiler（startup/链接脚本为
  工程特有）、角色层。
- **EIDE 引用**：`incList`/`virtualFolder` 加 `../Common/...` 相对路径。**spike
  已实测通过（2026-12-04）**：EIDE 3.27.2 接受 `..` 形态的 virtualFolder 路径与
  incList（MCP reload 不回写、工程树正常、四目标全量重编译零错误），预置的
  junction 兜底**无需启用**。新增 Common 源文件时直接编辑 `eide.yml`（GUI 的
  「添加文件夹」仍只接受工程根内目录）并 reload。
- **check_sync.py 退役改造已落地**：三副本比对退役 → 校验「三工程均引用
  ../Common、引用路径有效、编译单元按角色期望集全量登记（防漏登记）、工程内无
  自研公共层残留副本」；Boot 翻译版 Platform/空 Device 登记为过渡例外
  （docs/③工程历史/①工程规范与构建.md（附录卷 II） §5.7）。

### 1.4 垫片删除铁律

终点 = 删除全部 `pl_*` 过程式面（含 App 现存的完整实现与垫片）。例外：pl_uart 垫片随测试件保留至其删除（附录 C C2）。顺序：**先迁移消费者、再删垫片**；删除前 `grep` 验证三工程内无调用点。C 域仅剩：L2 startup/system（vendor）、向量表、第三方 LwIP/WCH。

### 1.5 0E 协议实现分层（2026-12-04 用户扩围：改协议只需更换解析器）

M4'/M5' 扩围为「0E 远程升级协议（第一版，`J:\产品协议文档\`，与 docs/②架构契约/④远程升级协议.md
基准一致）全链路实现」。落地方案（接口契约入 docs/②架构契约/②接口契约.md（附录卷 II） §5.3）：

| 层 | 组件 | 协议相关性 |
|---|---|---|
| 传输层 | `svc::Net`（UDP 10011 收发，lwIP 唯一入口；USART1 救援本轮推迟） | 无关 |
| 帧层 | `iap::Parser` 接口 + `iap::Parser0e`（帧头/长度/CRC 校验与编解码） | **可替换点 ①** |
| 命令层 | `iap::Session`（通道 owner、会话超时、bitmap、缺帧列表、状态迁移）+ 0x01~0x07 处理器表 | 会话骨架无关；处理器表 = 可替换点 ② |
| 存储层 | `dev::BootMeta` / `dev::Param` / `pl_rtc` / `pl_flash` | 无关 |

Session 上下边界只面对纯数据结构 `Frame{seq, cmd, len, data[]}`，不感知 0E
魔数/CRC/字节序——换协议 = 换 Parser 实现（必要时增删处理器），传输/会话/
存储不动。App 与 Recovery 共享同一套 iap 组件，角色差异经 `iap::Role`
（App 侧 0x04 回 `E_STATE`、0x05 回哨兵，docs/②架构契约/④远程升级协议.md §4.5/§4.6）。

---

## 2. 类契约草案（评审后冻结入 docs/②架构契约/②接口契约.md（附录卷 II））

> 约定：trivial 构造 + 显式 `init()`；命名空间 hal/dev/svc；`err_t` 错误码。

### 2.1 hal::Flash

```cpp
class Flash {
public:
    static Flash &instance();
    void init();                                  /* hw_initcall */
    err_t read(uint32_t addr, void *buf, uint32_t len);
    err_t write(uint32_t addr, const void *buf, uint32_t len);   /* 单页内整段 */
    err_t erase_page(uint32_t addr);
    uint32_t page_size() const;
    /* 擦写期间不得调 pl_net_poll（现契约平移）；仅任务上下文 */
};
```

### 2.2 hal::Iwdg

```cpp
class Iwdg {
public:
    static Iwdg &instance();
    void start();          /* 启动后不可停 */
    void feed();
};
```

### 2.3 hal::Crc

```cpp
class Crc {
public:
    static uint32_t crc32(const void *buf, uint32_t len);   /* 硬件 CRC */
};
```

### 2.4 hal::Log

```cpp
enum class LogLevel : std::uint8_t { None, Err, Warn, Info, Dbg };
class Log {
public:
    static Log &instance();
    void init();
    void write(LogLevel lvl, const char *tag, const char *fmt, ...);  /* 单条 ≤96B */
    void poll();                                   /* 出环，周期任务调用 */
    void set_level(LogLevel lvl);
};
```

### 2.5 hal::Rtt

```cpp
class Rtt {
public:
    static Rtt &instance();
    void init();                                   /* .noinit，跨复位保留 */
    void write(const void *buf, uint32_t len);     /* 满则丢计数 */
    uint32_t dropped() const;
};
```

### 2.6 hal::Assert

```cpp
class Assert {
public:
    static Assert &instance();
    void init();
    void record(const char *file, uint16_t line);  /* 记录 + 复位 */
    void report_on_boot();
};
```

### 2.7 dev::Eth / svc::Net

契约在 docs/②架构契约/②接口契约.md（附录卷 II） §4.2 / §5.1（已冻结，未落地）。落地要求：`dev::Eth` 吸收分段重启语义（restart_begin/step）；`svc::Net` 是 lwIP 唯一入口，App/Recovery 共享同一实现（三副本一致）。

---

## 3. 资源约束与预算

| 约束 | 值 |
|---|---|
| App Flash / RAM 红线 | 50% / 78%（当前 M9 后：app 59.32% / RAM 67%——**超 50% 评审线，需评审**；物理上限 256KB 仍宽裕） |
| Bootloader 分区 | 32KB（当前 M9 后 58.87%，65% 门禁内） |
| Recovery | 无红线（当前 M9 后 28.24%） |
| Boot OOP 子集成本 | 净增约 3.5~4.5KB text + 2KB bss（Usart\<1\> 使用面 + gc-sections 丢弃其余实例与 autobaud；实测据 App 对象级数据） |
| OOP 体积税 | 无（App hal 类落地实测：RAM 总量不变、.data→.bss） |
| Common 模型 | 单一来源无同步成本；Boot 只链接其引用类（使用面实例化） |

M5' 第一步为体积 spike：仅链接 Boot 使用面的最小工程实测，超 65% 则启用兜底（Rtt/Assert 不入 Boot）。

---

## 4. 分阶段路线（P0→M7，含五条裁决）

| 阶段 | 目标 | 验收 |
|---|---|---|
| **P0 公共库基建** ✅（2026-12-04） | 建 `Common/`：App 现有 hal/dev 类 + Kernel + Config 迁入；三工程 eide.yml 改 `../Common` 引用；check_sync 改造为「引用一致性 + 残留检查」；三工程构建全绿（Boot 暂维持翻译版本地副本） | **已达成**：三工程构建全绿（app_debug 47.81%、app 47.64%、boot 57.84%、recovery 17.13%）；`../Common` 三工程命中（App 50/Recovery 27/Boot 4 处）；无自研残留副本（Boot 翻译版 Platform/空 Device 登记为过渡例外）；EIDE spike 通过（无需 junction） |
| **M4' Recovery OOP + 0E 实现** ✅（2026-12-04，裁决 1=B；扩围：按 0E v1 实现升级链路、解析器可替换，§1.5） | svc::Net + dev::Eth 落地 Common；Recovery 角色层直用类；iap Parser/Session/处理器落地；Recovery 0x01~0x07 全实现（UDP 10011；USART1 救援推迟）；dev::BootMeta/dev::Param/pl_rtc 落地；App 0x01/0x03/0x06/0x07 + app_ota_confirm；host 工具 tool/ota_upgrade.py + pack_ota.py；App 目标切回 app.ld | **已达成**：构建全绿；板上 0E 升级全流程通过（0x03→0x06→0x04→0x05×142 帧零缺帧→0x07→Boot 安装→App 确认→0x03 版本 0.1.1 复核），连续两轮可重复 |
| **M5' Boot OOP + 安装链** ✅（2026-12-04，裁决 2=A；扩围：决策树/安装/跳转/回滚落地） | boot 直用 Common 类（dev::BootMeta/pl_rtc/pl_flash）；Boot 自包含 pl_* 保留（Platform 翻译版）；决策树（docs/②架构契约/③Flash分区与Bootloader.md §6.2）、安装（§6.3）、跳转（§6.4）、回滚（§8）落地；IWDG 接入 | **已达成（体积门禁除外）**：构建全绿；板上安装/跳转/升级通过；Boot 78.06% 超 65% 门禁——收敛路径：Boot Platform 换 Common 类 + release 优化档（后续评审）；Golden 回滚逻辑已实现，板上验证待 Golden 可烧录 |
| **M6 App 收尾类化** ✅（裁决 3=A；2026-12-04 完成） | Flash/Iwdg/Crc/Log/Rtt/Assert 六模块类化入 Common；App 消费面迁移（NetAO→svc::Net）；App 的 pl_* 全部删除；docs/②架构契约/②接口契约.md 过程式契约撤换；**Application 审查发现 C1~C10 处置（附录 C）** | 构建全绿；覆盖率 11/11（宽松口径，UART 严格口径待测试件删除后复核——附录 C C1/C2）；QK + M3 全回归；附录 C 全部勾销 |
| **M7 收口** ✅（2026-12-04，除板上回归） | 三工程无自研副本、全引 Common；check_sync 新职责全绿；文档终审 | **已达成（静态）**：Boot 删除 9 个自研 pl_* 副本（仅保留 pl_sys HSI-only 特化），改链 Common 类与垫片；check_sync 三工程一致（Boot 精确集 16/16）；Boot 体积 27,680→18,164 B（84.5%→55.4%，回到 65% 门禁内）；App/Recovery 不变。板上回归待硬件恢复（HSE 间歇停振，串口/网络不可用） |
| **M8 启动编排与角色层类化** ✅（2026-12-04，静态；规划册 docs/②架构契约/①架构与总规划.md） | M8-a `hal::Crc::selftest()` 内聚（三 main 调用点替换）；M8-b `hal::Fault` 三工程归一（HardFault 三 handler 统一 + Recovery 补齐 + QP 断言现场并入）；M8-c `app::Startup`（main 收缩至 4 行）+ `ao::Stats` 类化（C9 收尾）+ `app_ao_ready` 归 Startup。M8-d（Boot LED 服务、`rec::MainLoop`）后置 | **已达成（静态）**：check_sync 全绿；四目标构建全绿（app 145,896 B 55.65% / app_debug 146,320 B 55.82% / boot 18,580 B 56.70% / recovery 45,220 B 27.60%）；顺手修复 M6 遗留缺陷：hal_rtt.cpp RTT 使能分支 write 未类化（app_debug 自 M6 起链接失败） |
| **M9 通道层 + 消费面收口** ✅（2026-12-05，静态；规划册 docs/②架构契约/①架构与总规划.md §4/§6） | M9-a hal::LedBlinker 六模式引擎 + common::StartupBase Template Method（三 main 收缩为 `s_startup.run()`）+ dev::Led 删除；M9-b 通道层骨架全量（hal::Dma Req 全表+ADC 循环扫描、hal::Adc、dev::Di/Do/Dac/Pwm/Adc、ChannelBank CRTP、输出注册表 18 项、dev::SpiBus 轮询+DMA 异步、dev::UartPort、dev::InputMonitor、iap::Command 对象表、IUsart+dev::IEth ChipBackend、HseMonitor）+ #29 力度升级（AO 骨架 CRTP、SPI DMA 异步、kernel::Result<T,Err>、EventSink 多订阅、dev::IEth）；M9-c eth/net 垫片销项、hal_usart 公开头去芯片化、dev::TestKey 类化、②接口契约 §12 物理删除、dev_eth 垫片删除、类文件命名统一（附录 C C1 销项）；M9-d rec::MainLoop 类化 | **已达成（静态）**：四目标构建全绿（app 155,500 B 59.32% / app_debug 155,920 B 59.48% / boot 19,292 B 58.87% / recovery 46,264 B 28.24%）+ check_sync 全绿；板上单通道验证待硬件恢复 |
| **M10 Ports/ 目录重组** ✅（2026-12-05，静态；docs/②架构契约/①架构与总规划.md §6/§3.1.1 杠杆 3） | 自研 QP 端口移出 ThirdParty → 仓库根 Ports/riscv-wch/qk/（-w 覆盖消除，端口告警不再抑制） | **已达成（静态）**：三工程构建全绿 + check_sync 全绿 |
| **M11 RecordStore 抽象** ✅（2026-12-05，静态；#24） | BootMeta/Param 归一为 RecordStore\<T\> CRTP（注入原语 read_valid/read_raw/erase/write_raw/is_active_b/compute_crc） | **已达成（静态）**：三工程构建全绿；板上 Boot 安装/Recovery 升级回归待硬件恢复 |
| **M12 pl_* 本体类化** ⬜（已排期，待实施；docs/②架构契约/①架构与总规划.md §4.16，裁决 #30~#33，三批全静态） | a：pl_gpio/irq/rtc_bkp/uart 垫片吸收（纯减法）；b：hal::EthMac+EthPhy + svc::Net 全吸收 + dev::Eth 公开头去 pl_eth 类型；c：pl_sys 时钟树类化（739 行，**板上验证第一优先回归**） | 四目标构建全绿 + 全仓 pl_* 清零 + check_sync；板上回归清单入附录 A |

---

## 5. 裁决记录（2026-12-04 全部定案）

| # | 裁决项 | 定案 |
|---|---|---|
| 1 | M4' 是否含 svc::Net | **B：一并落地**——svc::Net 与 dev::Eth 在 M4' 同步实现入 Common，Recovery 一次到位 |
| 2 | Bootloader OOP 取舍 | **A：做 M5'**——spike 门禁 ≤65%，撤销 B 类白名单 |
| 3 | OOP 边界 | **A：六个低层模块全覆盖类化**——覆盖率口径 11 模块（附录 B） |
| 4 | 三副本模型终点 | **B：抽公共类库目录（Common/）三工程引用**——§1.3，P0 落地 |
| 5 | 总体要求 | **全项目实现合理、严谨 OOP 架构**——本册为单一真源 |

---

## 6. 风险表

| # | 风险 | 处置 |
|---|---|---|
| 1 | M6 动 NetAO 消费面，回归面大 | svc::Net 契约先行 + dev::Eth/svc::Net 分两步 + QK 全回归 |
| 2 | Boot OOP 体积超 65% | spike 门禁 + 兜底裁剪 |
| 3 | 类化后语义漂移（ISR/时序） | 纯机械迁移 + 上板回归 |
| 4 | 文档与代码再漂移 | 本册单一真源；每阶段末契约同步 |
| 5 | Application 层审查发现 C1~C10 积压 | 附录 C 登记并跟踪；C4 随 M4'、C5/C6/C8 随 M6 同批处置，C3/C9 顺手项，C2/C7 临时件生命周期评审 |

---

## 附录 A：上板回归清单

1. QK 待复验：autobaud 长突发链路；WFI/hw_pop_off 单变量实验；TCP/UDP 回归；M3 全回归；24h 长稳。
2. M4' Recovery：网口 bring-up、ping、UDP 10011、复位原因日志、IWDG。
3. M5' Bootloader：启动横幅、跳转 App、升级/回滚流程。
4. 纪律：调试 halt 勿超 5s（IWDG 复位污染实验，既有教训）。
5. **M9~M11（静态已验收，板上待 HSE 修复）**：LED 三工程模式比对（M9-a）；单通道验证（M9-b：DI 翻转/DO 输出/ADC 校准/DAC-PWM 波形/SPI 回环/串口收发）；0E 升级全链路回归（M11 RecordStore 动 Flash 路径）；M12-c pl_sys 时钟树类化后为第一优先回归。清单与顺序见 docs/③工程历史/③Agent交接说明.md §6 待办 1。

## 附录 B：类化覆盖率口径

模块清单（11）：①Gpio/Tick/Irq/Clock ②UART ③Led/DipSwitch/TestKey ④dev::Eth ⑤svc::Net ⑥Flash ⑦Iwdg ⑧Crc ⑨Log ⑩Rtt ⑪Assert。覆盖率 = 已类化 / 11（当前 4/11；M4' ≥7、M6 =11）。「已类化」判据：对外接口全为类（`extern "C"` 仅限 ISR 向量边界），垫片删除完毕。裁决 3 已定 A：口径维持 11 模块，M6 后 11/11。

**口径注（2026-12-04 审查，附录 C C1）**：②UART 的 pl_uart 垫片仍被 App 消费
（Supervisor 串口重同步、app_uart_test 全走 pl_uart_*），按「垫片删除完毕」
严格判据未达标——当前 4/11 为「类接口已存在」宽松口径；M6 后按严格口径复核
11/11。

## 附录 C：Application 层 OOP 审查发现（2026-12-04 登记）

> 2026-12-04 按 cpp-oop-style / cpp-oop-design / SOLID 口径对 `App/Application`（2026-12-05 起基建层收纳为 `App/Application/Infra/`）
> 审查。结构性债（pl_* 直消费、测试模块）与 M4'/M6 排程重合，此处登记全部
> 发现与处置（编号 C1~C10），修复后勾销。已确认**不是**问题的部分（不登记）：
> Q_STATE_DEF+switch 为 QP/QHsm 规范写法、ISR 桥只投事件、main 启动编排直调
> dev_eth（composition root）、事件载荷 struct+static_assert、ao::new_evt/ao::post
> 统一入口、AoBase dispatch 计数挂钩、NetAO 分段重启+QDEFER、ao_boot 集中编排。

| # | 发现 | 位置 | 处置阶段 | 状态 |
|---|---|---|---|---|
| C1 | Application 直消费 pl_* 过程式面（≈130 调用点，L6→L3）；Supervisor 串口重同步绕开已实现的 hal::Usart | Application/Infra 全层、app_supervisor_ao.cpp:172-179 | M6（pl_* 全删） |
| C1 补记 | **M8-c 机械搬运漏网（2026-12-05 补）**：app_main.cpp 不在 M6 审查范围，eth/net 垫片（dev_eth_get_mac/dev_eth_start/pl_net_get_ip）漏迁；M9-a 已在 app::Startup 换 dev::Eth/svc::Net 类接口销项 | app_startup.cpp | M9-a | **已销项（2026-12-05）** | **大部分完成（2026-12-04）**：Log/Tick/Gpio/Iwdg/Flash/Crc/Assert/Rtt/Net/Eth 消费面全部迁移；Supervisor 已完成；仅 app_uart_test 的 pl_uart（随 C2）与 app_net_test 的 pl_net_link_up 前置声明待 C2 处理 |
| C2 | 临时测试件 app_net_test.cpp（1108 行）/app_uart_test.cpp（379 行）纯 C-in-C++：文件级 ctx struct + static 函数 + void 自由函数 API | Application/Infra/Src | 临时件生命周期评审（删除 vs 类化），M6 | **评审结论（2026-12-04）：保留**——两件是产品测试命令的实现（NetAO/TestAO 直接调用 set_mode/stop/poll），非纯调试件；类化成本高（~1500 行，且需与 lwIP C API 对接）。后续如需类化单独排期；pl_uart 垫片随之保留 |
| C3 | Supervisor 7 个文件级自由函数读 AO 自身状态（read_dip_mode/publish_*/route_mode，Feature Envy）；NetAO 的 post_heartbeat/health_name 同 | app_supervisor_ao.cpp:53-142 | M6 顺手改私有成员方法 | **已完成（2026-12-04）**：5 个自由函数改私有成员方法；NetAO 的均在类内 |
| C4 | lwIP err_t 与 Kernel err_t 撞名，靠手抄 extern "C" 前置声明躲避（原型漂移无编译器兜底） | app_net_test.cpp:25-28 | **M4'**（svc::Net 契约定网络层错误类型，禁止手抄声明） | **已缓解（2026-12-04）**：hal_tick.hpp 提供 C 边界 hal_tick_ms_c()，lwIP 适配层不再手抄函数原型；err_t 类型撞名本身属 lwIP 集成约束，登记为已知限制 |
| C5 | NetAO waiting_link/running 逐字重复 TCP/UDP/SET_IP/TEST_STOP 五个 case（restarting 第三份 defer 变体）；QAsm 扁平状态未用父状态复用 | app_net_ao.cpp:227-246、288-305 | M6（NetAO 消费面迁移同批：上移父状态或 cmd_dispatch） | **已完成（2026-12-04）**：handle_common_cmd（CmdResult 三值）上移两状态重复 case；restarting 的 defer 语义不同保留自处理 |
| C6 | 模式魔法数跨模块裸传：Supervisor `mode<=6`、NetAO `set_mode(0/1)`；TestKind enum class 已存在未用，0=TCP/1=UDP 语义三处重复硬编码 | app_supervisor_ao.cpp:109、app_net_ao.cpp:230 | M6 | **已完成（2026-12-04）**：set_mode 复用 ao_evt::TestKind（NetTcp/NetUdp），APP_NET_TEST_MODE_TCP/UDP 宏删除 |
| C7 | app_net_test.cpp 双引擎：net_test_* 与 net_bench_* 平行子系统，#if 二选一 | Application/Infra/Src | 随 C2（拆两文件 + 公共接口） | **随 C2 保留（2026-12-04）**：双引擎用于量产/压测构建切换，拆分收益低于风险，登记为已知结构 |
| C8 | 死代码：NetAO::down_since_ms_ 从未引用；EvtHeartbeat::stack_free_words QK 单栈后恒 0（4 处写 0，与 docs/②架构契约/②接口契约.md（附录卷 II） §2.2 载荷契约漂移） | app_net_ao.h:54、ao_events.hpp | 随 C5 同批清理 | **已完成（2026-12-04）**：两处删除，docs/②架构契约/②接口契约.md（附录卷 II） §2.2 契约同步 |
| C9 | ao_stats 全局对象+自由函数（s_ao/s_pool_drop/s_trace）；池尺寸阈值 16/48/160 与 ao_pool.cpp 重复硬编码（改池尺寸会静默漏一处） | ao_stats.cpp、ao_pool.cpp | M6（阈值提取为共享常量） | **已完成（2026-12-04）**：ao::pool::k_*_evt_size 单一定义，两处共用 |
| C10 | 文档漂移：docs/②架构契约/②接口契约.md（附录卷 II） §1.3/§6.1「QHsm+QActive 多重继承」为 QP6/7 形态（8.1.6 实际 QActive:QAsm 自带状态机，**实现正确、文档过期**）；app_test_ao.h 契约①仍写 TestAO 驱动 app_net_test_poll（已迁 NetAO）；NetAO/DiagAO 头注释残留 FreeRTOS 时代「创建任务」 | docs/②架构契约/②接口契约.md（附录卷 II） §1.3/§6.1、app_test_ao.h 等 | docs/②架构契约/②接口契约.md（附录卷 II） 修订随 M6；头注释随对应阶段顺手改 | **已完成（2026-12-04）**：docs/②架构契约/②接口契约.md（附录卷 II） 两处修订为单一 QActive/QAsm 形态；三处头注释更新 |

处置纪律：C4 在 M4' 定契约时一并解决；C5/C6/C8 必须在 M6 动 NetAO 消费面的
同一批改动内完成（同文件同区域，避免二次回归）；C3/C9 为低成本顺手项；
C2/C7 属临时件生命周期决策，M6 评审（删除 vs 类化）。
