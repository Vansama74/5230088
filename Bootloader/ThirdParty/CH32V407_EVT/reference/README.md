# 官方启动文件与链接脚本（仅参考，不参与构建）

| 文件 | 上游路径 | 用途 |
|---|---|---|
| `startup_ch32v4x7.S` | `EVT/EXAM/SRC/Startup/startup_ch32v4x7.S` | 向量表顺序、复位序列与青稞私有 CSR 初值的比对基准 |
| `Link.ld` | `EVT/EXAM/SRC/Ld/Link.ld` | SDK 默认段布局，仅用于对照；本工程用 `Compiler/*.ld` |

这两个文件**不进入 EIDE 的虚拟目录树**，不会被编译或链接。实际启动文件是
`Compiler/startup_ch32v407.c`（C 向量表），实际链接脚本由 `Compiler/flash_map.ld.in` 生成。
