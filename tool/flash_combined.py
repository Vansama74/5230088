#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""三固件合并烧录（WCH-LinkE 烧录纪律，2026-12-04 实测固化）。

背景
----
WCH-LinkE 的 openocd `program` 在 CH32V407 上会**整片擦除**再写当前镜像。
因此 boot/recovery/app 分三次 EIDE 烧录时，后一次会擦掉前一次——板上只剩
最后烧录的一个固件，boot 跳 0xC000 时执行到空白 Flash（空白字
0xE339E339），野跳后 IWDG 复位环。

纪律
----
1. 三固件一律用本脚本**合并成一张镜像一次烧录**（boot@0x0、recovery@0xC000、
   app@0x34000，空档填 0xE3 0x39 空白模式亦可，实际填 0xFF 由编程写入）；
2. 烧录后核可能停留在 halt（wlink 的 reset 不释放），**需断电重上电一次**；
3. 固件侧 Flash 空白值恒为 0xE339E339（CH32V407 RM 第 32 章），
   pl_flash 的 blank 校验已按此实现。

用法
----
    python3 tool/flash_combined.py [--openocd PATH] [--cfg PATH]
"""

import argparse
import os
import subprocess
import sys

BOOT_OFF = 0x0
REC_OFF = 0xC000
APP_OFF = 0x34000
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_OPENOCD = os.path.join(os.environ.get("USERPROFILE", ""),
                               ".eide", "tools", "wch-openocd", "OpenOCD", "bin", "openocd.exe")
DEFAULT_CFG = os.path.join(os.environ.get("USERPROFILE", ""),
                           ".eide", "tools", "wch-openocd", "OpenOCD", "bin", "wch-riscv.cfg")


def load(rel):
    path = os.path.join(REPO, "build", rel)
    with open(path, "rb") as f:
        return f.read()


def main(argv=None):
    ap = argparse.ArgumentParser(description="合并 boot/recovery/app 一次烧录")
    ap.add_argument("--openocd", default=DEFAULT_OPENOCD)
    ap.add_argument("--cfg", default=DEFAULT_CFG)
    ap.add_argument("--out", default=os.path.join(REPO, "build", "combined_flash.bin"))
    args = ap.parse_args(argv)

    boot = load("Bootloader/5230088_boot.bin")
    rec = load("Recovery/5230088_recovery.bin")
    app = load("App/5230088_app.bin")

    size = APP_OFF + len(app)
    img = bytearray(b"\xFF" * size)
    img[BOOT_OFF:BOOT_OFF + len(boot)] = boot
    img[REC_OFF:REC_OFF + len(rec)] = rec
    img[APP_OFF:APP_OFF + len(app)] = app
    with open(args.out, "wb") as f:
        f.write(img)

    print("合并镜像: %s" % args.out)
    print("  boot     @0x%05X  %6d B" % (BOOT_OFF, len(boot)))
    print("  recovery @0x%05X  %6d B" % (REC_OFF, len(rec)))
    print("  app      @0x%05X  %6d B" % (APP_OFF, len(app)))
    print("  合计 %d B" % size)

    cmd = [args.openocd, "-f", args.cfg, "-c", "two_wires", "-c", "adapter speed 1000",
           "-c", "init", "-c", "program {%s} 0x0 reset exit" % args.out.replace("\\", "/")]
    print("烧录中（整片擦除 + 编程）...")
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    tail = "\n".join((r.stdout + r.stderr).splitlines()[-6:])
    print(tail)
    if "Programming Finished" not in (r.stdout + r.stderr):
        print("烧录失败")
        return 1
    print("烧录完成。若板上仍无输出：断电重上电一次（wlink 的 reset 不释放 halt）。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
