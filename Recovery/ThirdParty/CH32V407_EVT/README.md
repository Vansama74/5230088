# CH32V407 EVT 设备头（第三方，未修改）

本目录只放 WCH 官方 EVT 的设备访问层头文件，供 `Platform/*.c`、`Core/*.c` 以 `-isystem`
方式包含；不编译任何官方外设驱动源码。

| 文件 | 上游路径 | 版本 |
|---|---|---|
| `ch32v4x7.h` | `EVT/EXAM/SRC/Peripheral/inc/ch32v4x7.h` | V1.0.3 / 2026-08-25 |
| `ch32v4x7_rcc.h` | `EVT/EXAM/SRC/Peripheral/inc/ch32v4x7_rcc.h` | V1.0.1 / 2026-06-26 |
| `core_riscv.h` | `EVT/EXAM/SRC/Core/core_riscv.h` | V1.0.0 / 2025-12-01 |
| `system_ch32v4x7.h` | `EVT/EXAM/WWDG/WWDG/User/system_ch32v4x7.h` | V1.0.0 / 2025-12-01 |
| `reference/startup_ch32v4x7.S` | `EVT/EXAM/SRC/Startup/startup_ch32v4x7.S` | 仅参考，不参与构建 |
| `reference/Link.ld` | `EVT/EXAM/SRC/Ld/Link.ld` | 仅参考，不参与构建 |

来源：沁恒官方 CH32V407/CH32V467 EVT 仓库 `openwch/ch32v407_ch32v467`（本机副本
`/tmp/wch_sdk/ch32v407_ch32v467-main`，2026-09-07 取得），配套数据手册 `CH32V407DS0` V1.1。

约束：

1. 以上文件保持上游原样，不做格式化、不改位域；升级只允许整文件替换并在本表更新版本。
2. `ch32v4x7_conf.h` 是上游设备头包含链的占位文件，本工程不使用 WCH 标准外设库。
3. 设备头只允许被 `Compiler/`、`Core/`、`Platform/Src/*.c` 包含；`Platform/Inc/*.h`
   不得暴露其中的类型（`docs/01_架构总览.md` §1.2）。

## ETH 外设参考（2026-10-27 补充）

本工程 ETH 驱动（`Platform/Src/pl_eth.c`）寄存器直写，位定义与初始化顺序以
EVT 的以下文件为准（经 `/tmp/5230088/` 代理下载核对，**只作参考不编入工程**）：

| 文件 | 上游路径 | 版本 |
|---|---|---|
| `ch32v4x7_eth.h/.c` | `EVT/EXAM/SRC/Peripheral/{inc,src}` | V1.0.1 / 2026-07-01 |
| `eth_driver.c/.h` | `EVT/EXAM/ETH/NetLib/` | V1.0.1 / 2026-07-01 |
| `wchnet.h` | `EVT/EXAM/ETH/NetLib/` | V1.9.0 / 2025-12-01 |

关键结论（写入 `docs/②架构契约/②接口契约.md` §6.1/§11 #8）：内置 PHY 经 MAC SMI 访问（PHY 地址 0x01，
MDC=HCLK/102）；描述符 own 位 = Status[31]（1=DMA 所有）；TX 提交置 FS|LS 后置 OWN；
RX 归还写 Status=OWN；链式描述符走 Buffer2NextDescAddr + RCH/TCH 位。

## LwIP（`../LwIP/`，2026-10-27 引入，2026-11-03 重构为 2.2.1）

网口协议栈 LwIP 2.2.1（官方 release `STABLE-2_2_1_RELEASE`，与 RT-Thread master 自带
`components/net/lwip/lwip-2.2.1` 源逐字节一致，NO_SYS=1 轮询模式）放在同级目录
`ThirdParty/LwIP/`，来源、裁剪、编译选项见 `ThirdParty/LwIP/README.md`。
