# LwIP 2.2.1（第三方，裁剪引入）

## 来源与版本

| 项 | 值 |
|---|---|
| 版本 | **LwIP 2.2.1**（`LWIP_VERSION_MAJOR=2 / MINOR=2 / REVISION=1`） |
| 上游 | 官方 release `STABLE-2_2_1_RELEASE`（`https://github.com/lwip-tcpip/lwip`，2026-11-03 经代理取得） |
| 引入方式 | 仅复制 `src/` 子集；未修改任何上游源文件（保持上游原样，见 docs/03 §11） |
| 选型依据 | 用户路线 1（RT-Thread 配套 lwIP）：查证 RT-Thread master 的 `components/net/lwip/lwip-2.2.1/src` 与上游 `STABLE-2_2_1_RELEASE` **逐字节一致**（opt.h / init.c 抽查），RTOS 耦合只在其 `port/sys_arch.c`（rt_sem/rt_mutex，NO_SYS=1 用不到）；故直接采用 2.2.1 源，移植层（arch/lwipopts.h）保持本工程自研，零 RTOS 耦合 |
| 为什么不用 EVT 自带栈 | WCH EVT 的 ETH 例程使用闭源 WCHNET 库（`libwchnet.a`），无 LwIP 移植；本工程按 docs/02 §6.2 要求移植官方 LwIP |

## 目录结构

```
ThirdParty/LwIP/
├── lwipopts.h        # 工程配置（NO_SYS=1、静态 IP、IPv4+ARP+ICMP+TCP+UDP、软件校验和）
├── arch/
│   ├── cc.h          # 编译器抽象（小端、LWIP_PLATFORM_ASSERT/DIAG 占位）
│   ├── sys_arch.h    # NO_SYS=1 空占位
│   └── perf.h        # PERF 关闭占位
├── include/          # src/include 原样（含 lwip/、netif/ 头）
├── core/             # 核心：init/def/mem/memp/netif/pbuf/stats/sys/timeouts/
│   │                 #   inet_chksum/ip/tcp/tcp_in/tcp_out/udp + ipv4/{ip4,ip4_addr,ip4_frag,etharp,icmp}
└── netif/            # 仅 ethernet.c（含 ethernet_input 分流与 etharp 交接）
```

裁剪掉：api/、apps/、RAW/DHCP/DNS/IGMP/SNMP、IPv6、PPP、slip、lowpan6、altcp/dns/acd
源文件。TCP/UDP 于 2026-11-09 为 App 的链路测试模块（`docs/02` §6.4）开启，
`core/tcp.c` `tcp_in.c` `tcp_out.c` `udp.c` 自 `STABLE-2_2_1_RELEASE` 原样补入；
Recovery 工程仍保持 ICMP-only（不编入这 4 个文件、`lwipopts.h` 未改）。

## lwipopts.h 关键参数

| 项 | 值 | 说明 |
|---|---|---|
| `NO_SYS` | 1 | 无 TCPIP 线程，主循环 `pl_net_poll()` 轮询 |
| `MEM_ALIGNMENT` | 4 | 32 位对齐 |
| `MEM_SIZE` | 28 KB | LwIP 堆，静态放 .bss；TCP 发送 pbuf 从该堆分配（2026-11-09 峰值实测 22 000B 后由 32KB 下调，留 25%+ 余量） |
| `PBUF_POOL_SIZE` / `PBUF_POOL_BUFSIZE` | 8 / 1536 | 接收缓冲池 ≈12.4KB；实测峰值 2，取 8 是为满足 lwIP `TCP_WND ≤ 池容量` 校验 |
| `MEMP_NUM_PBUF` | 4 | 通用 pbuf 池（实测峰值 0，取最小安全值） |
| `MEMP_NUM_UDP_PCB` / `MEMP_NUM_TCP_PCB` / `MEMP_NUM_TCP_PCB_LISTEN` | 2 / 12 / 2 | UDP 测试 + TCP 监听/连接；12 为连接风暴实测峰值，不缩 |
| `MEMP_NUM_TCP_SEG` | 32 | 实测峰值 14；lwIP `init.c` 要求 ≥ `TCP_SND_QUEUELEN`（32） |
| `MEMP_NUM_SYS_TIMEOUT` | 6 | TCP 慢定时器 + ARP；实测峰值 2（2026-11-09 由 16 下调） |
| `TCP_MSS` / `TCP_WND` / `TCP_SND_BUF` | 1460 / 8×MSS (11680) / 16×MSS (23360) | 直接决定吞吐，2026-11-09 RAM 缩减中不缩 |
| `TCP_SND_QUEUELEN` | 32 | 发送队列上限，`≥ 2×SND_BUF/MSS` |
| `TCP_QUEUE_OOSEQ` | 0 | 乱序段丢弃（直连链路无乱序），省内存 |
| `ARP_TABLE_SIZE` | 4 | 最小 ARP 表 |
| `LWIP_ICMP` / `LWIP_ARP` / `LWIP_ETHERNET` | 1 | ping 与邻居解析 |
| `LWIP_TCP` / `LWIP_UDP` | 1 | 2026-11-09 为测试模块开启 |
| `LWIP_RAW/DHCP/DNS/IGMP/AUTOIP` | 0 | 仍关闭 |
| `IP_REASSEMBLY` / `IP_FRAG` | 0 | 内存最小化 |
| `CHECKSUM_GEN_*` / `CHECKSUM_CHECK_*` | 1 | 软件校验和（与 EVT 例程默认一致；硬件校验和 CHKSUM_CR/CIC 留待后续） |
| `LWIP_STATS` / `LWIP_DEBUG` | 0 | 关闭统计与调试（RAM 缩减测量期曾临时开 `MEM_STATS/MEMP_STATS`，测完已恢复） |

> 2026-11-09 RAM 安全缩减：六场景峰值实测后，堆 32→28KB、池 16→8、`MEMP_PBUF` 16→4、
> `SYS_TIMEOUT` 16→6、`TCP_SEG` 40→32；配合 `pl_eth` TX 环 16→4，App RAM
> 131 488→95 840 B。定档依据与逐项回退记录见 `docs/02` §6.2、`docs/04` §14.4。

IP 参数为运行期配置（dev_eth/pl_net），不在 lwipopts.h 写死。

## 2.1.2 → 2.2.1 适配点（2026-11-03 重构记录）

1. **`ip4_addr_get_u32` 签名收紧**：2.2.x 改为 `((src)->addr)` 直取成员（2.1.x 是 `(void*)` 强转），
   对 `ip_addr_t*` 直接调用会编译失败；`pl_net_adapt.c` 改用 `ip_2_ip4(&netif->ip_addr)` 取 IPv4 视图。
2. **`netif_add` 的 input 参数不得为 NULL**：NO_SYS=1 下它被原样写入 `netif->input`，
   旧代码传 NULL 导致每收一帧即空指针跳 0x0 复位（旧固件「25ms 重启循环」直接原因之一）；
   现传 `ethernet_input`（按以太网类型分流 ARP/IPv4）。
3. **已移除选项**：`CHECKSUM_UNUSED`、`LWIP_SNMP`、`MEMP_NUM_SNMP_*` 不再定义；
   `LWIP_DEBUG`/`LWIP_NOASSERT` 移入 `lwip/debug.h`（仍按 `#ifdef` 判定，lwipopts.h 定义有效）。
4. **`LWIP_ACD`**：默认 `(LWIP_AUTOIP || LWIP_DHCP_DOES_ACD_CHECK)`，两者为 0 时自动关闭，
   `core/ipv4/acd.c` 无需编入。

## 编译选项

- 编译选项：`-w` 静默告警（`App/.eide/files.options.yml` 的 `"<virtual_root>/ThirdParty/LwIP/**"` 规则；
  命令行构建 `build_app_221.sh` 中 LwIP 源列表同样 `-w`），不参与工程 `-Wall -Wextra -Werror` 统计。
- 头文件路径：`-I ThirdParty/LwIP`（lwipopts.h）、`-I ThirdParty/LwIP/include`（lwip/*、netif/*）、
  `-I ThirdParty/LwIP/arch`（cc.h/sys_arch.h/perf.h）。

## 版本历史

| 日期 | 版本 | 变更 |
|---|---|---|
| 2026-10-27 | 2.1.2 | 首次引入（STABLE-2_1_2_RELEASE） |
| 2026-11-03 | **2.2.1** | 网络重构整体替换为 STABLE-2_2_1_RELEASE（= RT-Thread master `lwip-2.2.1` 源），
  pl_net_adapt 适配 2.2.x API，上板 ping 56/32/1472B 全通 |
| 2026-11-09 | 2.2.1 | 为 App 的 TCP/UDP 链路测试开启 `LWIP_TCP/LWIP_UDP`，补入 `core/{tcp,tcp_in,tcp_out,udp}.c`；
  内存池上调（MEM_SIZE 16KB、TCP 发送/接收 2×MSS）；Recovery 副本未同步（仍 ICMP-only） |
