#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""5230088 0E 远程升级上位机（docs/②架构契约/④远程升级协议.md §12.4 主机状态机）。

流程：0x03 查询 → 0x06 进恢复 → 0x04 准备（size/CRC/flags/version）→
0x05 分片传输（每帧间隔 n ms）→ 等 B405 缺帧列表 → 补发 ≤10 轮 →
0x07 复位 → 0x03 轮询确认版本。

帧格式（docs/②架构契约/④远程升级协议.md §3）：head(0x5A5A5A5A) seq cmd len data[..] crc32，
小端序；CRC32-MPEG2 按 word MSB-first（与 tool/pack_ota.py 同口径）。

用法：
    python3 tool/ota_upgrade.py --file build/5230088_app_0.1.1.ota \\
        [--ip 192.168.114.100] [--interval-ms 10] [--version 0.1.1]
"""

import argparse
import socket
import struct
import sys
import time

IAP_PORT = 10011
FRAME_HEAD = 0x5A5A5A5A
CMD_REPORT_STATUS = 0x00004B03
CMD_ENTER_RECOVERY = 0x00004B06
CMD_PREPARE = 0x00004B04
CMD_TRANSFER = 0x00004B05
CMD_REBOOT = 0x00004B07
ACK_BASE = 0x0000B400
MAX_PAYLOAD_WORDS = 256
SLOT_BYTES = 1024
POLY = 0x04C11DB7
INIT = 0xFFFFFFFF

ERR_NAME = {
    0: "OK", 1: "擦除失败", 2: "空间不足", 3: "尺寸非法", 4: "版本非法",
    5: "拒绝降级", 6: "通道忙", 7: "状态不允许", 8: "声明 CRC 不符", 9: "Flash 失败",
    10: "帧非法",
}


def crc32_words_be(words):
    crc = INIT
    for w in words:
        for shift in (24, 16, 8, 0):
            crc ^= ((w >> shift) & 0xFF) << 24
            for _ in range(8):
                if crc & 0x80000000:
                    crc = ((crc << 1) ^ POLY) & 0xFFFFFFFF
                else:
                    crc = (crc << 1) & 0xFFFFFFFF
    return crc


def build_frame(seq, cmd, payload_words):
    words = [FRAME_HEAD, seq, cmd, len(payload_words)] + list(payload_words)
    words.append(crc32_words_be(words))
    return struct.pack("<%dI" % len(words), *words)


def parse_frame(data):
    if len(data) < 20 or len(data) % 4 != 0:
        return None
    words = struct.unpack("<%dI" % (len(data) // 4), data)
    if words[0] != FRAME_HEAD:
        return None
    ln = words[3]
    if len(words) != 5 + ln or ln > MAX_PAYLOAD_WORDS:
        return None
    if crc32_words_be(words[:-1]) != words[-1]:
        return None
    return {"seq": words[1], "cmd": words[2], "len": ln, "data": words[4:-1]}


def version_str(words):
    chars = b"".join(struct.pack(">I", w) for w in words)
    return chars.split(b"\x00")[0].decode("ascii", errors="replace")


def pack_version(v):
    s = v.encode("ascii") + b"\x00" * (32 - len(v))
    return [struct.unpack(">I", s[i:i + 4])[0] for i in range(0, 32, 4)]


class Host:
    def __init__(self, ip, port=IAP_PORT, timeout=1.0):
        self.ip = ip
        self.port = port
        self.timeout = timeout
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", 0))
        self.sock.settimeout(timeout)

    def txrx(self, frame, expect_cmd, retries=3, timeout=None):
        """停等式收发：重试 retries 次，返回应答或 None。"""
        for attempt in range(retries):
            self.sock.sendto(frame, (self.ip, self.port))
            if timeout is not None:
                self.sock.settimeout(timeout)
            try:
                data, _ = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            self.sock.settimeout(self.timeout)
            rsp = parse_frame(data)
            if rsp is None:
                continue
            if (rsp["cmd"] & 0xFF) == expect_cmd:
                return rsp
        return None

    def report_status(self):
        rsp = self.txrx(build_frame(0, CMD_REPORT_STATUS, []), 0x03)
        if rsp is None or rsp["len"] != 11:
            return None
        return {
            "size": rsp["data"][0], "crc": rsp["data"][1],
            "version": version_str(rsp["data"][2:10]), "state": rsp["data"][10],
        }

    def enter_recovery(self):
        rsp = self.txrx(build_frame(0, CMD_ENTER_RECOVERY, []), 0x06, retries=1, timeout=1.0)
        return rsp is not None

    def prepare(self, size_words, image_crc, version):
        payload = [size_words, image_crc, 0] + pack_version(version)
        rsp = self.txrx(build_frame(0, CMD_PREPARE, payload), 0x04, retries=1, timeout=10.0)
        if rsp is None or rsp["len"] < 1:
            return None
        return rsp["data"][0]

    def send_transfer(self, seq, words):
        self.sock.sendto(build_frame(seq, CMD_TRANSFER, words), (self.ip, self.port))

    def drain(self):
        """丢弃所有已排队的过期应答（重传轮次防止读到上一轮回复）。"""
        self.sock.settimeout(0.02)
        try:
            while True:
                self.sock.recvfrom(2048)
        except socket.timeout:
            pass
        finally:
            self.sock.settimeout(self.timeout)

    def recv_transfer_ack(self, timeout=5.0):
        """返回 None=超时；"SENTINEL"=会话失败哨兵；list=缺帧列表（空=全部收到）。"""
        deadline = time.time() + timeout
        while time.time() < deadline:
            self.sock.settimeout(min(0.5, max(0.05, deadline - time.time())))
            try:
                data, _ = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            finally:
                self.sock.settimeout(self.timeout)
            rsp = parse_frame(data)
            if rsp is None or (rsp["cmd"] & 0xFF) != 0x05:
                continue
            if rsp["len"] == 1 and rsp["data"][0] == 0xFFFFFFFF:
                return "SENTINEL"
            return list(rsp["data"])
        return None

    def reboot(self):
        rsp = self.txrx(build_frame(0, CMD_REBOOT, []), 0x07, retries=3)
        return rsp is not None


def main(argv=None):
    ap = argparse.ArgumentParser(description="5230088 0E 远程升级上位机")
    ap.add_argument("--file", required=True, help=".ota 包（tool/pack_ota.py 产物）")
    ap.add_argument("--ip", default="192.168.114.100", help="设备 IP（默认出厂值）")
    ap.add_argument("--interval-ms", type=int, default=10, help="0x05 帧间隔（0E：n 可设置）")
    ap.add_argument("--version", help="期望升级后的版本（校验用，默认从 .ota 头取）")
    args = ap.parse_args(argv)

    raw = open(args.file, "rb").read()
    if len(raw) < 36:
        raise SystemExit("错误：.ota 包过小")
    magic, hdr_ver, hdr_size, image_size, image_crc, product, maj, mn, pat, stage, build, layout = \
        struct.unpack("<4sHHII8sBBBBHH", raw[:32])
    if magic != b"OTA5" or hdr_size != 32 or product.rstrip(b"\x00") != b"5230088":
        raise SystemExit("错误：.ota 包头非法")
    version = args.version or "%d.%d.%d" % (maj, mn, pat)
    if len(raw) != 32 + image_size + 4:
        raise SystemExit("错误：.ota 尺寸不符（%d != %d）" % (len(raw), 32 + image_size + 4))
    image = raw[32:32 + image_size]

    if image_size > 256 * 1024 or image_size % 4 != 0:
        raise SystemExit("错误：镜像尺寸非法 %d" % image_size)
    size_words = image_size // 4
    max_frames = (image_size + SLOT_BYTES - 1) // SLOT_BYTES

    host = Host(args.ip)
    print("目标 %s:%d  镜像 %d B / %d word / %d 帧  版本 %s" %
          (args.ip, IAP_PORT, image_size, size_words, max_frames, version))

    # S0 查询当前状态
    st = host.report_status()
    if st is None:
        raise SystemExit("失败：0x03 无应答（设备在线？）")
    print("S0 当前: 版本 %s 大小 %d B CRC %08X 状态 %d" %
          (st["version"], st["size"], st["crc"], st["state"]))
    if st["state"] == 1:
        raise SystemExit("失败：设备状态=升级中，先等待完成或断电重启")

    # S1 进恢复（设备可能在 App；Recovery 收到 0x06 只应答不复位）
    if not host.enter_recovery():
        raise SystemExit("失败：0x06 无应答")
    print("S1 0x06 已应答，等待 2s 进 Recovery ...")
    time.sleep(2.0)

    # S2 准备升级
    result = host.prepare(size_words, image_crc, version)
    if result != 0:
        raise SystemExit("失败：0x04 result=%d（%s）" % (result, ERR_NAME.get(result, "?")))
    print("S2 0x04 准备成功（擦除完成）")

    # S3 分片传输
    t0 = time.time()
    for seq in range(1, max_frames + 1):
        off = (seq - 1) * SLOT_BYTES
        chunk = image[off:off + SLOT_BYTES]
        words = list(struct.unpack("<%dI" % (len(chunk) // 4), chunk))
        host.send_transfer(seq, words)
        time.sleep(args.interval_ms / 1000.0)
    print("S3 发送完成 %d 帧（%.1fs），等待 B405 ..." %
          (max_frames, time.time() - t0))

    # S4/S5 缺帧补发
    for round_no in range(1, 12):
        missing = host.recv_transfer_ack()
        if missing is None:
            print("S4 等待应答超时，重发最后一帧")
            off = (max_frames - 1) * SLOT_BYTES
            chunk = image[off:off + SLOT_BYTES]
            host.send_transfer(max_frames, list(struct.unpack("<%dI" % (len(chunk) // 4), chunk)))
            continue
        if missing == "SENTINEL":
            raise SystemExit("失败：设备返回会话失败哨兵（CRC/Flash 错误），重新 0x04")
        if not missing:
            print("S4 设备确认全部收到（空缺帧列表）")
            break
        print("S5 第 %d 轮缺帧 %d 个: %s" % (round_no, len(missing), missing[:16]))
        self_drain = getattr(host, "drain", None)
        if self_drain is not None:
            host.drain()
        for seq in missing:
            off = (seq - 1) * SLOT_BYTES
            chunk = image[off:off + SLOT_BYTES]
            host.send_transfer(seq, list(struct.unpack("<%dI" % (len(chunk) // 4), chunk)))
            time.sleep(args.interval_ms / 1000.0)
    else:
        raise SystemExit("失败：补发超过 10 轮")

    # S6 复位 → Bootloader 安装
    if not host.reboot():
        raise SystemExit("失败：0x07 无应答（设备可能已复位，继续等待）")
    # 安装最坏约 19s（64 扇区 × 擦 50ms + 写 16 页 × 15ms）+ App 启动自检 3s：
    # 等待 22s 后进入 S7 轮询（2026-12-04 实测一次安装 >10s 导致 S7 误报超时）。
    print("S6 0x07 已应答，设备复位并安装（等待 22s）...")
    time.sleep(22.0)

    # S7 轮询确认
    for i in range(30):
        st = host.report_status()
        if st is not None:
            print("S7 查询 #%d: 版本 %s 状态 %d" % (i + 1, st["version"], st["state"]))
            if st["state"] == 0 and st["version"] == version:
                print("升级成功：版本 %s，大小 %d B，CRC %08X" %
                      (st["version"], st["size"], st["crc"]))
                return 0
        time.sleep(1.0)
    raise SystemExit("失败：S7 轮询 10 次未确认新版本")
    return 1


if __name__ == "__main__":
    sys.exit(main())
