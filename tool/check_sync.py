#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Common/ 公共类库引用检查（只读校验，不参与构建）。

背景
----
2026-12-04 P0 公共库基建（裁决 4=B，git 历史（原 31 册，2026-12-06 删除））落地后，自研公共层
（Kernel/Platform/Device/Config/Service）从「三工程实体拷贝、哈希比对」的三副本模型
改为仓库根 `Common/` **单一来源**：三工程 `eide.yml` 经 `../Common` 相对路径
引用，工程内不再保留副本。三副本哈希比对随之退役。
Service 层为 2026-12-06 iap 归 L5 批次新增（svc::Net 与 svc::Iap 迁入）。

本脚本新职责（P0 验收）：
1. **公共库存在性**：`Common/{Kernel,Platform,Device,Config,Service}` 均存在且含源文件；
2. **引用接入**：三个工程的 `eide.yml` 均引用 `../Common`（任一工程未接入即漂移）；
3. **引用有效性**：`eide.yml` 中每个 `../Common` 路径（virtualFolder 文件登记 +
   incList 目录）必须对应 Common 下的真实文件/目录；
4. **引用一致性（防漏登记）**：Common 的每个编译单元（.c/.cpp/.S）必须被其
   「期望工程集」登记（App=全量、Recovery=Kernel/Platform/Service 全量 +
   Device/Common/Network、Boot=Kernel 精确集）；头文件覆盖经各工程 incList
   的期望目录清单校验；
5. **残留副本检查**：工程内不得残留已迁 Common 的层目录。过渡例外登记：
   Boot 的 `Platform`（自包含翻译版 pl_*，M5' 退役）与 `Device`（空占位）。
6. **校验器（2026-12-06 批次）**：依赖方向（注释/字符串剥离后匹配）、
   目录-层映射（前缀即层）、角色层隔离、App 本地文件登记完整性、
   excludeList 配置陷阱；存量违规走白名单（与技术债表联动），只拦新增。

范围说明：`ThirdParty/Compiler/Core` 仍为三工程实体拷贝（vendor 拷贝纪律与
工程特有文件），不在本脚本检查范围内。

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
COMMON_LAYERS = ("Kernel", "Platform", "Device", "Config", "Service")
COMPILE_UNIT_SUFFIXES = (".c", ".cpp", ".s", ".S")
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# App 独有的公共编译单元（不要求 Boot/Recovery 登记）：
# new_delete.cpp 只给 App 的 gcc 驱动链接补 operator delete 桩；Boot/Recovery
# 用 g++ 驱动自带 libsupc++，重复定义会冲突（2026-12-04）。
EXPECTED_SOURCE_ONLY_APP = frozenset({"Kernel/Src/new_delete.cpp",
    "Platform/Src/hal_dma.cpp",  # M9-b：通用 DMA 首期消费者仅 App（hal::Adc）
    "Platform/Src/hal_adc.cpp",  # M9-b：ADC 扫描仅 App 使用面（docs/②架构契约/①架构与总规划.md §3.3）
    "Platform/Src/hal_dac.cpp",  # 2026-12-06：DAC 芯片访问上收 L3（仅 App 使用面）
    "Platform/Src/hal_pwm.cpp",  # 2026-12-06：TIM2 PWM 芯片访问上收 L3（仅 App 使用面）
    "Platform/Src/hal_spi.cpp",  # 2026-12-06：SPI 芯片访问上收 L3（仅 App 使用面）
    "Platform/Src/usart_ch32v4x_impl.cpp",  # M9-b：ChipBackend 首件 impl（仅 App 使用面）
    "Platform/Src/hal_hse_monitor.cpp",  # M9-b：HSE 停振观测（仅 App 消费面）
})

# 每工程应引用的 Common 编译单元子树（相对 Common/ 的前缀；全量登记校验）。
# Config 只有头文件（经 incList 覆盖），无编译单元。
# Service 为 L5（svc::Net/svc::Iap），App/Recovery 全量、Boot 不编入（无网口）。
EXPECTED_SOURCE_PREFIXES = {
    "App": ("Kernel/", "Platform/", "Device/", "Service/"),
    "Recovery": ("Kernel/", "Platform/", "Device/Common/Network/", "Service/"),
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
        "../Common/Service/Inc",
        "../Common/Service/Iap/Inc",
        "../Common/Device/Common/Network/Inc",
        "../Common/Device/Common/DipSwitch/Inc",
        "../Common/Device/Common/TestKey/Inc",
    ),
    "Recovery": (
        "../Common/Config",
        "../Common/Kernel/Inc",
        "../Common/Platform/Inc",
        "../Common/Service/Inc",
        "../Common/Service/Iap/Inc",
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

# 过渡例外：Boot 的 Platform/Device 目录已空（M12-c 起 pl_sys 特化并入
# Common 的 hal::ClockTree），作为历史目录占位保留（incList 的 Platform/Inc、
# Device/Inc 仍在）。其余 pl_* 翻译副本已于 M7（2026-12-04）删除。
TRANSITIONAL_EXCEPTIONS = {
    "Bootloader": frozenset({"Platform", "Device"}),
}

# =====================================================================
# 校验器（2026-12-06 批次，契约 §0.10/§5.7、规范 §12 #7 五命令承载）
# 职责：依赖方向、目录-层映射（前缀即层）、App 本地文件登记完整性、
# excludeList 只对扫描件生效的配置陷阱审计。存量违规走白名单（与技术债表
# 联动，只拦新增），白名单条目注释注明债项。
# =====================================================================

# 目录-层映射（前缀即层）：Common 各层目录内的文件名必须匹配对应前缀；
# 显式白名单为有文档依据的例外（如 hal 命名空间但不同前缀名）。
LAYER_PREFIX = {
    "Platform": ("hal_", "iusart", "startup_base", "usart_ch32v4x_impl"),
    "Device": ("dev_", "channel_bank", "record_store", "eth_interface", "eth_"),
    "Service": ("svc_",),
}
LAYER_PREFIX_BASE = {
    "Platform": "Common/Platform",
    "Device": "Common/Device",
    "Service": "Common/Service",
}

# 依赖方向规则：(scope 目录, 禁止 include 前缀集合, 存量白名单相对路径)
# 依据：契约 §5.7 目录 include 白名单（L3 禁含 L4/L5/L6；L4 禁含 L5/L6；
# L5 禁含 L6；Kernel 仅标准头）。白名单 = pre-existing 违规，与技术债表联动。
DEPENDENCY_RULES = [
    ("Common/Platform", ("dev_", "svc_", "ao_"), frozenset()),
    ("Common/Device", ("svc_", "ao_"), frozenset()),
    ("Common/Kernel", ("dev_", "svc_", "ao_", "hal_"), frozenset(
        {"Common/Kernel/Src/crc_utils.cpp"})),  # 技术债：Kernel 断言依赖（PL_ASSERT 前置条件，修复批次待排）
    ("Common/Service", ("ao_",), frozenset()),
    ("Common/Service", ("svc_net.hpp",), frozenset(
        {"Common/Service/Src/svc_net.cpp",        # 自包含（含自身公开头）
         "Common/Service/Iap/Src/svc_iap_udp.cpp"})),  # L5 同层白名单边：svc::Iap → svc::Net
    ("Common/Device", ("ch32",), frozenset()),  # B.1：Device 不 include ch32*（白名单已清空 2026-12-06）
]

# 角色层不得依赖另两个子工程（①§3.1 分层表）。
# 按另两子工程角色层头文件的实际文件名精确匹配（前缀匹配会误伤
# Common/Config 的 boot_record.h 等共享记录头）。
ROLE_HEADERS = {
    "App": ("boot.h", "rec_iap.h", "rec_main_loop.h"),
    "Bootloader": ("rec_iap.h", "rec_main_loop.h"),
    "Recovery": ("boot.h",),
}
# App 头（Boot/Recovery 不得包含；Common 无 app_ 前缀头，前缀匹配安全）
APP_ROLE_PREFIXES = ("app_", "ao_", "eth_bridge")


def strip_c_comments(text):
    """剥除 C/C++ 注释（//、/* */）。

    字符串/字符字面量原样保留（include 目标依赖它们），仅跟踪引号状态
    避免字面量内的注释标记被误判。返回注释已替换为空白的文本，行号不变。
    """
    out = []
    i, n = 0, len(text)
    in_block = False
    while i < n:
        if in_block:
            if text.startswith("*/", i):
                out.append("  ")
                i += 2
                in_block = False
            else:
                out.append(" " if text[i] != "\n" else "\n")
                i += 1
        else:
            if text.startswith("//", i):
                while i < n and text[i] != "\n":
                    out.append(" ")
                    i += 1
            elif text.startswith("/*", i):
                out.append("  ")
                i += 2
                in_block = True
            elif text[i] in ('"', "'"):
                quote = text[i]
                out.append(text[i])
                i += 1
                while i < n:
                    if text[i] == "\\":
                        out.append(text[i:i + 2])
                        i += 2
                        continue
                    out.append(text[i])
                    if text[i] == quote:
                        i += 1
                        break
                    i += 1
            else:
                out.append(text[i])
                i += 1
    return "".join(out)


def collect_lint_problems():
    """依赖方向 + 目录-层映射 + 登记完整性 + 配置陷阱审计。

    返回 (problems, lint_info)；problems 元素为 (类别, 描述)。
    """
    problems = []

    def walk_files(root, suffixes):
        for dirpath, _dirnames, filenames in os.walk(root):
            for name in filenames:
                if name.endswith(suffixes):
                    yield os.path.join(dirpath, name)

    def rel(path):
        return norm(os.path.relpath(path, REPO_ROOT))

    # ---- 1. 目录-层映射（前缀即层） ----
    for layer, prefixes in LAYER_PREFIX.items():
        base = os.path.join(REPO_ROOT, LAYER_PREFIX_BASE[layer])
        if not os.path.isdir(base):
            continue
        for path in walk_files(base, (".h", ".hpp", ".c", ".cpp")):
            name = os.path.basename(path)
            if not any(name.startswith(p) for p in prefixes):
                problems.append(("目录-层映射", "%s 文件名不符合层前缀（%s）" % (rel(path), "/".join(prefixes))))

    # ---- 2. 依赖方向 ----
    for scope, forbidden, whitelist in DEPENDENCY_RULES:
        scope_dir = os.path.join(REPO_ROOT, scope)
        if not os.path.isdir(scope_dir):
            continue
        for path in walk_files(scope_dir, (".h", ".hpp", ".c", ".cpp")):
            r = rel(path)
            if r in whitelist:
                continue
            try:
                with open(path, "r", encoding="utf-8", errors="replace") as f:
                    code = strip_c_comments(f.read())
            except OSError:
                continue
            for lineno, line in enumerate(code.splitlines(), 1):
                m = re.match(r"\s*#\s*include\s*[<\"]([^>\"]+)[>\"]", line)
                if m and m.group(1).startswith(forbidden):
                    problems.append(("依赖方向", "%s:%d 包含 %s（%s 禁含）" % (r, lineno, m.group(1), scope)))

    # ---- 3. 角色层隔离 ----
    for proj in PROJECTS:
        forbidden = ROLE_HEADERS.get(proj, ())
        proj_root = os.path.join(REPO_ROOT, proj)
        for path in walk_files(proj_root, (".h", ".hpp", ".c", ".cpp")):
            if ".eide" in rel(path) or os.sep + "build" + os.sep in path:
                continue
            try:
                with open(path, "r", encoding="utf-8", errors="replace") as f:
                    code = strip_c_comments(f.read())
            except OSError:
                continue
            for line in code.splitlines():
                m = re.match(r"\s*#\s*include\s*[<\"]([^>\"]+)[>\"]", line)
                if not m:
                    continue
                inc = m.group(1)
                if inc in forbidden or (proj != "App" and inc.startswith(APP_ROLE_PREFIXES)):
                    problems.append(("角色层隔离", "%s 包含另子工程头：%s" % (rel(path), inc)))

    # ---- 4. App 本地文件登记完整性（磁盘 vs eide.yml，双向） ----
    for proj in PROJECTS:
        eide = os.path.join(REPO_ROOT, proj, ".eide", "eide.yml")
        parsed = parse_eide(eide)
        if parsed is None:
            continue
        files, inc_dirs = parsed
        proj_root = os.path.join(REPO_ROOT, proj)
        # 4a. virtualFolder 登记的文件必须存在
        for p in files:
            full = os.path.join(proj_root, norm(p).replace("/", os.sep))
            if not os.path.exists(full):
                problems.append(("登记完整性", "%s 登记的文件不存在：%s" % (proj, p)))
        # 4b. srcDirs 扫描区必须存在
        with open(eide, "r", encoding="utf-8") as f:
            raw = f.read()
        for m in re.finditer(r"^srcDirs:.*?^virtualFolder:", raw, re.M | re.S):
            for d in re.findall(r"-\s+(\S+)\s*$", m.group(0), re.M):
                if not os.path.isdir(os.path.join(proj_root, d.replace("/", os.sep))):
                    problems.append(("登记完整性", "%s 的 srcDirs 目录不存在：%s" % (proj, d)))
        # 4c. excludeList 配置陷阱：条目同时被 virtualFolder 登记 = 排除不生效
        for m in re.finditer(r"^excludeList:.*?(?=\n\s+\w[\w-]*:|\n\S)", raw, re.M | re.S):
            for e in re.findall(r"-\s+(\S+)\s*$", m.group(0), re.M):
                en = norm(e)
                for p in files:
                    if norm(p) == en or norm(p).startswith(en.rstrip("/") + "/"):
                        problems.append(("配置陷阱", "%s 的 excludeList 条目 %s 与 virtualFolder 登记重叠（排除不生效）" % (proj, e)))
                        break

    return problems


def run_lint():
    """校验器入口：返回问题列表；零问题 = 通过。"""
    return collect_lint_problems()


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

    # 6. 校验器（依赖方向/目录-层映射/登记完整性/配置陷阱；2026-12-06 批次）
    problems.extend(collect_lint_problems())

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
    print("公共库: Common/%s（裁决 4=B，单一来源）" % "/".join(COMMON_LAYERS))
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
