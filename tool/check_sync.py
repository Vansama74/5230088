#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""三子工程公共层同步检查（只读比对，不参与构建）。

背景
----
5230088 拆成 App / Bootloader / Recovery 三个自包含子工程后，七个公共层
（Compiler、Config、Core、Kernel、Platform、Device、ThirdParty）在三个工程里
各存一份**实体拷贝**，互不引用。这样任一分区都能单独打开、调试、构建，代价是
同一处修改需要人工同步三份。

本脚本用 SHA-256 比对这三个副本，列出漂移项：哪个文件、哪几个工程不一致、
是否缺失。它只读文件、不写任何东西，也**不是**构建入口。

设计性缺位（白名单，不算漂移）
------------------------------
两处设计性缺位不算漂移（2026-11-03 第二阶段网口同步起生效）：

1. **Bootloader 不编入网口栈**（docs/05 §6.1：Bootloader 不初始化 ETH/LwIP，日志
   只走 USART1），下列网口文件**只存在于 App 与 Recovery**：

   - Platform 层：pl_eth.h/c、pl_eth_phy.c、pl_eth_internal.h、pl_net.h/c、
     pl_net_adapt.c、pl_net_internal.h
   - Device 层：dev_eth.h/c
   - ThirdParty 层：LwIP/ 整个目录

2. **App 独有第三方组件**（docs/01 §7 QK 内核阶段起生效）：QP/C++（含自研
   `ports/riscv-wch/qk` 端口）只引入 App，Bootloader/Recovery 保持裸机
   （docs/01 §7），其缺失属预期。

3. **App 独有临时测试链接脚本** `Compiler/app_test.ld`（docs/04 §5.5 特例：App
   独立测试版，不参与正式构建、不受同步约束），Bootloader/Recovery 缺失属预期。

4. **App 独有 LED 封装** `Device/Common/Led/Inc|Src/dev_led.{h,c}`（docs/02 §3.2
   落地，2026-11-05）：`dev_led` 封装本轮只落 App（boot/recovery 维持裸机主循环
   直驱，待用户裁决共源收口），Bootloader/Recovery 缺失属预期。

5. **Bootloader B 类内容差异**（docs/11 §2.3，2026-12-03 M5 最小 C++ 化）：
   Boot 的 Platform/Kernel 为自包含 .cpp 完整实现（32KB 分区约束，不引入
   hal 模板层），其内容与 App/Recovery 的 hal 垫片形态永久不同——比对时忽略
   Boot 哈希，但 App ↔ Recovery 之间仍逐字节比对。

App 与 Recovery 之间仍逐字节比对（两者必须一致）；其余漂移按 docs/04 §5.6 的
A/B 类规则由人工裁定。

用法
----
    python3 tool/check_sync.py                 # 七层全量比对
    python3 tool/check_sync.py --layer Config  # 只比对某一层
    python3 tool/check_sync.py --diff          # 漂移的文本文件附 unified diff
    python3 tool/check_sync.py --json          # 机器可读输出

退出码
------
    0  三层完全一致（设计性缺位不计入漂移）
    1  存在漂移（含缺文件）
    2  参数或目录错误

注意：本脚本判断的是"文件内容是否一致"。三个工程的角色层
（App/Application、Bootloader/Bootloader、Recovery/Recovery）本就应当不同，
不在比对范围内。
"""

import argparse
import hashlib
import json
import os
import sys

PROJECTS = ("App", "Bootloader", "Recovery")
LAYERS = ("Compiler", "Config", "Core", "Kernel", "Platform", "Device", "ThirdParty")
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# 设计性缺位白名单：Bootloader 不编入网口栈（docs/05 §6.1），其缺失不算漂移。
# 只有 Bootloader 是豁免对象；App 与 Recovery 之间仍必须逐字节一致。
EXPECTED_ABSENT_FILES = {
    "Platform": frozenset({
        "Inc/pl_eth.h", "Src/pl_eth.cpp", "Src/pl_eth_phy.cpp", "Src/pl_eth_internal.h",
        "Inc/pl_net.h", "Src/pl_net.cpp",
        "Src/pl_net_adapt.cpp", "Src/pl_net_internal.h",
        # hal 类（App/Recovery 的 C++ 封装层；Boot 最小 C++ 化不引入，docs/11 §2.3）
        "Inc/hal_clock.hpp", "Inc/hal_gpio.hpp", "Inc/hal_irq.hpp", "Inc/hal_tick.hpp",
        "Inc/hal_usart.hpp",
        "Src/hal_clock.cpp", "Src/hal_gpio.cpp", "Src/hal_irq.cpp", "Src/hal_tick.cpp",
        "Src/hal_usart.cpp",
    }),
    "Device": frozenset({"Common/Network/Inc/dev_eth.h", "Common/Network/Src/dev_eth.cpp"}),
}
EXPECTED_ABSENT_PREFIXES = {
    "ThirdParty": ("LwIP/",),
}
# App 独有的第三方组件前缀（docs/01 §7 QK 内核阶段起生效）：QP/C++（含自研
# riscv-wch/qk 端口）只引入 App（boot/recovery 保持裸机、不编入），其缺失属预期。
EXPECTED_ABSENT_ONLY_APP_PREFIXES = {
    "ThirdParty": ("QP/",),
}
# App 独有的临时测试链接脚本（docs/04 §5.5 特例：不参与正式构建、不受同步约束），
# Bootloader/Recovery 缺失属预期。App 独有 LED 封装（docs/02 §3.2，2026-11-05
# 落地）：dev_led 本轮只落 App，boot/recovery 维持裸机直驱，缺失属预期。
EXPECTED_ABSENT_ONLY_APP = {
    "Compiler": frozenset({"app_test.ld"}),
    "Device": frozenset({
        "Common/Led/Inc/dev_led.h", "Common/Led/Src/dev_led.cpp",
        "Common/DipSwitch/Inc/dev_dipswitch.h", "Common/DipSwitch/Src/dev_dipswitch.cpp",
        "Common/TestKey/Inc/dev_testkey.h", "Common/TestKey/Src/dev_testkey.cpp",
    }),
    # App 为 TCP/UDP 链路测试编入的 LwIP 源（Recovery ICMP-only，docs/04 §5.3 有意差异）
    "ThirdParty": frozenset({
        "LwIP/core/tcp.c", "LwIP/core/tcp_in.c", "LwIP/core/tcp_out.c", "LwIP/core/udp.c",
    }),
}
# Bootloader B 类内容差异豁免（docs/11 §2.3，2026-12-03 M5 最小 C++ 化）：
# Boot 的 Platform/Kernel 为自包含 .cpp 完整实现（32KB 分区约束，不引入 hal
# 模板层），与 App/Recovery 的 hal 垫片形态永久不同；比对时忽略 Boot 的哈希，
# 但 App ↔ Recovery 之间仍逐字节比对。
EXPECTED_DIFF_BOOT = {
    "Platform": frozenset({
        "Inc/pl_assert.h","Inc/pl_crc.h","Inc/pl_flash.h","Inc/pl_gpio.h",
        "Inc/pl_irq.h","Inc/pl_iwdg.h","Inc/pl_log.h","Inc/pl_rtt.h",
        "Inc/pl_sys.h","Inc/pl_tick.h","Inc/pl_uart.h",
        "Src/pl_assert.cpp","Src/pl_crc.cpp","Src/pl_flash.cpp","Src/pl_gpio.cpp",
        "Src/pl_irq.cpp","Src/pl_iwdg.cpp","Src/pl_log.cpp","Src/pl_rtt.cpp",
        "Src/pl_sys.cpp","Src/pl_tick.cpp","Src/pl_uart.cpp",
    }),
    "Kernel": frozenset({
        "Inc/initcall.h","Inc/crc_utils.h","Src/initcall.cpp","Src/crc_utils.cpp",
    }),
}
# App ↔ Recovery 允许内容差异（docs/04 §5.3 有意差异：App 编入 TCP/UDP 测试模块）
EXPECTED_DIFF_APP_RECOVERY = {
    "ThirdParty": frozenset({"LwIP/lwipopts.h", "LwIP/README.md"}),
}

def is_expected_diff_boot(layer, rel):
    """Bootloader 允许内容差异（docs/11 §2.3）：App 与 Recovery 仍须一致。"""
    return rel.replace("\\", "/") in EXPECTED_DIFF_BOOT.get(layer, frozenset())

def is_expected_diff_app_recovery(layer, rel):
    """App↔Recovery 允许内容差异（LwIP TCP/UDP 开关等既有设计）。"""
    return rel.replace("\\", "/") in EXPECTED_DIFF_APP_RECOVERY.get(layer, frozenset())


def is_expected_absent(layer, rel, project):
    """project 对 (layer, rel) 的缺失是否属于设计性缺位（白名单）。"""
    rel_norm = rel.replace("\\", "/")
    if project == "Bootloader":
        if layer in EXPECTED_ABSENT_FILES and rel_norm in EXPECTED_ABSENT_FILES[layer]:
            return True
        prefixes = EXPECTED_ABSENT_PREFIXES.get(layer, ())
        if any(rel_norm.startswith(p) for p in prefixes):
            return True
    if project != "App":
        if (layer in EXPECTED_ABSENT_ONLY_APP and
                rel_norm in EXPECTED_ABSENT_ONLY_APP[layer]):
            return True
        prefixes = EXPECTED_ABSENT_ONLY_APP_PREFIXES.get(layer, ())
        if any(rel_norm.startswith(p) for p in prefixes):
            return True
    return False


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def scan_layer(layer):
    """返回 {相对路径: {工程名: 哈希}}，缺失的工程不出现在内层字典里。"""
    table = {}
    for proj in PROJECTS:
        base = os.path.join(REPO_ROOT, proj, layer)
        if not os.path.isdir(base):
            continue
        for dirpath, _dirnames, filenames in os.walk(base):
            for name in filenames:
                full = os.path.join(dirpath, name)
                rel = os.path.relpath(full, base)
                table.setdefault(rel, {})[proj] = sha256_of(full)
    return table


def unified_diff(rel, layer, hash_map):
    import difflib
    texts = {}
    for proj in PROJECTS:
        if proj not in hash_map:
            continue
        path = os.path.join(REPO_ROOT, proj, layer, rel)
        try:
            with open(path, "r", encoding="utf-8") as f:
                texts[proj] = f.readlines()
        except (UnicodeDecodeError, OSError):
            return ["    （二进制或无法解码，跳过 diff）"]
    ref = next(iter(texts))
    out = []
    for proj in PROJECTS:
        if (proj == ref) or (proj not in texts):
            continue
        out.extend(difflib.unified_diff(
            texts[ref], texts[proj],
            fromfile="%s/%s/%s" % (ref, layer, rel),
            tofile="%s/%s/%s" % (proj, layer, rel),
            n=3))
    return ["    " + ln.rstrip("\n") for ln in out] or ["    （文本相同，仅换行/编码差异）"]


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="比对三个子工程中七个公共层的文件哈希，列出漂移项。",
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--layer", choices=LAYERS, action="append",
                    help="只比对指定层，可重复")
    ap.add_argument("--diff", action="store_true", help="对漂移的文本文件输出 unified diff")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    args = ap.parse_args(argv)

    missing_proj = [p for p in PROJECTS
                    if not os.path.isdir(os.path.join(REPO_ROOT, p))]
    if missing_proj:
        sys.stderr.write("错误：缺少子工程目录：%s（仓库根=%s）\n"
                         % (", ".join(missing_proj), REPO_ROOT))
        return 2

    layers = args.layer or list(LAYERS)
    report = {}
    drift_total = 0
    exempt_total = 0

    for layer in layers:
        table = scan_layer(layer)
        drift = []
        exempt = []
        for rel in sorted(table):
            owners = table[rel]
            hashes = set(owners.values())
            missing = [p for p in PROJECTS if p not in owners]
            real_missing = [p for p in missing
                            if not is_expected_absent(layer, rel, p)]
            if len(real_missing) == 0 and len(hashes) == 1:
                if missing:
                    exempt.append(rel)      # 仅设计性缺位，内容一致
                continue
            if is_expected_diff_boot(layer, rel) and (owners.get("App") == owners.get("Recovery")):
                exempt.append(rel)          # Boot 内容差异属 B 类豁免（App↔Recovery 仍一致）
                continue
            if (is_expected_diff_app_recovery(layer, rel) and
                    (owners.get("App") is not None) and (owners.get("Recovery") is not None) and
                    (owners.get("Bootloader") is None)):
                exempt.append(rel)          # App↔Recovery 设计差异（LwIP 开关），Boot 无此文件
                continue
            drift.append({
                "file": rel,
                "present": {p: (p in owners) for p in PROJECTS},
                "sha256": {p: owners.get(p, "")[:12] for p in PROJECTS},
                "hashes": owners,
            })
        drift_total += len(drift)
        exempt_total += len(exempt)
        report[layer] = {
            "files": len(table),
            "drift": len(drift),
            "exempt": len(exempt),
            "items": drift,
        }

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
        return 1 if drift_total else 0

    print("仓库根: %s" % REPO_ROOT)
    print("比对层: %s" % " ".join(layers))
    print("")
    for layer in layers:
        info = report[layer]
        status = "一致" if info["drift"] == 0 else "漂移 %d 项" % info["drift"]
        print("[%-10s] 文件 %2d 个 → %s%s" %
              (layer, info["files"], status,
               ("（设计性缺位豁免 %d 项）" % info["exempt"]) if info["exempt"] else ""))
        for item in info["items"]:
            marks = []
            for p in PROJECTS:
                marks.append("%s=%s" % (p, item["sha256"][p] or "缺失"))
            print("    ✗ %s  (%s)" % (item["file"], ", ".join(marks)))
            if args.diff:
                for line in unified_diff(item["file"], layer, item["hashes"]):
                    print(line)
    print("")
    if drift_total:
        print("结论：存在 %d 个漂移文件。三份副本已独立演进，"
              "确认哪一份是基线后手工同步（本脚本不写文件）。" % drift_total)
        return 1
    if exempt_total:
        print("结论：公共层一致；%d 个网口文件按设计仅存在于 App/Recovery"
              "（Bootloader 不编入网口栈，docs/05 §6.1）。" % exempt_total)
        return 0
    print("结论：三个子工程的公共层逐字节一致。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
