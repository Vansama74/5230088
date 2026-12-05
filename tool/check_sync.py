#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Common/ 公共类库引用检查（只读校验，不参与构建）。

背景
----
2026-12-04 P0 公共库基建（docs/③工程历史/②OOP路线史.md 裁决 4=B）落地后，自研公共层
（Kernel/Platform/Device/Config）从「三工程实体拷贝、哈希比对」的三副本模型
改为仓库根 `Common/` **单一来源**：三工程 `eide.yml` 经 `../Common` 相对路径
引用，工程内不再保留副本。三副本哈希比对随之退役。

本脚本新职责（docs/③工程历史/②OOP路线史.md §1.3、P0 验收）：
1. **公共库存在性**：`Common/{Kernel,Platform,Device,Config}` 均存在且含源文件；
2. **引用接入**：三个工程的 `eide.yml` 均引用 `../Common`（任一工程未接入即漂移）；
3. **引用有效性**：`eide.yml` 中每个 `../Common` 路径（virtualFolder 文件登记 +
   incList 目录）必须对应 Common 下的真实文件/目录；
4. **引用一致性（防漏登记）**：Common 的每个编译单元（.c/.cpp/.S）必须被其
   「期望工程集」登记（App=全量、Recovery=除 Led/DipSwitch/TestKey、
   Boot=Kernel）；头文件覆盖经各工程 incList 的期望目录清单校验；
5. **残留副本检查**：工程内不得残留已迁 Common 的层目录。过渡例外登记：
   Boot 的 `Platform`（自包含翻译版 pl_*，M5' 退役）与 `Device`（空占位）。

范围说明：`ThirdParty/Compiler/Core` 仍为三工程实体拷贝（vendor 拷贝纪律与
工程特有文件，docs/③工程历史/②OOP路线史.md §1.3），不在本脚本检查范围内。

用法
----
    python3 tool/check_sync.py                  # 全量检查
    python3 tool/check_sync.py --layer Config   # 只查 Common 某一层
    python3 tool/check_sync.py --json           # 机器可读输出

退出码
------
    0  检查全部通过
    1  存在漂移（引用缺失/引用无效/漏登记/残留副本）
    2  参数或目录错误

注意：本脚本只读文件、不写任何东西，也不是构建入口。
"""

import argparse
import json
import os
import re
import sys

PROJECTS = ("App", "Bootloader", "Recovery")
COMMON = "Common"
COMMON_LAYERS = ("Kernel", "Platform", "Device", "Config")
COMPILE_UNIT_SUFFIXES = (".c", ".cpp", ".s", ".S")
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# App 独有的公共编译单元（不要求 Boot/Recovery 登记）：
# new_delete.cpp 只给 App 的 gcc 驱动链接补 operator delete 桩；Boot/Recovery
# 用 g++ 驱动自带 libsupc++，重复定义会冲突（2026-12-04）。
EXPECTED_SOURCE_ONLY_APP = frozenset({"Kernel/Src/new_delete.cpp",
    "Platform/Src/hal_dma.cpp",  # M9-b：通用 DMA 首期消费者仅 App（hal::Adc）
    "Platform/Src/hal_adc.cpp",  # M9-b：ADC 扫描仅 App 使用面（docs/②架构契约/①架构与总规划.md §3.3）
    "Platform/Src/usart_ch32v4x_impl.cpp",  # M9-b：ChipBackend 首件 impl（仅 App 使用面）
    "Platform/Src/hal_hse_monitor.cpp",  # M9-b：HSE 停振观测（仅 App 消费面）
})

# 每工程应引用的 Common 编译单元子树（相对 Common/ 的前缀；全量登记校验）。
# Config 只有头文件（经 incList 覆盖），无编译单元。
EXPECTED_SOURCE_PREFIXES = {
    "App": ("Kernel/", "Platform/", "Device/"),
    "Recovery": ("Kernel/", "Platform/", "Device/Common/Network/"),
    "Bootloader": ("Kernel/",),
}

# Boot 的 Common 精确引用集（M7，2026-12-04：自研 Platform 副本删除，改链
# Common 类与垫片；Boot 只用 Platform 的一部分 + BootMeta/Param。
# M8-a/b（2026-12-04）新增 hal_crc.cpp（CRC 自检）/hal_fault.cpp（Fault 现场）。
EXPECTED_SOURCE_FILES = {
    "Bootloader": frozenset({
        "Platform/Src/hal_flash.cpp",
        "Platform/Src/hal_iwdg.cpp",
        "Platform/Src/hal_log.cpp",
        "Platform/Src/hal_assert.cpp",
        "Platform/Src/hal_crc.cpp",
        "Platform/Src/hal_fault.cpp",
        "Platform/Src/hal_led_blinker.cpp",
        "Platform/Src/startup_base.cpp",
        "Platform/Src/hal_tick.cpp",
        "Platform/Src/hal_clock.cpp",
        "Platform/Src/hal_clock_tree.cpp",
        "Platform/Src/hal_clock_tree_impl.cpp",
        "Platform/Src/hal_hse_monitor.cpp",
        "Platform/Src/hal_irq.cpp",
        "Platform/Src/hal_gpio.cpp",
        "Platform/Src/hal_usart.cpp",
        "Platform/Src/hal_rtc.cpp",
        "Device/Common/BootMeta/Src/dev_bootmeta.cpp",
        "Device/Common/Param/Src/dev_param.cpp",
    }),
}

# 每工程 incList 应包含的 Common 头文件目录（相对工程根，`/` 分隔）。
EXPECTED_INC_DIRS = {
    "App": (
        "../Common/Config",
        "../Common/Kernel/Inc",
        "../Common/Platform/Inc",
        "../Common/Device/Common/Network/Inc",
        "../Common/Device/Common/DipSwitch/Inc",
        "../Common/Device/Common/TestKey/Inc",
    ),
    "Recovery": (
        "../Common/Config",
        "../Common/Kernel/Inc",
        "../Common/Platform/Inc",
        "../Common/Device/Common/Network/Inc",
    ),
    "Bootloader": (
        "../Common/Config",
        "../Common/Kernel/Inc",
        "../Common/Platform/Inc",
        "../Common/Device/Common/BootMeta/Inc",
        "../Common/Device/Common/Param/Inc",
    ),
}

# 过渡例外（M7 后仅剩 Boot 的 pl_sys 特化，docs/③工程历史/②OOP路线史.md §4）：
# Boot 的 Platform 目录仅保留 pl_sys.cpp（HSI-only 特化，与 Common 版行为
# 不同，正式登记为设计差异）；Device 为空占位目录（incList 的 Device/Inc
# 保留）。其余 pl_* 翻译副本已于 M7（2026-12-04）删除。
TRANSITIONAL_EXCEPTIONS = {
    "Bootloader": frozenset({"Platform", "Device"}),
}


def norm(rel):
    """统一为 / 分隔的相对路径。"""
    return rel.replace("\\", "/")


def force_utf8_stdout():
    """Windows 控制台默认 GBK，中文输出重配为 UTF-8。"""
    try:
        if sys.stdout.encoding and sys.stdout.encoding.lower().replace("-", "") not in ("utf8", "utf_8"):
            sys.stdout.reconfigure(encoding="utf-8")
    except Exception:
        pass


def parse_eide(path):
    """轻量解析 eide.yml（不依赖 PyYAML）。

    返回 (files, inc_dirs)：
    - files：virtualFolder 里 `- path: X` 登记的文件路径（按出现顺序）；
    - inc_dirs：各 target `incList:` 块里的目录项（可能重复，调用方去重）。
    """
    files, inc_dirs = [], []
    in_inc, inc_indent = False, None
    try:
        with open(path, "r", encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError as e:
        sys.stderr.write("错误：无法读取 %s：%s\n" % (path, e))
        return None
    for ln in lines:
        stripped = ln.strip()
        indent = len(ln) - len(ln.lstrip())
        if in_inc:
            m = re.match(r"^-\s+(\S+)\s*$", stripped)
            if m:
                inc_dirs.append(m.group(1))
                continue
            if stripped and indent <= inc_indent and not stripped.startswith("-"):
                in_inc = False
        if not stripped:
            continue
        m = re.match(r"^incList:\s*$", stripped)
        if m and not in_inc:
            in_inc, inc_indent = True, indent
            continue
        m = re.match(r"^-\s+path:\s*(\S+)\s*$", stripped)
        if m:
            files.append(m.group(1))
    return files, inc_dirs


def common_rel_of(path, proj_root):
    """把 eide.yml 里的 `../Common/...` 路径换成 Common 相对路径；非 Common 路径返回 None。"""
    p = norm(path)
    if p.startswith("../Common/"):
        return p[len("../Common/"):]
    return None


def scan_common(layers):
    """返回 {Common 相对路径: 文件类型}，类型 ∈ {src, hdr}。"""
    table = {}
    for layer in layers:
        base = os.path.join(REPO_ROOT, COMMON, layer)
        if not os.path.isdir(base):
            continue
        for dirpath, _dirnames, filenames in os.walk(base):
            for name in filenames:
                full = os.path.join(dirpath, name)
                rel = norm(os.path.relpath(full, os.path.join(REPO_ROOT, COMMON)))
                if name.endswith(COMPILE_UNIT_SUFFIXES):
                    table[rel] = "src"
                elif name.endswith((".h", ".hpp")):
                    table[rel] = "hdr"
                else:
                    table[rel] = "other"
    return table


def collect_problems(layers):
    """跑全部检查，返回 (problems, info)。

    layers：限定的 Common 层（过滤口径：存在性/编译单元/incList/残留均只看这些层）。
    problems：漂移项列表 [(类别, 描述)]；
    info：各工程汇总（引用数、登记数、过渡例外等），供输出与 --json。
    """
    problems = []
    info = {}

    # 1. 公共库存在性
    for layer in layers:
        base = os.path.join(REPO_ROOT, COMMON, layer)
        if not os.path.isdir(base):
            problems.append(("公共库缺失", "Common/%s 目录不存在" % layer))
            continue
        if not any(f for f in os.listdir(base)):
            problems.append(("公共库缺失", "Common/%s 为空" % layer))

    common_table = scan_common(layers)

    def layer_of(path):
        """../Common/ 或 Common/ 相对路径所属的层名。"""
        p = norm(path)
        if p.startswith("../Common/"):
            return p[len("../Common/"):].split("/")[0]
        return p.split("/")[0]

    for proj in PROJECTS:
        proj_root = os.path.join(REPO_ROOT, proj)
        eide = os.path.join(proj_root, ".eide", "eide.yml")
        parsed = parse_eide(eide)
        if parsed is None:
            problems.append(("引用缺失", "%s 的 eide.yml 无法解析" % proj))
            info[proj] = {"files": 0, "inc_dirs": 0, "registered": 0,
                          "expected_src": 0, "expected_inc": 0, "transitional": []}
            continue
        files, inc_dirs = parsed
        inc_dirs = list(dict.fromkeys(inc_dirs))  # 去重保序
        info[proj] = {
            "common_files": sum(1 for p in files
                                if common_rel_of(p, proj_root) is not None
                                and layer_of(common_rel_of(p, proj_root)) in layers),
            "common_inc_dirs": [d for d in inc_dirs
                                if d.startswith("../Common/") and layer_of(d) in layers],
            "transitional": sorted(TRANSITIONAL_EXCEPTIONS.get(proj, frozenset())),
        }

        # 2. 引用接入
        if info[proj]["common_files"] == 0 and not info[proj]["common_inc_dirs"]:
            problems.append(("引用缺失", "%s 的 eide.yml 未引用 ../Common（未接入公共库）" % proj))

        # 3. 引用有效性
        for p in files:
            rel = common_rel_of(p, proj_root)
            if rel is None or layer_of(rel) not in layers:
                continue
            full = os.path.join(REPO_ROOT, COMMON, rel.replace("/", os.sep))
            if not os.path.exists(full):
                problems.append(("引用无效", "%s 引用不存在的文件：%s" % (proj, p)))
        for d in inc_dirs:
            if not d.startswith("../Common/") or layer_of(d) not in layers:
                continue
            full = os.path.join(proj_root, d.replace("/", os.sep))
            if not os.path.isdir(full):
                problems.append(("引用无效", "%s 的 incList 目录不存在：%s" % (proj, d)))

        # 4. 引用一致性：期望编译单元全量登记（防漏登记）
        expected_src = []
        for prefix in EXPECTED_SOURCE_PREFIXES.get(proj, ()):
            for rel, kind in common_table.items():
                if kind == "src" and rel.startswith(prefix):
                    if proj != "App" and rel in EXPECTED_SOURCE_ONLY_APP:
                        continue
                    expected_src.append(rel)
        for rel in EXPECTED_SOURCE_FILES.get(proj, ()):
            if rel not in expected_src:
                expected_src.append(rel)
        registered = set()
        for p in files:
            rel = common_rel_of(p, proj_root)
            if rel is not None:
                registered.add(rel)
        info[proj]["expected_src"] = len(expected_src)
        info[proj]["registered_src"] = len(expected_src and [r for r in expected_src if r in registered])
        missing = sorted(set(expected_src) - registered)
        if missing:
            problems.append(("漏登记", "%s 未登记 Common 编译单元：%s"
                             % (proj, ", ".join(missing))))

        # 4b. incList 期望目录覆盖（头文件覆盖口径）
        expected_inc = [d for d in EXPECTED_INC_DIRS.get(proj, ())
                        if layer_of(d) in layers]
        info[proj]["expected_inc"] = len(expected_inc)
        info[proj]["have_inc"] = len([d for d in expected_inc if d in inc_dirs])
        lack = [d for d in expected_inc if d not in inc_dirs]
        if lack:
            problems.append(("漏登记", "%s 的 incList 缺 Common 头文件目录：%s"
                             % (proj, ", ".join(lack))))

    # 5. 残留副本检查
    for proj in PROJECTS:
        residual = []
        for layer in layers:
            if layer in TRANSITIONAL_EXCEPTIONS.get(proj, frozenset()):
                continue
            base = os.path.join(REPO_ROOT, proj, layer)
            if os.path.isdir(base):
                residual.append(layer)
        info[proj]["residual"] = residual
        if residual:
            problems.append(("残留副本", "%s 工程内残留已迁 Common 的层：%s"
                             % (proj, ", ".join(residual))))

    return problems, info


def main(argv=None):
    force_utf8_stdout()
    ap = argparse.ArgumentParser(
        description="校验三工程对 Common/ 公共类库的引用一致性与残留副本。",
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--layer", choices=COMMON_LAYERS, action="append",
                    help="只检查 Common 的某一层，可重复")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    args = ap.parse_args(argv)

    if not os.path.isdir(os.path.join(REPO_ROOT, COMMON)):
        sys.stderr.write("错误：缺少 Common/ 公共库目录（仓库根=%s）\n" % REPO_ROOT)
        return 2

    problems, info = collect_problems(args.layer or list(COMMON_LAYERS))

    if args.json:
        print(json.dumps({"problems": problems, "projects": info},
                         ensure_ascii=False, indent=2))
        return 1 if problems else 0

    print("仓库根: %s" % REPO_ROOT)
    print("公共库: Common/%s（docs/③工程历史/②OOP路线史.md 裁决 4=B，单一来源）" % "/".join(COMMON_LAYERS))
    print("")
    for proj in PROJECTS:
        d = info[proj]
        if "residual" not in d:
            print("[%-10s] eide.yml 无法解析" % proj)
            continue
        parts = ["../Common 文件登记 %d" % d["common_files"],
                 "incList %d" % len(d["common_inc_dirs"]),
                 "编译单元 %d/%d" % (d["registered_src"], d["expected_src"]),
                 "头目录 %d/%d" % (d["have_inc"], d["expected_inc"])]
        tail = ""
        if d["transitional"]:
            tail = "；过渡例外：%s" % ", ".join(d["transitional"])
        if d["residual"]:
            tail += "；【残留】%s" % ", ".join(d["residual"])
        status = "一致" if not (d["residual"] or d["registered_src"] < d["expected_src"]
                                or d["have_inc"] < d["expected_inc"]) else "漂移"
        print("[%-10s] %s → %s%s" % (proj, "、".join(parts), status, tail))
    print("")
    if problems:
        for cat, msg in problems:
            print("    ✗ [%s] %s" % (cat, msg))
        print("")
        print("结论：发现 %d 项漂移。Common/ 为单一来源，工程不得另存副本；"
              "登记缺失或残留目录按上述类别修复（本脚本不写文件）。" % len(problems))
        return 1
    print("结论：三工程均引用 ../Common，登记完整、无残留副本（过渡例外已登记）。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
