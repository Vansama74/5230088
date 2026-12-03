# 11 全项目对象模型与 OOP 化路线（M4'~M7）

> 状态：**v4 裁决落定版**（2026-12-04：五项裁决全部定案，§5；按本册实施 P0→M7）。
> 定位：本册是「以面向对象思想完成整个项目构建」的**对象模型、类契约与路线**的单一真源；后续设计以本册为准。
> 背景一句话：M4/M5 翻译版已落地为可回滚基线；自审确认「翻译 ≠ OOP」，本册给出目标路线。历史细节不再保留。

---

## 1. 目标对象模型

### 1.1 类清单总表

| 层 | 类 | 状态 | 契约 |
|---|---|---|---|
| L3 | `hal::Gpio<Port,Pin>` / `hal::Tick` / `hal::Irq` / `hal::Clock` / `hal::Usart<N>` | ✅ 已实现 | docs/10 §3.1~§3.3 |
| L3 | `hal::Flash` / `hal::Iwdg` / `hal::Crc` / `hal::Log` / `hal::Rtt` / `hal::Assert` | 待实现（M6） | §4 草案 → 冻结入 docs/10 |
| L4 | `dev::Led` / `dev::DipSwitch` / `dev::TestKey` | ✅ 已实现 | docs/10 §4.1 |
| L4 | `dev::Eth` | 待实现 | docs/10 §4.2（契约已冻结） |
| L5 | `svc::Net` | 待实现 | docs/10 §5.1（契约已冻结） |
| L6 | 五个 QP AO 类 | ✅ 已实现 | docs/09 §4、docs/10 §6 |

类化覆盖率口径：11 个模块（附录 B），当前 4/11，M6 后 11/11。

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

### 1.3 公共类库目录（Common/，裁决 4=B）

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
- **EIDE 引用**：`incList`/`virtualFolder` 加 `../Common/...` 相对路径（编译命令
  合法；EIDE 工程树对 `..` 路径的显示兼容性为 **P0 spike 项**，不兼容则退回
  junction 方案：工程内目录联接指向 Common，工程内路径不变）。
- **check_sync.py 退役改造**：三副本比对失去意义 → 改为校验「三工程均引用
  ../Common 且工程内无自研公共层残留副本」（P0 落地）。

### 1.4 垫片删除铁律

终点 = 删除全部 `pl_*` 过程式面（含 App 现存的完整实现与垫片）。顺序：**先迁移消费者、再删垫片**；删除前 `grep` 验证三工程内无调用点。C 域仅剩：L2 startup/system（vendor）、向量表、第三方 LwIP/WCH。

---

## 2. 类契约草案（评审后冻结入 docs/10）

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

契约在 docs/10 §4.2 / §5.1（已冻结，未落地）。落地要求：`dev::Eth` 吸收分段重启语义（restart_begin/step）；`svc::Net` 是 lwIP 唯一入口，App/Recovery 共享同一实现（三副本一致）。

---

## 3. 资源约束与预算

| 约束 | 值 |
|---|---|
| App Flash / RAM 红线 | 50% / 78%（当前 47.8% / 66.5%） |
| Bootloader 分区 | 32KB（当前 57.84%）；OOP 化预算上限 **65%** |
| Recovery | 无红线（当前 17.1% / 48.9%） |
| Boot OOP 子集成本 | 净增约 3.5~4.5KB text + 2KB bss（Usart\<1\> 使用面 + gc-sections 丢弃其余实例与 autobaud；实测据 App 对象级数据） |
| OOP 体积税 | 无（App hal 类落地实测：RAM 总量不变、.data→.bss） |
| Common 模型 | 单一来源无同步成本；Boot 只链接其引用类（使用面实例化，同 §3.1 逻辑） |

M5' 第一步为体积 spike：仅链接 Boot 使用面的最小工程实测，超 65% 则启用兜底（Rtt/Assert 不入 Boot）。

---

## 4. 分阶段路线（P0→M7，含五条裁决）

| 阶段 | 目标 | 验收 |
|---|---|---|
| **P0 公共库基建** | 建 `Common/`：App 现有 hal/dev 类 + Kernel + Config 迁入；三工程 eide.yml 改 `../Common` 引用；check_sync 改造为「引用一致性 + 残留检查」；三工程构建全绿（Boot 暂维持翻译版本地副本） | 三工程构建全绿；`grep ../Common` 三工程命中；无自研残留副本（Boot 翻译版登记为过渡例外） |
| **M4' Recovery OOP**（裁决 1=B） | **svc::Net + dev::Eth 一并落地 Common**；Recovery 角色层直用 hal/dev/svc 类；Recovery 侧 pl_* 全部删除 | 构建全绿；覆盖率 ≥8/11；上板：网口/ping/UDP 10011 |
| **M5' Boot OOP**（裁决 2=A） | spike 先行（≤65%）；boot_main 直用 Common 类；Boot 自包含 pl_* 退役 | 构建全绿；Boot ≤65%；覆盖率 ≥9/11；上板：启动/跳转/升级 |
| **M6 App 收尾类化**（裁决 3=A） | Flash/Iwdg/Crc/Log/Rtt/Assert 六模块类化入 Common；App 消费面迁移（NetAO→svc::Net）；App 的 pl_* 全部删除；docs/02 过程式契约撤换 | 构建全绿；覆盖率 11/11；QK + M3 全回归 |
| **M7 收口** | 三工程无自研副本、全引 Common；check_sync 新职责全绿；文档终审 | 引用一致性校验通过；四目标全绿 |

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

---

## 附录 A：上板回归清单

1. QK 待复验：autobaud 长突发链路；WFI/hw_pop_off 单变量实验；TCP/UDP 回归；M3 全回归；24h 长稳。
2. M4' Recovery：网口 bring-up、ping、UDP 10011、复位原因日志、IWDG。
3. M5' Bootloader：启动横幅、跳转 App、升级/回滚流程。
4. 纪律：调试 halt 勿超 5s（IWDG 复位污染实验，既有教训）。

## 附录 B：类化覆盖率口径

模块清单（11）：①Gpio/Tick/Irq/Clock ②UART ③Led/DipSwitch/TestKey ④dev::Eth ⑤svc::Net ⑥Flash ⑦Iwdg ⑧Crc ⑨Log ⑩Rtt ⑪Assert。覆盖率 = 已类化 / 11（当前 4/11；M4' ≥7、M6 =11）。「已类化」判据：对外接口全为类（`extern "C"` 仅限 ISR 向量边界），垫片删除完毕。裁决 3 已定 A：口径维持 11 模块，M6 后 11/11。
