# LwIP 2.2.1（第三方，裁剪引入）

## 来源与版本

| 项 | 值 |
|---|---|
| 版本 | **LwIP 2.2.1**（`LWIP_VERSION_MAJOR=2 / MINOR=2 / REVISION=1`） |
| 上游 | 官方 release `STABLE-2_2_1_RELEASE`（`https://github.com/lwip-tcpip/lwip`，2026-11-03 经代理取得） |
| 引入方式 | 仅复制 `src/` 子集；未修改任何上游源文件（保持上游原样，见 docs/③工程历史/①工程规范与构建.md §11） |
| 选型依据 | 用户路线 1（RT-Thread 配套 lwIP）：查证 RT-Thread master 的 `components/net/lwip/lwip-2.2.1/src` 与上游 `STABLE-2_2_1_RELEASE` **逐字节一致**（opt.h / init.c 抽查），RTOS 耦合只在其 `port/sys_arch.c`（rt_sem/rt_mutex，NO_SYS=1 用不到）；故直接采用 2.2.1 源，移植层（arch/lwipopts.h）保持本工程自研，零 RTOS 耦合 |
| 为什么不用 EVT 自带栈 | WCH EVT 的 ETH 例程使用闭源 WCHNET 库（`libwchnet.a`），无 LwIP 移植；本工程按 docs/②架构契约/②接口契约.md §6.2 要求移植官方 LwIP |

## 目录结构

```
ThirdParty/LwIP/
├── lwipopts.h        # 工程配置（NO_SYS=1、静态 IP、仅 IPv4+ICMP+ARP、软件校验和）
├── arch/
│   ├── cc.h          # 编译器抽象（小端、LWIP_PLATFORM_ASSERT/DIAG 占位）
│   ├── sys_arch.h    # NO_SYS=1 空占位
│   └── perf.h        # PERF 关闭占位
├── include/          # src/include 原样（含 lwip/、netif/ 头）
├── core/             # 最小核心：init/def/mem/memp/netif/pbuf/stats/sys/timeouts/
│   │                 #   inet_chksum/ip + ipv4/{ip4,ip4_addr,ip4_frag,etharp,icmp}
└── netif/            # 仅 ethernet.c（含 ethernet_input 分流与 etharp 交接）
```

裁剪掉：api/、apps/、TCP/UDP/RAW/DHCP/DNS/IGMP/SNMP、IPv6、PPP、slip、lowpan6、
altcp/dns/acd 源文件。TCP/UDP 业务落地时需按 `src/Filelists.mk` 补回对应 .c 并开启
lwipopts 开关。

## lwipopts.h 关键参数

| 项 | 值 | 说明 |
|---|---|---|
| `NO_SYS` | 1 | 无 TCPIP 线程，主循环 `pl_net_poll()` 轮询 |
| `MEM_ALIGNMENT` | 4 | 32 位对齐 |
| `MEM_SIZE` | 8 KB | LwIP 堆，静态放 .bss |
| `PBUF_POOL_SIZE` / `PBUF_POOL_BUFSIZE` | 8 / 1536 | 接收缓冲池 ≈12.3KB |
| `MEMP_NUM_PBUF` | 8 | 通用 pbuf 池 |
| `ARP_TABLE_SIZE` | 4 | 最小 ARP 表 |
| `LWIP_ICMP` / `LWIP_ARP` / `LWIP_ETHERNET` | 1 | ping 最小闭环所需 |
| `LWIP_TCP/UDP/RAW/DHCP/DNS/IGMP/AUTOIP` | 0 | 本轮关闭 |
| `IP_REASSEMBLY` / `IP_FRAG` | 0 | 内存最小化 |
| `CHECKSUM_GEN_*` / `CHECKSUM_CHECK_*` | 1 | 软件校验和（与 EVT 例程默认一致；硬件校验和 CHKSUM_CR/CIC 留待后续） |
| `LWIP_STATS` / `LWIP_DEBUG` | 0 | 关闭统计与调试 |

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
