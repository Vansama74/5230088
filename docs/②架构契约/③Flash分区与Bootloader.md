# 22 Flash 分区与 Bootloader

> **路径约定（2026-10-23 三子工程拆分后）**：文中 `Config/`、`Platform/`、`Kernel/` 等路径均**相对于所在子工程根**。
> 自研四层（Kernel/Platform/Device/Config）单一来源在仓库根 `Common/`，三工程经 `../Common` 引用（2026-12-04 P0 落地；此前三副本模型已退役）；
> 三份副本当前逐字节一致，此后各自独立演进（同步规则见 `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §5.6）。

## 1. 范围与依据

本册定义 CH32V407VET6（992KB CodeFlash / 200KB SRAM）的 Flash 分区、配置区记录格式、Bootloader 启动决策、Recovery 安装流程、Golden 回滚、IWDG 与版本兼容规则。

| 依据 | 用途 |
|---|---|
| `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §1.5、§2 | 分区基址、尺寸、链接脚本生成方式 |
| `docs/②架构契约/②接口契约.md` §1.1、§1.7、§2.1~§2.4、§10.2 | `pl_flash`、`pl_crc`、`pl_sys_jump`、`pl_rtc_bkp`、`dev_param`、`dev_bootmeta`、`crc32_words_be` 接口 |
| `docs/②架构契约/④远程升级协议.md` | 0E 协议帧、命令、错误码、镜像 CRC 口径 |
| `/tmp/5230088/固件方案_2026-10-23.md` §4 | 前期方案基线 |
| `/home/yystation/Program/3833024` | 参考项目的 Bootloader、Recovery、记录格式、跳转实现 |

术语：1 word = 4 字节；页 = 256B；扇区 = 4KB；块 = 32KB。地址均为 CPU 视角地址：
**Code Flash 主映射起于 `0x0000_0000`（复位 PC=0，WCH EVT 官方全部镜像链接在 0）**；
`0x0800_0000` 系是 alias region，仅 `ch32v4x7.h` 注释里保留，工程禁止用于链接/分区/跳转
（2026-10-27 架构性修复，此前用 STM32 风格 `0x0800_0000` 链接导致上电 auipc 相对寻址错位、SP 落 PSRAM、固件不跑）。

## 2. 物理参数

| 项 | 值 | 来源 |
|---|---|---|
| 用户 Flash 基址 | `0x0000_0000`（主映射；`0x0800_0000` 为 alias） | 数据手册存储器映射 + ch32v4x7.h 注释 |
| 用户 Flash 容量 | 992KB（`0x0000_0000`~`0x000F_7FFF`） | 数据手册 1.4.2 |
| 零等待区 | 512KB（推断低 512KB，`0x0000_0000`~`0x0007_FFFF`） | 数据手册 1.4.2（992K=480K 非零等待+512K 零等待，**未给起始地址**）；起始地址**待实测** |
| 非零等待区 | 480KB（推断 `0x0008_0000`~`0x000F_7FFF`） | 同上；**待实测** |
| 扇区擦除粒度 | 4KB | 数据手册表 3-17（`terase_sec`） |
| 页编程粒度 | 256B | 数据手册表 3-17（`tprog_page`） |
| 块擦除粒度 | 32KB | 数据手册表 3-17（`terase_block`）；**本设计禁用** |
| 擦写寿命 | **NEND 50K 次（器件级，TA=25℃）** | 数据手册 表 3-18（`NEND`）；**手册未定义"每扇区"指标**——2026-11-09 按 P2-15 删除原"50K 次/扇区"表述，改为手册原文口径 |
| 数据保存 | 20 年 | 数据手册 表 3-18（`tRET`） |
| 系统 Bootloader | 28KB @ `0x1FFF_F000` | 数据手册 1.4.2；本设计不访问 |
| 用户信息区 | 128B @ `0x1FFF_F800` | 同上；本设计不访问 |

**硬约束**

1. 只用 4KB 扇区擦除。禁止 32KB 块擦除：App 基址 `0x0003_4000` 不是 32KB 对齐，块擦除会越过分区边界。
2. 可执行区（Bootloader、Recovery、App）必须整体位于零等待区；Staging、Golden 只写/只读，不执行、不做 DMA 源。
3. 非零等待区不支持 RVV 与 DMA 64 位访问；Golden→App 回滚由 CPU 逐字拷贝，不使用 DMA。
4. 镜像长度按 4 字节补齐，末字不足 4 字节用 `0xFF` 填充；`app_size` 为补齐后的字节数。

## 3. 分区表

> 2026-10-27 起地址统一为 0x0000_0000 系（主映射）；「起始地址」与「起始偏移」两列数值相同。

| 区域 | 起始地址 | 结束地址 | 大小 | 扇区数 | 对齐 | 用途 | 擦写方 | 可执行 | 掉电风险 |
|---|---|---|---|---|---|---|---|---|---|
| `BL` | `0x0000_0000` | `0x0000_7FFF` | 32KB | 8 | 4KB | 启动决策、安装、回滚、跳转 | 出厂烧录器；运行期不写自身 | 是 | —（不写） |
| `BOOTMETA` | `0x0000_8000` | `0x0000_9FFF` | 8KB | 2 | 4KB | 两份启动元数据 A/B | Bootloader、Recovery、App（仅确认字段） | 否 | L1 |
| `PARAM` | `0x0000_A000` | `0x0000_BFFF` | 8KB | 2 | 4KB | 两份用户参数 A/B | App、Recovery；Bootloader 仅在两份均无效时写默认 | 否 | L1 |
| `RECOVERY` | `0x0000_C000` | `0x0003_3FFF` | 160KB | 40 | 4KB | 裸机 + LwIP(`NO_SYS=1`) + IAP 服务 + USART1 救援 | 出厂烧录器；运行期不写自身 | 是 | —（不写） |
| `APP` | `0x0003_4000` | `0x0007_3FFF` | 256KB | 64 | 4KB | 运行区，全部位于零等待区 | Bootloader（安装/回滚）；App 运行期不写自身 | 是 | L3（安装期） |
| `STAGING` | `0x0007_4000` | `0x000B_3FFF` | 256KB | 64 | 4KB | 下载暂存区，只写不执行 | Recovery（擦/写）；Bootloader（读） | 否 | L2 |
| `GOLDEN` | `0x000B_4000` | `0x000F_3FFF` | 256KB | 64 | 4KB | 出厂/已知良好镜像，只读 | 出厂烧录器；运行期只读 | 否 | —（不写） |
| `RESERVE` | `0x000F_4000` | `0x000F_7FFF` | 16KB | 4 | 4KB | 预留（日志/迁移） | 不写 | 否 | —（不写） |

合计：32 + 8 + 8 + 160 + 256 + 256 + 256 + 16 = **992KB**。

**掉电风险等级**

| 等级 | 含义 |
|---|---|
| L1 | 双份记录，掉电后由另一份有效记录恢复；最坏丢失本次未提交的更新 |
| L2 | 掉电后内容不完整，旧 App 不受影响；下次上电重新下载 |
| L3 | 掉电后 App 不完整；由 Bootloader 重装或回滚 Golden |
| — | 运行期不写该区，掉电不改变内容 |

**边界检查**

| 检查 | 结果 |
|---|---|
| `BL` 结束 `< BOOTMETA` 起始 | `0x0000_7FFF < 0x0000_8000` |
| `RECOVERY` 结束 `< APP` 起始 | `0x0003_3FFF < 0x0003_4000` |
| `APP` 结束 `< 零等待边界` | `0x0007_3FFF < 0x0008_0000` |
| `STAGING` 起始 `< 零等待边界 <` 结束 | `0x0007_4000 < 0x0008_0000 < 0x000B_3FFF`（前 48KB 为零等待） |
| `GOLDEN` 起始 `>` 零等待边界 | `0x000B_4000 > 0x0008_0000` |
| 末区结束 `=` Flash 末地址 | `0x000F_7FFF` |

## 4. 零等待区边界

| 项 | 值 |
|---|---|
| 零等待区 | `0x0000_0000`~`0x0007_FFFF`，512KB |
| 非零等待区 | `0x0008_0000`~`0x000F_7FFF`，480KB |
| App 可用上限 | `0x0007_3FFF`（`APP_BASE + 256KB - 1`） |
| 边界常量 | `FLASH_ZERO_WAIT_END = 0x0008_0000` |

**App 必须落在低 512KB 的理由**（事实陈述）：零等待区取指无等待周期；非零等待区取指插入等待，且不支持 RVV 与 DMA 64 位访问。App 的启动代码、中断向量、热点循环均在取指路径上，落在非零等待区会改变时序与最坏执行时间。

**数据手册只给了 512KB 容量，未给起始地址**。本设计按「低 512KB 为零等待区」编排，该假设标注为**待实测**。

**2026-11-09 补充（P1-12：ESIG 读数 0x0240 的解释，不改分区表）**：首件实测 ESIG `0x1FFFF7E0` 读出 `0x0240` = 576KB、openocd 报 `flash size = 576kbytes`，一度被怀疑芯片实际只有 576KB。按 `CH32V407DS0` V1.1 §1.4.2：**992KB = 480KB 非零等待 + 512KB 零等待**，且"零等待 SRAM 中有 64KB 可配置用于零等待闪存，即**零等待闪存 576K**、零等待数据 136K、非零等待 416K"——**576KB 正好是"零等待运行区"容量（512+64）**，openocd 的 bank size 也由同一字段/驱动推得。故 **992KB 与 Staging/Golden 分区口径成立，本表不改**；手册未定义 `0x1FFFF7E0` 寄存器（该地址落在 `0x1FFF_F700` Vendor Bytes 区），不能据此反推总容量。**残留（不阻塞）**：① 首件读 CID + 贴片丝印复核型号；② openocd 若只认知 576KB，`0xB4000`（737KB）的 Golden 区不能直接烧写，须由 Recovery 安装流程写入。确认方法：

1. 同一段基准代码分别链接到 `0x0000_0000` 与 `0x0008_0000`，用 `mcycle` 统计同一循环的周期数。
2. 若两处周期数相同，说明边界不在 `0x0008_0000` 或该芯片无等待差异；若高地址明显偏大，记录实际拐点。
3. 拐点写入 `Config/flash_map.h` 的 `FLASH_ZERO_WAIT_END`；若拐点低于 `0x0007_4000`，必须缩小 APP 并重排 Staging。

**执行约束**

1. 链接脚本只为 BL/Recovery/App 生成可执行段；Staging/Golden 不进入任何 `.text`。
2. 禁止从 Staging/Golden 取指；回滚与安装只做数据拷贝。
3. 禁止对非零等待区做 DMA 64 位访问；本设计不使用 DMA 搬 Flash。

## 5. 配置区记录格式

### 5.1 通用规则

| 项 | 规则 |
|---|---|
| 副本数 | 2 份，A 位于区首扇区，B 位于区第二扇区 |
| 记录位置 | 每份占用所在 4KB 扇区的首 256B 页，偏移 0；其余字节保持 `0xFF` |
| 有效判定 | BOOTMETA：`magic` + `rec_ver` ≤ 支持版本 + `rec_size` ≥ 160 + CRC 正确；PARAM：`magic` + CRC 正确（无版本/长度字段） |
| CRC 范围 | BOOTMETA 按 `rec_size - 4`（当前 156B）；PARAM 固定 `0x00..0x3F`（64B） |
| 选主 | 有效副本中 `seq` 最大者；`seq` 相同取地址较低者（A） |
| `seq` 比较 | 按有符号差值 `(int32_t)(a - b) > 0`，处理 32 位回绕 |
| 写入 | 擦除非活动副本所在扇区 → 写记录 → 回读并校验 CRC → 新副本生效 |
| 禁止 | 擦除当前活动副本；在中断上下文写记录 |
| CRC | CRC32-MPEG2，覆盖记录中 `crc32` 字段之前的全部字节，按 32 位 word 的 MSB-first 顺序喂数（`crc32_words_be()`，docs/②架构契约/②接口契约.md §10.2）；参数见 `docs/②架构契约/④远程升级协议.md` §7 |

单次记录写入耗时：扇区擦除典型 2ms / 最大 50ms，页编程典型 1ms / 最大 15ms；写入后回读校验。写入期间关全局中断，并喂 IWDG。

### 5.2 BOOTMETA 记录（`dev_bootmeta_t`，160B）

| 偏移 | 长度 | 类型 | 字段 | 含义 | 取值 / 校验 |
|---|---|---|---|---|---|
| `0x00` | 4 | `uint32_t` | `magic` | 记录标识 | `0x544F4F42`（LE 字节 `42 4F 4F 54`，ASCII "BOOT"） |
| `0x04` | 2 | `uint16_t` | `rec_ver` | 记录格式版本 | `1` |
| `0x06` | 2 | `uint16_t` | `rec_size` | 记录字节数 | `160` |
| `0x08` | 4 | `uint32_t` | `seq` | 单调递增序号 | `0x0000_0001`~`0xFFFF_FFFF`，回绕按有符号差值 |
| `0x0C` | 4 | `uint32_t` | `update_sta` | 升级状态机 | `0`~`6`，见表 5-3 |
| `0x10` | 4 | `uint32_t` | `flags` | 标志位 | 见表 5-4 |
| `0x14` | 4 | `uint32_t` | `app_size` | 当前 App 字节数 | `0` = 无有效 App；否则 4 的倍数，≤ `APP_SIZE` |
| `0x18` | 4 | `uint32_t` | `app_crc32` | 当前 App 整片 CRC | CRC32-MPEG2，覆盖 `app_size` 字节 |
| `0x1C` | 32 | `uint8_t[32]` | `app_version` | 当前 App 版本 | ASCII，`NUL` 填充；版本规则见 §10.1（≤15 字符） |
| `0x3C` | 4 | `uint32_t` | `stg_size` | Staging 镜像字节数 | `0` = 无暂存；否则 4 的倍数，≤ `STAGING_SIZE` |
| `0x40` | 4 | `uint32_t` | `stg_crc32` | Staging 整片 CRC | CRC32-MPEG2，覆盖 `stg_size` 字节 |
| `0x44` | 32 | `uint8_t[32]` | `stg_version` | 暂存镜像版本 | ASCII，`NUL` 填充 |
| `0x64` | 2 | `uint16_t` | `fail_count` | 连续未确认启动次数 | `0`~`0xFFFF`（正常不超过 3）；`APP_UNCONFIRMED=1` 时每次启动 +1；达到 3 触发 Golden 回滚；清零条件见 §9 |
| `0x66` | 2 | `uint16_t` | `rollback_cnt` | 累计回滚次数 | `0`~`0xFFFF`，只增 |
| `0x68` | 4 | `uint32_t` | `golden_size` | Golden 字节数 | `0` = 无 Golden；否则 4 的倍数，`≤ APP_SIZE` |
| `0x6C` | 4 | `uint32_t` | `golden_crc32` | Golden 整片 CRC | CRC32-MPEG2，覆盖 `golden_size` 字节 |
| `0x70` | 16 | `uint8_t[16]` | `serial` | 设备序列号 | ASCII，`NUL` 填充；全 `0x00`/`0xFF` = 未写 |
| `0x80` | 2 | `uint16_t` | `layout_ver` | 分区表版本 | `1`（当前）；Bootloader 只接受其编译时支持的版本 |
| `0x82` | 2 | `uint16_t` | `last_error` | 最近一次内部错误码 | 见 `docs/②架构契约/④远程升级协议.md` §9 |
| `0x84` | 24 | `uint8_t[24]` | `reserved` | 保留 | 当前全 `0x00`；写入时保持原值，供扩展 |
| `0x9C` | 4 | `uint32_t` | `crc32` | 记录 CRC | 覆盖 `0x00`~`0x9B`（156B） |

表 5-3 `update_sta` 状态机：

| 值 | 名称 | 含义 | 允许的下一状态 |
|---|---|---|---|
| `0` | `BOOT_STATE_IDLE` | 无待办升级；App 可用 | `RECOVERY_REQ`、`ROLLBACK` |
| `1` | `BOOT_STATE_RECOVERY_REQ` | 请求进入 Recovery | `DOWNLOADING`、`FAILED` |
| `2` | `BOOT_STATE_DOWNLOADING` | 正在写 Staging | `STAGED`、`FAILED` |
| `3` | `BOOT_STATE_STAGED` | Staging 已校验，待安装 | `INSTALLING`、`FAILED` |
| `4` | `BOOT_STATE_INSTALLING` | 正在擦/写 App | `IDLE`、`FAILED`、`ROLLBACK` |
| `5` | `BOOT_STATE_FAILED` | 最近一次升级失败；App 可能仍有效 | `RECOVERY_REQ`、`ROLLBACK`、`IDLE` |
| `6` | `BOOT_STATE_ROLLBACK` | 正在用 Golden 覆盖 App | `IDLE`、`FAILED` |

表 5-4 `flags`：

| 位 | 名称 | 含义 |
|---|---|---|
| `bit0` | `GOLDEN_VALID` | `1` = `golden_size`/`golden_crc32` 有效，可用于回滚 |
| `bit1` | `FORCE_RECOVERY` | `1` = 下次启动强制进 Recovery；优先于 `update_sta` 分支；读取后由 Bootloader 清 `0` |
| `bit2` | `ROLLED_BACK` | `1` = 最近一次启动使用过 Golden 回滚；下一次成功安装并确认后清 `0` |
| `bit3` | `SERIAL_VALID` | `1` = `serial` 已由出厂写入 |
| `bit4` | `APP_UNCONFIRMED` | `1` = 最近一次跳转 App 后尚未确认（App 未在 3s 内调用 `app_ota_confirm()`）。Bootloader 跳转前写 `1`（已为 `1` 时不重复写）；App 确认时清 `0`。与 `fail_count` 共同构成「连续 3 次启动未确认」判定 |
| `bit5`~`bit31` | 保留 | 写 `0` |

C 结构体：

```c
typedef struct __attribute__((packed)) {
    uint32_t magic;          /* 0x00 */
    uint16_t rec_ver;        /* 0x04 */
    uint16_t rec_size;       /* 0x06 */
    uint32_t seq;            /* 0x08 */
    uint32_t update_sta;     /* 0x0C */
    uint32_t flags;          /* 0x10 */
    uint32_t app_size;       /* 0x14 */
    uint32_t app_crc32;      /* 0x18 */
    uint8_t  app_version[32];/* 0x1C */
    uint32_t stg_size;       /* 0x3C */
    uint32_t stg_crc32;      /* 0x40 */
    uint8_t  stg_version[32];/* 0x44 */
    uint16_t fail_count;     /* 0x64 */
    uint16_t rollback_cnt;   /* 0x66 */
    uint32_t golden_size;    /* 0x68 */
    uint32_t golden_crc32;   /* 0x6C */
    uint8_t  serial[16];     /* 0x70 */
    uint16_t layout_ver;     /* 0x80 */
    uint16_t last_error;     /* 0x82 */
    uint8_t  reserved[24];   /* 0x84 */
    uint32_t crc32;          /* 0x9C */
} dev_bootmeta_t;            /* sizeof = 160 */
```

编译期断言：`sizeof(dev_bootmeta_t) == 160`、`offsetof(...,crc32) == 0x9C`、`offsetof(...,app_version) == 0x1C`、`offsetof(...,serial) == 0x70`。

字节布局图（16 字节/行，括号内为长度）：

```
偏移    0               4        6        8               C
0x00   [ magic 4     ][ver 2 ][size 2 ][ seq 4         ][ sta 4        ]
0x10   [ flags 4     ][ app_size 4      ][ app_crc32 4  ][av0..3       ]
0x20   [ app_version 续（0x20..0x2F）                         ]
0x30   [ app_version 续（0x30..0x3B） ][ stg_size 4（0x3C）  ]
0x40   [ stg_crc32 4 ][ stg_version 32B（0x44..0x63）        ]
0x50   [ stg_version 续                                       ]
0x60   [ stg_ver 续  ][fail 2][rb 2][ golden_size 4 ][ golden_crc32 4 ]
0x70   [ serial 16B（0x70..0x7F）                              ]
0x80   [ layout 2 ][ err 2 ][ reserved 12B（0x84..0x8F）       ]
0x90   [ reserved 12B（0x90..0x9B）    ][ crc32 4（0x9C..0x9F）]
```


### 5.3 PARAM 记录（`dev_param_t`，68B）

字段顺序与 `docs/②架构契约/②接口契约.md` §2.3 一致；`pad[2]` 是编译器自然对齐产生的填充，显式命名以便纳入 CRC 覆盖。

| 偏移 | 长度 | 类型 | 字段 | 含义 | 取值 |
|---|---|---|---|---|---|
| `0x00` | 4 | `uint32_t` | `magic` | 记录标识 | `0x41524150`（LE 字节 `50 41 52 41`，ASCII "PARA"） |
| `0x04` | 4 | `uint32_t` | `seq` | 单调递增序号 | 同 BOOTMETA |
| `0x08` | 4 | `uint8_t[4]` | `ip` | 本机 IPv4 | 出厂默认 `192.168.114.100`（docs/②架构契约/④远程升级协议.md §11） |
| `0x0C` | 4 | `uint8_t[4]` | `mask` | 子网掩码 | 出厂默认 `255.255.255.0` |
| `0x10` | 4 | `uint8_t[4]` | `gw` | 网关 | 出厂默认 `192.168.114.1` |
| `0x14` | 2 | `uint16_t` | `tcp_port` | main app 业务端口（0E 0x01/0x02 的第 4 个 word） | 出厂默认 `9528`；高 16 位必须为 0 |
| `0x16` | 2 | `uint16_t` | `udp_port` | IAP UDP 端口 | 出厂默认 `10011`；0x02 不修改此字段 |
| `0x18` | 12 | `uint32_t[3]` | `baud` | USART3/7/8 波特率 | 出厂默认 `9600 8N1`（docs/②架构契约/④远程升级协议.md §11）；USART1 固定 `115200 8N1`，不在此结构 |
| `0x24` | 2 | `uint16_t` | `do_safe_mask` | 上电/故障安全态 DO 位图 | 默认 `0`（全断） |
| `0x26` | 2 | `uint16_t` | `di_debounce_ms` | DI/拨码/按键去抖窗口 | `10`~`20`，默认 `10` |
| `0x28` | 8 | `uint16_t[4]` | `adc_zero` | 4 通道 ADC 零点 | 默认 `0` |
| `0x30` | 8 | `uint16_t[4]` | `adc_gain` | 4 通道 ADC 增益（×1000） | 默认 `1000` |
| `0x38` | 6 | `uint8_t[6]` | `mac` | MAC 地址 | 全 `0` = 由 UID 派生 |
| `0x3E` | 2 | `uint8_t[2]` | `pad` | 对齐填充 | `0x00` |
| `0x40` | 4 | `uint32_t` | `crc32` | 记录 CRC | 覆盖 `0x00`~`0x3F`（64B） |

```c
typedef struct __attribute__((packed)) {
    uint32_t magic;           /* 0x00 */
    uint32_t seq;             /* 0x04 */
    uint8_t  ip[4];           /* 0x08 */
    uint8_t  mask[4];         /* 0x0C */
    uint8_t  gw[4];           /* 0x10 */
    uint16_t tcp_port;        /* 0x14 */
    uint16_t udp_port;        /* 0x16 */
    uint32_t baud[3];         /* 0x18 */
    uint16_t do_safe_mask;    /* 0x24 */
    uint16_t di_debounce_ms;  /* 0x26 */
    uint16_t adc_zero[4];     /* 0x28 */
    uint16_t adc_gain[4];     /* 0x30 */
    uint8_t  mac[6];          /* 0x38 */
    uint8_t  pad[2];          /* 0x3E */
    uint32_t crc32;           /* 0x40 */
} dev_param_t;                /* sizeof = 68 */
```

### 5.4 写入时序与掉电

| 步骤 | 动作 | 掉电后果 | 下次上电 |
|---|---|---|---|
| 1 | 读 A/B，选活动副本 | 无 | 选主结果不变 |
| 2 | 构造新记录，`seq = old.seq + 1`，算 CRC | 无 | — |
| 3 | 擦除非活动副本扇区 | 非活动副本失效；活动副本有效 | 选活动副本 |
| 4 | 写 160B/68B 到非活动副本 | 非活动副本 CRC 失败；活动副本有效 | 选活动副本 |
| 5 | 回读并校验 CRC | 未完成；活动副本仍有效 | 选活动副本 |
| 6 | 新副本生效 | 新记录已提交 | 选 `seq` 最大者 |

**状态迁移必须先写记录再动作**：例如先写 `INSTALLING`，再擦 App；掉电后 Bootloader 看到 `INSTALLING` 即重做安装。反向顺序会在掉电后丢失「正在安装」的信息。

**寿命**：BOOTMETA/PARAM 各 2 个扇区轮换；每次写入擦 1 个扇区。按器件级 NEND 50K 次（数据手册表 3-18，TA=25℃）⇒ 单区约 100K 次记录写入。`fail_count` 只在未确认启动递增时写；`APP_UNCONFIRMED` 在跳转前与确认后各写 1 次，正常运行时每电源周期 2 次记录写入（约 50K 次启动寿命）。

## 6. Bootloader 行为

### 6.1 入口与初始化顺序

```
boot_main()
  → pl_sys_init()                  // 时钟、Flash 等待
  → pl_sys_reset_cause()           // 必须在清复位标志之前
  → pl_gpio_init()                 // 全部引脚复位默认；STAT 灯可闪（500ms 周期，docs/②架构契约/②接口契约.md §3.2）
  → initcall_run(.hw_initcall)     // pl_flash/pl_crc/pl_rtc_bkp/pl_iwdg_init/dev_bootmeta_init/dev_param_init
  → pl_iwdg_start()                // boot 无网口、无长阻塞，initcall 后立即启动（已落地）
  → boot_decide()
  → 安装 / 回滚 / 跳转
```

顺序与 `docs/②架构契约/②接口契约.md` §1.0 的 boot 列一致：`pl_sys_init` → `pl_gpio_init` → `initcall_run(.hw_initcall)` → `pl_iwdg_start` → `boot_decide`。Bootloader 不启动 RTOS、不初始化 ETH/LwIP、不写日志到网络；日志只走 USART1。`pl_iwdg` 模块已落地（App 已接入并上板验证）；boot/recovery 接入为待实施项。

### 6.2 启动判定树

```
复位
├─ 读 BOOTMETA（A/B，选有效且 seq 最大）
├─ A. RTC 备份寄存器 DR0 == 0x0000DEAD
│      → 清 DR0
│      → update_sta = RECOVERY_REQ（已是该值则不重复写）
│      → 进 Recovery
├─ B. flags.APP_UNCONFIRMED = 1（上次跳转 App 后未确认）
│      → 复位原因 = PIN（人工 NRST）? 不递增，清 DR1，转 D
│      → 否则 fail_count++（饱和到 0xFFFF；写记录；APP_UNCONFIRMED 保持 1）
│      ├─ fail_count >= 3 且 app_crc32 == golden_crc32（当前已是 Golden 镜像）
│      │    → 不再重复回滚：update_sta=FAILED、last_error=E_ROLLBACK → 进 Recovery
│      ├─ fail_count >= 3
│      │    ├─ GOLDEN_VALID 且 Golden CRC 通过 → update_sta=ROLLBACK → 回滚
│      │    └─ 否则 → update_sta=FAILED → 进 Recovery
│      └─ fail_count < 3
│           → App CRC 通过 ? 跳 App : (Golden 有效 ? 回滚 : Recovery)
├─ C. 两份 BOOTMETA 均无效
│      → 写默认记录（IDLE、app_size=0、fail_count=0、layout_ver=1、flags=0）
│      → 进 Recovery
└─ D. BOOTMETA 有效
       ├─ layout_ver != 本 Bootloader 支持的版本（当前 1） → 进 Recovery
       ├─ flags.FORCE_RECOVERY = 1 → 清标志 → 进 Recovery
       ├─ update_sta = RECOVERY_REQ → 进 Recovery
       ├─ update_sta = DOWNLOADING  → 进 Recovery
       ├─ update_sta = STAGED       → 安装 → 校验 → 跳 App
       ├─ update_sta = INSTALLING   → 重装 → 校验 → 跳 App
       ├─ update_sta = ROLLBACK     → 回滚 → 跳 App
       ├─ update_sta = FAILED
       │    → App CRC 通过 ? 跳 App : (Golden 有效 ? 回滚 : Recovery)
       └─ update_sta = IDLE
            ├─ App CRC 通过 → 跳 App
            └─ App CRC 失败 → (Golden 有效 ? 回滚 : Recovery)
```

**「未确认」的定义与计数**

> 连续 3 次启动未确认（`BOOTMETA.fail_count` 达到 3）→ 自动用 Golden 回滚。

| 项 | 规则 |
|---|---|
| 未确认判定 | 跳转 App 前 Bootloader 置 `flags.APP_UNCONFIRMED=1`；App 在 3s + 自检通过后调用 `app_ota_confirm()` 清 `0`。启动时读到 `1` 即「上次启动未确认」 |
| 判定依据 | `BOOTMETA.flags.APP_UNCONFIRMED`（bit4，掉电保持），**不是** RTC BKP DR1；本板 VBAT 接 VCC，BKP 掉电即丢失（docs/②架构契约/②接口契约.md §1.7） |
| 计数存储 | `BOOTMETA.fail_count`（偏移 `0x64`，双份记录 + CRC；掉电保持） |
| 递增时刻 | Bootloader 在 `boot_decide()` 分支 B 中 +1，且同一次记录写入完成后再决定回滚/跳转 |
| 清零条件 | ① `app_ota_confirm()` 成功；② 安装提交（§6.3 步 5）；③ 回滚完成（§8 步 5）；④ 出厂默认记录 |
| 不计入 | 复位原因为 PIN（人工按 NRST）时不递增；`APP_UNCONFIRMED` 保持 `1`，留给下一次自动复位/掉电判定 |
| 饱和 | `fail_count` 上限 `0xFFFF`；达到 3 后不再依赖更大值，回滚后清零 |

**跳转前的一次写入**：`boot_jump_to_app()` 在跳转前若 `flags.APP_UNCONFIRMED=0`，写 `1` 并 `seq+1`；已为 `1` 时不重复写。安装与回滚的提交步骤已在同一次写入中置 `1`，因此正常升级不会额外增加擦写次数。正常运行时每电源周期写 2 次 BOOTMETA（跳转前置 `1`、确认后清 `0`），按 2 扇区轮换、50K 次擦写（表 3-18 器件级 NEND）计算，约 50K 次启动寿命（10 次/天约 13 年）。

**判定优先级**：A（BKP 强制）> B（未确认计数）> C（记录无效）> D（记录有效）。A 会覆盖 `STAGED`，即显式强制恢复优先于已下载的暂存镜像。**例外（2026-12-04 板上实证）**：`update_sta ∈ {STAGED, INSTALLING}` 时跳过 B 分支——待安装镜像的安装/重装优先于旧 App 的未确认回滚判定；同时 0x04 新会话会把 `flags.APP_UNCONFIRMED` 与 `fail_count` 清零（旧 App 的确认状态由新镜像取代），避免「快速重启未确认 → fail_count≥3 → 回滚分支抢占 STAGED」的死锁。

**出厂烧录**：必须同时写入 BOOTMETA 的 `app_size`/`app_crc32`/`app_version`/`golden_*`/`layout_ver`/`serial`。只烧 App 不写 BOOTMETA 时，条件 C 会重建默认记录并进 Recovery。

**复位原因与计数**

| 复位原因 | BKP DR1 是否保留 | 是否计 `fail_count` | 处理 |
|---|---|---|---|
| POR（上电/掉电） | 否（BKP 掉电丢失） | 是（`APP_UNCONFIRMED=1` 时） | 掉电不丢判定：未确认标志在 BOOTMETA |
| PIN（NRST） | 是 | 否（人工干预） | 清 DR1；`APP_UNCONFIRMED` 保持，留给下次自动复位判定 |
| IWDG | 是 | 是（`APP_UNCONFIRMED=1` 时） | `fail_count++`；达到 3 回滚/Recovery |
| SOFT（软件复位） | 是 | 是（`APP_UNCONFIRMED=1` 时） | 同上 |
| 其它 | 是 | 是（`APP_UNCONFIRMED=1` 时） | 同上 |

`DR1=0xC0DE` 仍由 Bootloader 在跳转前写入，但只作**日志/调试镜像**：本板 BKP 掉电丢失，不能作为跨电源周期的计数依据。权威判定只看 `BOOTMETA.flags.APP_UNCONFIRMED` 与 `fail_count`。

### 6.3 安装（Staging → App）

**前置条件**

1. `stg_size` ∈ `(0, APP_SIZE]`，且为 4 的倍数。
2. Staging 整片 CRC 复算 == `stg_crc32`。
3. `stg_version` 合法（见 §10.3）；空串允许，表示版本未知，安装后由 App 首次确认回写。
4. `layout_ver` == 本 Bootloader 支持的版本（当前 `1`）。

任一条件不满足：写 `update_sta=FAILED`、`last_error`，不擦 App；按 §6.2 的 FAILED 分支处理。

**步骤**

| 步 | 动作 | BOOTMETA 写入 | 掉电后 |
|---|---|---|---|
| 1 | 复算 Staging CRC | 无 | 重新执行本步 |
| 2 | 写 `INSTALLING` | `update_sta=INSTALLING`，`seq+1` | 下次重做安装 |
| 3 | 逐 4KB 扇区：擦 App 扇区 → 从 Staging 拷 4KB（16×256B 页）→ 回读校验 → 喂狗 | 无 | 重做安装 |
| 4 | 对 App 整片复算 CRC，比较 `stg_crc32` | 无 | 重做安装 |
| 5 | 提交：`app_size=stg_size`、`app_crc32=stg_crc32`、`app_version=stg_version`、`update_sta=IDLE`、`fail_count=0`、`flags.ROLLED_BACK=0`、`flags.APP_UNCONFIRMED=1`，`seq+1` | 是 | 若未提交，重做安装 |
| 6 | 跳 App（`APP_UNCONFIRMED` 已为 1，不再重复写） | 无 | — |

**拷贝规则**

1. 每扇区先擦后写；禁止对未擦除扇区编程。
2. 末扇区只拷贝 `stg_size` 剩余字节；页内剩余字节保持 `0xFF`。
3. 每扇区结束喂 IWDG；单扇区最坏耗时 = 擦除 50ms + 16×页编程 15ms ≈ 290ms，小于 IWDG 超时。
4. 安装全程不写 Golden、不写 Recovery、不写 Bootloader。
5. 安装幂等：同一 `stg_crc32` 重复安装结果一致；掉电后从第 1 步重来。

### 6.4 跳转前后动作（RISC-V）

**跳转前置检查**

| 检查 | 判据 | 失败动作 |
|---|---|---|
| `app_size` | `0 < app_size ≤ APP_SIZE` 且 4 字节对齐 | `last_error=E_JUMP`；Recovery/回滚 |
| App CRC | 复算 `app_crc32` == 记录值 | `last_error=E_APP_CRC`；Recovery/回滚 |
| 入口字 | `*(uint32_t *)APP_BASE` 低 7 位 == `0x6F`（JAL 指令），高地址落在 APP 区内 | 仅作辅助判据；失败按 CRC 失败处理 |
| `layout_ver` | `== 1` | Recovery |

**跳转前必须完成**

1. `pl_iwdg_feed()`。
2. 关全局中断：清 `mstatus.MIE`，写 `mie = 0`（`pl_irq_disable()`）。
3. 停 1ms 时基与 SysTick/STK；关闭已使能的 DMA 通道。
4. `pl_sys_deinit()`：关闭 Bootloader 使能的 UART/GPIO AF/CRC 等外设时钟并复位外设。
5. 时钟回默认：关 PLL，SYSCLK 切回 HSI，AHB/APB 分频复位，Flash 等待周期取最小值。
6. 所有 DO 保持复位默认（高阻，板上下拉为低）；Bootloader 不驱动 DO。
7. 置栈指针：`sp = 0x2003_2000`（RAM 顶 = `0x2000_0000 + 200KB`）。RISC-V 没有 Cortex-M 的向量表首字 SP 装载，`sp` 必须由跳转方或 App 启动文件设置。
8. `fence.i`：保证取指流水与指令缓存看到新镜像。
9. 跳 `APP_BASE`。

**跳转代码（C + 内联汇编）**

```c
static inline void boot_jump_asm(uint32_t entry)
{
    __asm__ volatile(
        "fence.i\n"
        "jr %0\n"
        :: "r"(entry) : "memory");
    __builtin_unreachable();
}
```

`boot_jump_to_app()` 完成前置检查后调用 `pl_sys_jump(APP_BASE)`（docs/②架构契约/②接口契约.md §1.1）；`pl_sys_jump()` 内部执行上述第 1~9 步，末端等价于 `boot_jump_asm()`。若 EVT 启动文件已设置 `sp`，第 7 步可省略。

**RISC-V 与 Cortex-M 的差异（不可照搬）**

| 项 | Cortex-M（参考项目） | CH32V407（本设计） |
|---|---|---|
| 镜像首字 | 初始 MSP | 第一条指令（WCH 启动文件的 `j` 指令） |
| 栈指针来源 | 硬件从向量表首字装载 MSP | 无硬件装载；由启动文件或跳转方写 `sp` |
| 入口地址 | 向量表第二字（Reset_Handler） | `APP_BASE` 本身 |
| 中断向量 | `SCB->VTOR = APP_BASE` | `mtvec` 由 App 启动文件设置；Bootloader 不写 App 的 `mtvec` |
| 跳转指令 | `msr msp` + `bx` | `jr` / `jalr x0, 0(reg)` |
| 指令同步 | `isb` | `fence.i` |

**App 启动文件的职责**（由 `Compiler/startup_ch32v407.c` 承担；向量表顺序取自 WCH EVT `startup_ch32v4x7.S`）：

1. 设置 `sp = _eusrstack`。
2. 设置 `gp = __global_pointer$`（`-msmall-data-limit=8` 时必需）。
3. 设置 `mtvec` 指向 App 向量表。
4. 初始化 `.data`/`.bss`，调用 `SystemInit()`、`main()`。

骨架的启动文件已设置 `sp`、`gp`、`mtvec`：`reset_entry` 中 `la gp, __global_pointer$` / `la sp, _eusrstack`，随后 `csrw mtvec, _start|3`。Bootloader 跳转前仍按上表第 7 条设 `sp`，作为冗余保护。

### 6.5 跳转失败处理

| 失败点 | 检测 | 动作 |
|---|---|---|
| 前置检查失败 | 跳转前 | 不跳；写 `last_error`；按 FAILED 分支进 Recovery/回滚 |
| 跳转后 App 未在 3s 内确认 | 下次启动读到 `flags.APP_UNCONFIRMED=1` | `fail_count++`；达到 3 回滚/Recovery（见 §6.2） |
| App 触发 trap/异常 | 由 App 的 trap 处理或 IWDG | 同上 |
| 跳转指令返回（异常情况） | `boot_jump_asm` 后不可达 | 进入 `for(;;)` 死循环，等 IWDG 复位 |

Bootloader 在跳转前把 `flags.APP_UNCONFIRMED` 写 `1`（已为 `1` 则不重复写），同时把 `DR1` 写 `0x0000C0DE` 仅作日志镜像；App 在 `app_ota_confirm()` 中清 `APP_UNCONFIRMED`、清 `fail_count`、清 `DR1`。

## 7. Recovery 行为

### 7.1 运行形态

| 项 | 值 |
|---|---|
| 调度 | 裸机主循环，无 RTOS |
| 网络栈 | LwIP `NO_SYS=1` |
| 主循环 | `rec_iap_poll(); pl_net_poll(); dev_eth_poll_link(); pl_iwdg_feed();`（IWDG 落地后加入 `pl_iwdg_feed()`） |
| 通道 | UDP 10011 + USART1 救援（115200 8N1） |
| 堆 | 无；所有缓冲静态分配 |
| 文件系统 | 无 |
| 可写 Flash | `BOOTMETA`、`PARAM`（0x02）、`STAGING` |
| 禁止写 | 自身 `RECOVERY`、`APP`、`GOLDEN`、`BL` |

**实现状态（2026-11-09 更新）**：网口板级（`pl_eth`/`pl_net`/`dev_eth`/`ThirdParty/LwIP`）
已与 app 同步并上板验证（ping 56/32/1472B 与加压 0% 丢包）；本工程编入的 LwIP 协议集为
IPv4 + ARP + ICMP（TCP/UDP 关闭；App 于 2026-11-09 为测试模块扩为 TCP/UDP，与本工程的
LwIP 目录差异属有意，见 `docs/②架构契约/②接口契约.md` §6 开篇），**UDP 10011 的传输层与 `rec_iap_poll()` 帧协议尚未实现**
。**2026-12-04 更新**：0E 收包与 Staging 写入已实现并板上验收（
`Common/Device/Common/Iap` + `svc::Net`，见 docs/②架构契约/④远程升级协议.md §2.1 实现状态）。

### 7.2 启动与超时

| 入口状态 | 动作 |
|---|---|
| `RECOVERY_REQ` | 启动 60s 定时器，等待 0x04 |
| `DOWNLOADING` | bitmap 已丢失；等待 0x04 重新开始；启动 60s 定时器 |
| `STAGED` / `INSTALLING` / `ROLLBACK` | 不应进入 Recovery；若因 BKP 强制进入，按 `RECOVERY_REQ` 处理并丢弃 Staging 状态 |
| `FAILED` / `IDLE` | 等待 0x04；App 有效时 60s 后回 App |

| 超时 | 值 | 动作 |
|---|---|---|
| 等待 0x04 | 60s | `update_sta=FAILED`；App 有效则复位回 App；否则留在 Recovery |
| 整个下载会话 | 600s | 中止；`FAILED` |
| 0x04 擦除 | 10s | 返回失败；保持 `RECOVERY_REQ` |
| 0x05 完成应答 | 最后帧后 3s | 返回缺帧列表或失败哨兵 |

### 7.3 收包写 Staging

1. `0x04`：校验 `size_words`、可选 `crc32`、可选 `version`、可选 `flags`；擦除 Staging 的 `ceil(stg_size/4KB)` 个扇区；写 `DOWNLOADING`、`stg_size`、`stg_crc32`、`stg_version`；应答结果。
2. `0x05`：`slot = seq - 1`，地址 `STAGING_BASE + slot×1024`；写 `len` 个 word；置 bitmap 位；重复帧直接忽略（不重写 Flash）。
3. 完成：bitmap 全覆盖后复算 Staging CRC；与声明值比较（0x04 未声明则跳过）；通过则写 `STAGED`，否则写 `FAILED`。
4. `0x07`：应答后 50ms 复位；Bootloader 执行安装。

**帧与 Staging 的约束**

| 项 | 值 |
|---|---|
| 帧载荷 | 1~256 word（4~1024B） |
| 非末帧载荷 | 必须 256 word；否则该槽无法补齐（Flash 不能原地重写） |
| 末帧载荷 | `stg_size/4 - (max_frames-1)×256`，1~256 word |
| 最大帧数 | `max_frames = ceil(stg_size / 1024)` ≤ 256 |
| 帧序号 | `1..max_frames`，**从 1 开始（D3，定稿）**；`0` 与越界值非法 |
| 目标地址 | `STAGING_BASE + (seq-1)×1024`（`seq=1` → `+0`） |

### 7.4 安装条件

Recovery 在 0x04/0x05 阶段判定版本、空间与声明 CRC；Bootloader 在擦 App 之前复验安装前置条件（长度、Staging CRC、`layout_ver`），**不比较版本**。下表的「判定点」列区分会话准入与安装前复验，版本项只有 Recovery 一处。

| 条件 | 判据 | 判定点 | 不满足 |
|---|---|---|---|
| 空间 | `stg_size ≤ STAGING_SIZE` 且 `stg_size ≤ APP_SIZE` | Recovery（0x04） | `0x04` 返回 `E_NO_SPACE` |
| 长度 | `stg_size > 0` 且 4 字节对齐 | Recovery（0x04） | `0x04` 返回 `E_SIZE` |
| 整片 CRC | 复算值 == `stg_crc32` | Recovery（0x05 完成时） | `FAILED`；不写 `STAGED` |
| 版本 | 符合 §10.3 的版本规则 | **仅 Recovery（0x04）** | `0x04` 返回 `E_VER` / `E_DOWNGRADE` |
| 分区版本 | `layout_ver` == 本固件支持的版本（当前 `1`） | Recovery（0x04）+ Bootloader（安装前复验） | `0x04` 返回 `E_STATE`；Bootloader 直接进 Recovery |
| Staging 完整性 | 复算 Staging CRC == `stg_crc32` | Bootloader（擦 App 前） | `FAILED`，不擦 App |

**为什么禁止降级的判定点只放在 Recovery**

> 默认禁止降级：声明版本低于当前 `app_version` 时拒绝安装；仅当 0x04 置 `flags.allow_downgrade=1` 时放行；判定点在 Recovery，Bootloader 不比较版本。

1. 判定需要两个只在升级会话里存在的信息：0x04 声明的 `version` 与 `flags.allow_downgrade`。Bootloader 启动时既没有会话，也没有 flags，只能看到 BOOTMETA 里的 `stg_version`；若在 Bootloader 判，`allow_downgrade` 的语义无法传递。
2. Recovery 在擦 Staging 之前就能拒绝（回 `E_DOWNGRADE`，不擦任何扇区），避免白擦 64 个扇区；Bootloader 判则要等下载完成、复位进入安装阶段才拒绝，浪费一次完整传输。
3. Bootloader 必须保持策略无关：产线/售后用 SWD 或烧录器写入任意版本时也要经过 Bootloader 启动。若 Bootloader 也判版本，返修回退旧版会被卡死，必须额外改 BOOTMETA 才能开机。
4. 两处都判会产生两套错误语义（0x04 的 `E_DOWNGRADE` 与启动阶段的静默拒绝），现场无法区分「被协议拒绝」与「镜像装完起不来」。

Bootloader 侧对应的前置条件只剩：`stg_size` 合法、Staging CRC、`stg_version` 字符串格式、`layout_ver`。

### 7.5 安装时序与掉电保护

```
Recovery: 0x04 → 版本判定（默认禁止降级）→ DOWNLOADING → 擦 Staging → 应答
Recovery: 0x05×N → 写 Staging → bitmap
Recovery: 完成 → 复算 CRC → STAGED → 应答空缺帧列表
上位机:   0x07 → 应答 → 50ms → 复位
Bootloader: STAGED → INSTALLING → 擦/拷 App → 复算 App CRC
Bootloader: 通过 → IDLE + app_* + APP_UNCONFIRMED=1 → 跳 App
App:       3s + 自检 → app_ota_confirm() → fail_count=0、APP_UNCONFIRMED=0、DR1 清
```

**BOOTMETA 原子顺序**

| 序号 | 写入值 | 之后才允许的动作 |
|---|---|---|
| 1 | `DOWNLOADING` + `stg_*` | 擦/写 Staging |
| 2 | `STAGED` + 实算 `stg_crc32` | 应答完成；允许复位 |
| 3 | `INSTALLING` | 擦/写 App |
| 4 | `IDLE` + `app_*` + `fail_count=0` + `flags.APP_UNCONFIRMED=1` | 跳 App |
| 5 | `fail_count=0` + `flags.APP_UNCONFIRMED=0`（App 确认） | 清 DR1 |

每次写入都是「擦非活动副本 → 写 → 回读 CRC → `seq+1`」；当前副本在新副本校验通过前始终有效。

### 7.6 禁止事项

1. 升级会话期间禁止其它模块写 Flash：`dev_param_save()` 在 `update_sta ∈ {RECOVERY_REQ, DOWNLOADING, STAGED, INSTALLING, ROLLBACK}` 时返回 `ERR_BUSY`。
2. `0x02` 在下载会话中不执行、不应答；主机超时后重试。
3. 擦/写期间关全局中断；以太网接收可丢包，由缺帧重传恢复。
4. 禁止写 Golden；Golden 只由出厂烧录器写入。
5. 禁止在中断上下文调用 `pl_flash_*`。

## 8. Golden 策略

| 项 | 规则 |
|---|---|
| 内容 | 出厂/已知良好 App 镜像，与 App 槽同尺寸（256KB） |
| 更新 | 只由出厂烧录器写入；OTA 不写、不擦 |
| 有效性 | `flags.GOLDEN_VALID=1`、`0 < golden_size ≤ APP_SIZE` 且 4 字节对齐、`golden_crc32` 正确；Golden 区未用字节保持 `0xFF`，CRC 只覆盖 `golden_size` 字节 |
| 校验时机 | 出厂写入后校验；回滚前校验；正常启动不校验（节省启动时间） |
| 回滚触发 1 | 连续 3 次启动未确认（`BOOTMETA.fail_count` 达到 3）且 Golden 有效 |
| 回滚触发 2 | App 整片 CRC 失败且 Golden 有效（立即回滚，不等 3 次） |
| 回滚触发 3 | `update_sta=ROLLBACK` |
| 回滚后仍失败 | 回滚后 `app_crc32 == golden_crc32`（当前 App 已是 Golden 镜像），又连续 3 次未确认：判定 Golden 亦不可用，不再重复回滚，置 `FAILED` + `last_error=E_ROLLBACK`，停在 Recovery |
| 不触发 | Staging CRC 失败、版本非法、空间不足：旧 App 不受影响，不回滚 |

**回滚步骤**

1. 校验 Golden 整片 CRC == `golden_crc32`；失败 → `last_error=E_GOLDEN_CRC`，进 Recovery，不回滚。
2. 写 `update_sta=ROLLBACK`、`rollback_cnt+1`、`seq+1`。
3. 逐 4KB 扇区：擦 App 扇区 → 从 Golden 拷 4KB（末扇区只拷 `golden_size` 剩余字节）→ 回读校验 → 喂狗。
4. 对 App 整片复算 CRC == `golden_crc32`。
5. 写 `app_size=golden_size`、`app_crc32=golden_crc32`、`app_version` 置空、`update_sta=IDLE`、`fail_count=0`、`flags.ROLLED_BACK=1`、`flags.APP_UNCONFIRMED=1`、`seq+1`。
6. 跳 App（`APP_UNCONFIRMED` 已为 1，不再重复写）；App 首次确认时把 `FW_VERSION` 写回 `app_version`，并清 `APP_UNCONFIRMED`。

**回滚后的 BOOTMETA 标记**

| 字段 | 值 |
|---|---|
| `update_sta` | `IDLE` |
| `app_size` / `app_crc32` | Golden 的值 |
| `app_version` | 空；App 首次确认时写回 `FW_VERSION` |
| `fail_count` | `0` |
| `rollback_cnt` | 原值 + 1 |
| `flags.GOLDEN_VALID` | 保持 `1` |
| `flags.ROLLED_BACK` | `1`；下一次成功安装并确认后清 `0` |
| `flags.APP_UNCONFIRMED` | `1`；App 首次确认时清 `0` |
| `last_error` | `E_ROLLBACK` |

回滚后 `0x03` 的 `state=0`；版本在 App 首次确认前为空，确认后为 Golden 的 `FW_VERSION`。版本号回退是上位机识别回滚的唯一 0E 可见信号；`ROLLED_BACK` 只在日志/SWD 可见。

## 9. IWDG

| 项 | 值 |
|---|---|
| 实例 | 片内独立看门狗（无外部看门狗芯片） |
| 时钟源 | LSI ≈ 40kHz（无 32.768kHz 晶振） |
| 超时 | 默认 5000ms（`BOARD_IWDG_TIMEOUT_MS`，2026-11-04 落地：主循环单次迭代最坏阻塞 ≈2.2s，5s 留 ≈2.3 倍余量；推导见 `Config/board_config.h` 注释与 docs/②架构契约/②接口契约.md §1.4） |
| 启动 | app：网口 bring-up（`dev_eth_start()` + 失败自愈重建）之后启动——裸机阶段在主循环前（已落地）；RTOS 骨架阶段在 `compat_task` 首轮（该任务创建于 bring-up 之后，窗口语义等价，2026-11-04 上板验证）；Bootloader 初始化后立即启动（无网口、无长阻塞，2026-12-04 落地）；启动后不可关闭，只能复位 |
| 运行中改超时 | 不允许：启动后预分频/重载锁定（`pl_iwdg_config()` 返回 `ERR_STATE`，与数据手册一致） |

**喂狗点**

| 目标 | 喂狗点 | 最大间隔 |
|---|---|---|
| Bootloader | 每次扇区擦除后、每 4KB 拷贝后、CRC 前后、跳转前（2026-12-04 落地） | 单扇区最坏 ≈ 290ms |
| Recovery | 主循环每轮；0x04 擦除每扇区之间；0x05 每帧写入后（2026-12-04 落地） | 单帧最坏 4×15ms = 60ms |
| App | 裸机阶段：主循环每轮 `pl_iwdg_feed()`（2026-11-04 已被 RTOS 骨架取代）；RTOS 骨架阶段：`compat_task`（最低优先级用户任务）每轮 `pl_iwdg_feed()`（已落地 2026-11-04，上板实测：运行中停喂 5s 内复位、`IWDGRSTF=1`）；任务拆分后 `dev_wdg_poll()` 所有任务签到新鲜才喂 [待实施] | 裸机 < 2.2s；RTOS 骨架 < 2.2s；RTOS 正式 500ms 签到窗口 |

**未确认启动计数落盘（D6）**

> 连续 3 次启动未确认（`BOOTMETA.fail_count` 达到 3）→ 自动用 Golden 回滚。

| 项 | 规则 |
|---|---|
| 权威计数 | `BOOTMETA.fail_count`（偏移 `0x64`，双份记录 + CRC，掉电保持） |
| 未确认标志 | `BOOTMETA.flags.APP_UNCONFIRMED`（bit4）：跳转 App 前置 `1`，App 确认后清 `0` |
| 递增时机 | 每次 Bootloader 启动读到 `APP_UNCONFIRMED=1` 且复位原因不是 PIN 时，`fail_count+1` 并写一次记录 |
| 达到阈值 | `fail_count` 达到 3：当前 App **不是** Golden 镜像（`app_crc32 != golden_crc32`）→ 按 §8 回滚；已是 Golden 镜像 → `FAILED` + `E_ROLLBACK` 进 Recovery（不重复回滚） |
| 清零条件 | ① App 确认（3s + 自检通过）；② 安装提交；③ 回滚完成；④ 出厂默认 |
| 会话镜像 | BKP `DR1=0xC0DE`（未确认）、`DR2`（计数快照），只作日志；**BKP 掉电丢失，不作判定依据** |
| 写入次数 | 正常启动每电源周期 2 次（跳转前置 `1`、确认后清 `0`；已为 1 时跳过置位）；未确认启动额外 1 次（递增） |
| 寿命 | 每次写擦 1 个扇区；2 扇区轮换；50K 次擦写（表 3-18 器件级 NEND，TA=25℃）⇒ ≥50K 次启动（10 次/天约 13 年；高温下按手册降额，寿命口径保守取 50K） |
| 不清零 | `APP_UNCONFIRMED=0` 时的 IWDG 复位不计入、不写 Flash |

**为什么计数不能只靠 BKP**：本板 VBAT 直接接 VCC，整机掉电后 DR1/DR2 归零（docs/②架构契约/②接口契约.md §1.7 约束 2）。若以 DR1 为权威，用户连续三次「上电→启动失败→拔电」不会触发回滚，设备永远停在坏镜像；把未确认标志放进 BOOTMETA 后，掉电与复位走同一条计数路径。

## 10. 版本与兼容

### 10.1 版本号规则

| 项 | 规则 |
|---|---|
| 格式 | `MAJOR.MINOR.PATCH`，ASCII，1~15 字符，`NUL` 填充到 32B |
| `MAJOR` | 分区表、记录格式、协议不兼容变更；必须与当前 `layout_ver` 匹配 |
| `MINOR` | 向后兼容的功能增加 |
| `PATCH` | 向后兼容的修复 |
| 合法字符 | `0`~`9`、`.`；不允许空串、前导 `+`/`-`、空格 |
| 解析 | 逐段十进制，溢出按非法处理 |

### 10.2 镜像头（`.ota` 包，32B）

镜像头是**上位机侧打包头**，不写入 App 区；0x05 传输的字节从包头之后开始，App 镜像第 0 字仍是入口指令。

| 偏移 | 长度 | 类型 | 字段 | 取值 |
|---|---|---|---|---|
| `0x00` | 4 | `char[4]` | `magic` | `"OTA5"`（`4F 54 41 35`） |
| `0x04` | 2 | `uint16_t` | `hdr_version` | `1` |
| `0x06` | 2 | `uint16_t` | `hdr_size` | `32` |
| `0x08` | 4 | `uint32_t` | `image_size` | 补齐后的字节数，4 的倍数，`4..262144` |
| `0x0C` | 4 | `uint32_t` | `image_crc32` | CRC32-MPEG2，覆盖 `image_size` 字节 |
| `0x10` | 8 | `char[8]` | `product_code` | `"5230088"` + `NUL` |
| `0x18` | 1 | `uint8_t` | `ver_major` | `0..255` |
| `0x19` | 1 | `uint8_t` | `ver_minor` | `0..255` |
| `0x1A` | 1 | `uint8_t` | `ver_patch` | `0..255` |
| `0x1B` | 1 | `uint8_t` | `ver_stage` | `0`=release、`1`=beta、`2`=rc |
| `0x1C` | 2 | `uint16_t` | `build` | `0..65535` |
| `0x1E` | 2 | `uint16_t` | `layout_ver` | `1` |

包尾：4B CRC32-MPEG2，覆盖「32B 头 + 补齐后的镜像」；只用于上位机自检，不随 0x05 下发。

### 10.3 降级规则

> 默认禁止降级：声明版本低于当前 `app_version` 时拒绝安装；仅当 0x04 置 `flags.allow_downgrade=1` 时放行；判定点在 Recovery，Bootloader 不比较版本。

| 场景 | 允许 | 条件 |
|---|---|---|
| 新版本 > 当前版本 | 是 | 版本合法、CRC 通过 |
| 新版本 == 当前版本 | 是 | 视为修复重装；需 `flags.force_reinstall` 或当前 App 无效 |
| 新版本 < 当前版本 | **默认否** | 仅当 0x04 扩展 `flags.allow_downgrade=1` |
| 当前 App 无效（`app_size=0` 或 CRC 失败）或 `app_version` 为空 | 是 | 任意合法版本 |
| `MAJOR` 不同 | 否 | 需 `allow_downgrade=1` 且 `layout_ver` 相同 |

**判定点与理由**：版本比较只在 Recovery 处理 0x04 时进行（§7.4），Bootloader 只复验 `stg_size`、Staging CRC、`stg_version` 格式与 `layout_ver`。原因有三：① `allow_downgrade` 与声明版本只存在于 0x04 会话，Bootloader 拿不到；② Recovery 在擦 Staging 前即可返回 `E_DOWNGRADE`，不浪费 64 个扇区的擦除与一次完整传输；③ Bootloader 保持策略无关，产线/售后才能用烧录器写入任意版本而不被版本门卡住。两处都判会产生两套错误语义，现场无法区分拒绝来源。

Golden 版本不单独存储；降级比较只针对当前 App 的 `app_version`。回滚后 `app_version` 由 Golden 首次启动确认时写回。

### 10.4 分区表变更

| 变更 | 允许方式 |
|---|---|
| 记录新增字段（不改变总长） | 使用 `reserved`；`rec_ver` 不变；旧读者忽略新增字段 |
| 记录扩展（总长增加） | `rec_size` 增大、`rec_ver` 不变；读取方按 `rec_size` 计算 CRC 并解析已知前缀，忽略尾部新增字段 |
| 缩小/移动 App/Staging/Golden | **不支持 OTA 原地迁移**；必须 `layout_ver+1`，用 SWD/出厂工具重写 BL+Recovery+BOOTMETA，再 OTA App |
| 增加/缩小 RESERVE | 不影响其它区；`layout_ver` 不变 |
| 删除 Golden | 需 `layout_ver+1`；回滚能力丢失，改为服务器保留旧版 |

**迁移步骤（layout_ver 1 → 2）**

1. 停止 OTA；记录当前版本与 Golden。
2. 出厂工具重写 BL、Recovery、BOOTMETA（`layout_ver=2`、新的 `APP/STAGING/GOLDEN` 基址）。
3. 重写 Golden。
4. 使用 `layout_ver=2` 的 `.ota` 包，通过 0x06→0x04→0x05→0x07 安装新 App。
5. 旧 `.ota` 包（`layout_ver=1`）由上位机拒绝；设备不解析 `.ota` 包头，只按自身 BOOTMETA 的 `layout_ver` 处理 0x04。

### 10.5 App 确认与版本回写

1. 安装时若 0x04 带 `version[32]`，`app_version` 取该值。
2. 未带版本时，`app_version` 置空；App 首次启动确认时若 `FW_VERSION != app_version`，写一次 BOOTMETA。
3. 版本字符串只在变化时写，避免每次启动擦扇区。
4. **FAILED → IDLE（2026-12-04 补）**：App 确认时若 `update_sta == FAILED`，一并恢复 `IDLE`
   （状态机允许 FAILED→IDLE）。否则「App 启动失败 N 次 → Boot 写 FAILED 进 Recovery →
   FAILED 分支发现 App CRC 完好又跳回 App」之后，`0x03` 永远上报状态 2（FAILED）。

## 11. 与参考项目（3833024）的差异

| 项 | 参考项目 | 本设计 | 影响 |
|---|---|---|---|
| Bootloader | 16KB | 32KB | 增加安装/回滚/双份记录 |
| Recovery | 224KB | 160KB | 去掉 TCP/RTT/业务协议 |
| App | 768KB | 256KB | 纯底层 + LwIP + OTA |
| 配置区 | 16KB 单份 `SysInfo_t`（72B） | 8KB BOOTMETA（160B 双份）+ 8KB PARAM（68B 双份） | 掉电安全；参数与元数据分离 |
| 暂存区 | 无 | 256KB Staging | 先校验后安装 |
| Golden | 无 | 256KB | 本地回滚 |
| IAP 落点 | 直接写 App | 写 Staging | 下载期间旧 App 不受影响 |
| 最大帧数 | 768（768KB） | 256（256KB） | 与 App 槽一致；bitmap 32B |
| 完成动作 | 写 `app_info.crc32` + `updated` | 写 `stg_crc32` + `STAGED` | 安装交给 Bootloader |
| 整片 CRC 比对 | 只算不比对 | 与 0x04 声明值比对 | 端到端完整性 |
| 跳转 | Cortex-M `msr msp` + `bx` | RISC-V `sp` + `fence.i` + `jr` | 不可移植 |
| App 存在性 | 首字为合法 MSP | `app_size` + 整片 CRC + 入口 JAL 辅助判据 | RISC-V 无 SP 装载 |
| 传输 | UDP 10011 | UDP 10011 + USART1 | 网络配错时可救援 |
| 版本 | App 启动写 `PROGRAM_CODE` | 0x04 可带版本；App 首启回写 | 升级后立即可查 |
| 崩溃计数 | RTC BKP DR1（掉电丢失） | BOOTMETA `fail_count`（掉电保持） | 跨电源周期计数 |

## 12. 地址与常量交叉核对

### 12.1 分区常量核对

| 常量 | docs/②架构契约/③Flash分区与Bootloader.md §3 分区表 | 05 正文 | docs/③工程历史/①工程规范与构建.md（附录卷 II）§1.5/§2、docs/②架构契约/②接口契约.md §2.1 | 06 引用处 | 一致 |
|---|---|---|---|---|---|
| `FLASH_BASE` | `0x0000_0000` | §2 | `0x00000000U` | §1.1 | 是 |
| `FLASH_END`（末址/不含） | `0x000F_7FFF` / `0x000F_8000` | §2 | `0x000F8000U`（`PL_FLASH_END`，不含） | — | 是 |
| `FLASH_ZERO_WAIT_END` | `0x0008_0000` | §4 | `0x00080000U` | — | 是 |
| `BL_BASE` / `BL_SIZE` | `0x0000_0000` / 32KB | §6.1、§7.1 | `0x00000000U` / `32U*1024U` | — | 是 |
| `BOOTMETA_BASE` / `SIZE` | `0x0000_8000` / 8KB | §5.2、§6.2、§10.1 | `0x00008000U` / `8U*1024U` | §1.1、§4.7、§10.1 | 是 |
| `PARAM_BASE` / `SIZE` | `0x0000_A000` / 8KB | §5.3、§6.1 | `0x0000A000U` / `8U*1024U` | §1.1、§4.3、§11 | 是 |
| `RECOVERY_BASE` / `SIZE` | `0x0000_C000` / 160KB | §7.1 | `0x0000C000U` / `160U*1024U` | §2.2（仅名称） | 是 |
| `APP_BASE` / `SIZE` | `0x0003_4000` / 256KB | §6.3、§6.4 | `0x00034000U` / `256U*1024U` | §1.1、§4.4、§5.3 | 是 |
| `STAGING_BASE` / `SIZE` | `0x0007_4000` / 256KB | §7.3 | `0x00074000U` / `256U*1024U` | §1.1、§6.2 | 是 |
| `GOLDEN_BASE` / `SIZE` | `0x000B_4000` / 256KB | §8 | `0x000B4000U` / `256U*1024U` | §1.1 | 是 |
| `RESERVE_BASE` / `SIZE` | `0x000F_4000` / 16KB | §3 | 注释 `0x000F4000 ~ 0x000F7FFF` | — | 是 |
| `RAM_BASE` / `SIZE` | —（不在 Flash 分区表） | §6.4（`sp` 顶 `0x2003_2000`） | `RAM_BASE` / `RAM_SIZE` | — | 是 |

### 12.2 地址算术核对

| 检查 | 计算 | 结果 |
|---|---|---|
| 总容量 | `0x000F_8000 - 0x0000_0000` | `0xF8000` = 992KB |
| 分区求和 | 32+8+8+160+256+256+256+16 | 992KB |
| App 结束 | `0x0003_4000 + 0x40000 - 1` | `0x0007_3FFF` |
| Staging 结束 | `0x0007_4000 + 0x40000 - 1` | `0x000B_3FFF` |
| Golden 结束 | `0x000B_4000 + 0x40000 - 1` | `0x000F_3FFF` |
| Reserve 结束 | `0x000F_4000 + 0x4000 - 1` | `0x000F_7FFF` |
| Staging 零等待段 | `0x0008_0000 - 0x0007_4000` | `0xC000` = 48KB |
| App 最大帧数 | `256KB / 1KB` | 256 |
| bitmap | `256 / 8` | 32B |
| RAM 顶 | `0x2000_0000 + 200KB` | `0x2003_2000` |

### 12.3 记录长度核对

| 记录 | 字段末偏移 | CRC 偏移 | 总长 | 页内余量 |
|---|---|---|---|---|
| BOOTMETA | `reserved` 结束 `0x9B` | `0x9C` | `0xA0` = 160B | 96B |
| PARAM | `pad` 结束 `0x3F` | `0x40` | `0x44` = 68B | 188B |

## 13. 待实测项

> 与 D1~D6 决议相关的条目已全部关闭：0x02 应答长度、0x03 单位、0x05 序号、出厂默认参数、降级判定点、3 次回滚均已定稿，见 docs/②架构契约/④远程升级协议.md §1.2、§14。

| # | 项 | 影响 | 验证方法 |
|---|---|---|---|
| 1 | 零等待区实际起始地址 | App 上限、Staging 边界 | 同代码双地址 `mcycle` 基准 |
| 2 | WCH CRC 单元是否与 0E 示例一致 | 帧/镜像 CRC 兼容 | 用 docs/②架构契约/④远程升级协议.md §7 测试向量比对；不一致改用软件 |
| 3 | IWDG 运行中能否改超时 | Bootloader 跳转窗口 | 启动后改 `RLR` 实测 |
| 4 | LSI 实际频率与温漂 | IWDG 实际超时 | 示波器测复位周期 |
| 5 | ~~启动文件是否设置 `sp`/`gp`/`mtvec`~~ **已关闭** | 跳转实现 | `Compiler/startup_ch32v407.c` 的 `reset_entry` 已设置三者；上板后由调试器读寄存器复核 |
| 6 | RTC 备份寄存器数量与复位保持范围 | `pl_rtc_bkp` 的 `PL_RTC_BKP_REG_COUNT` | 读 EVT 头文件；复位/掉电各测一次。本板 VBAT 接 VCC，掉电必丢；DR0~DR2 已够本设计使用 |
| 7 | 256B 页内部分写入 | 末帧补齐 | 写 1/4/255/256B 后回读 |
| 8 | 扇区擦除/页编程最大时间 | IWDG 余量 | 全片擦写计时 |
| 9 | 非零等待区 DMA 限制 | Staging 拷贝方式 | DMA 读 Staging 对比 CPU 拷贝 |

原第 10 项「`pl_rtc` 模块缺口」已关闭：`pl_rtc_bkp_read()` / `pl_rtc_bkp_write()` 已定义于 docs/②架构契约/②接口契约.md §1.7，含寄存器范围、掉电不保持与 BOOTMETA 配合说明。
