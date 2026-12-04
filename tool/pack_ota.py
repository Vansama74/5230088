#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""5230088 .ota 升级包打包（上位机侧，docs/②架构契约/③Flash分区与Bootloader.md §10.2、docs/②架构契约/④远程升级协议.md §12.3）。

.ota 布局 = 32B 头 + 镜像（4 字节对齐，末尾 0xFF 补齐）+ 4B 尾 CRC。
尾 CRC = CRC32-MPEG2，覆盖「头 + 补齐后的镜像」，按 32 位 word MSB-first
喂数（docs/②架构契约/④远程升级协议.md §7.2）；仅用于上位机自检，不随 0x05 下发。
镜像 CRC（头内 image_crc32）同口径覆盖 image_size 字节。

用法：
    python3 tool/pack_ota.py --bin build/App/5230088_app.bin --version 0.1.1 \\
        [--stage 0] [--build 1] [--out build/5230088_app_0.1.1.ota]
"""

import argparse
import struct
import sys

HDR_MAGIC = b"OTA5"
HDR_VERSION = 1
HDR_SIZE = 32
PRODUCT_CODE = "5230088"
LAYOUT_VER = 1
IMAGE_MAX = 256 * 1024
POLY = 0x04C11DB7
INIT = 0xFFFFFFFF


def crc32_words_be(data: bytes) -> int:
    """CRC32-MPEG2：按 32 位 word 的 MSB-first 顺序逐字节喂数（docs/②架构契约/④远程升级协议.md §7.2）。"""
    crc = INIT
    n = len(data) // 4
    words = struct.unpack("<%dI" % n, data[: n * 4])
    for w in words:
        for shift in (24, 16, 8, 0):
            crc ^= ((w >> shift) & 0xFF) << 24
            for _ in range(8):
                if crc & 0x80000000:
                    crc = ((crc << 1) ^ POLY) & 0xFFFFFFFF
                else:
                    crc = (crc << 1) & 0xFFFFFFFF
    return crc


def parse_version(v: str):
    parts = v.split(".")
    if len(parts) != 3 or not all(p.isdigit() for p in parts):
        raise SystemExit("错误：版本必须是 MAJOR.MINOR.PATCH（数字）")
    maj, mn, pat = (int(p) for p in parts)
    if maj > 255 or mn > 255 or pat > 255:
        raise SystemExit("错误：版本段 0..255")
    return maj, mn, pat


def main(argv=None):
    ap = argparse.ArgumentParser(description="打包 5230088 .ota 升级包")
    ap.add_argument("--bin", required=True, help="App 镜像 bin 路径")
    ap.add_argument("--version", required=True, help="版本号 MAJOR.MINOR.PATCH")
    ap.add_argument("--stage", type=int, default=0, help="0=release 1=beta 2=rc")
    ap.add_argument("--build", type=int, default=1, help="构建号 0..65535")
    ap.add_argument("--out", help="输出路径（默认 <bin> 同目录）")
    args = ap.parse_args(argv)

    maj, mn, pat = parse_version(args.version)
    image = open(args.bin, "rb").read()
    if len(image) == 0 or len(image) > IMAGE_MAX:
        raise SystemExit("错误：镜像大小非法 %d B" % len(image))

    padded = image + b"\xFF" * ((4 - len(image) % 4) % 4)
    image_size = len(padded)
    image_crc = crc32_words_be(padded)

    header = struct.pack(
        "<4sHHII8sBBBBHH",
        HDR_MAGIC, HDR_VERSION, HDR_SIZE, image_size, image_crc,
        PRODUCT_CODE.encode("ascii"), maj, mn, pat, args.stage & 0xFF, args.build & 0xFFFF,
        LAYOUT_VER,
    )
    assert len(header) == HDR_SIZE, "header size mismatch"

    tail_crc = crc32_words_be(header + padded)
    out = args.out or "%s/%s_%s.ota" % (
        __import__("os").path.dirname(args.bin),
        "5230088_app", args.version,
    )
    with open(out, "wb") as f:
        f.write(header + padded + struct.pack("<I", tail_crc))

    print("打包完成: %s" % out)
    print("  镜像 %d B（补齐 %d B）  CRC %08X" % (len(image), image_size, image_crc))
    print("  版本 %d.%d.%d build %d stage %d  尾 CRC %08X" %
          (maj, mn, pat, args.build, args.stage, tail_crc))
    return 0


if __name__ == "__main__":
    sys.exit(main())
