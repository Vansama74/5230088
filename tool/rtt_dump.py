#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""穷版 RTT 阅读器：经 WCH OpenOCD 分支的 telnet mdw 轮询 SEGGER-RTT 控制块。

背景
----
WCH 的 OpenOCD 分支只注册了 `rtt server start/stop`，没有上游的 `rtt setup/start`
命令树（RISC-V 端口未注册 RTT target 命令），rtt server 拿不到控制块地址、不产流。
本脚本直接经 telnet 端口用 `mdw` 轮询控制块（ID 16B + num_up/down 8B + 上行
描述符 24B），按 wr_off/rd_off 增量吐字节，等价于只读日志流。

用法（需 OpenOCD 已挂目标运行，telnet 端口默认 4444）：
    python tool/rtt_dump.py --cb 0x20023184        # 一次性 dump 当前环内容
    python tool/rtt_dump.py --cb 0x20023184 --tail # 持续增量输出（Ctrl-C 退出）
    python tool/rtt_dump.py --map build/app_debug/5230088_app.map --tail
                                                   # 自动从 map 取 _pl_rtt_cb

控制块地址从 map 的 `_pl_rtt_cb` 取；wch 分支的 rtt server 不能用时用它替代。
"""

import argparse
import re
import socket
import sys
import time

IAC = 0xFF  # telnet 协商字节，直接剥掉


def map_cb_addr(map_path):
    with open(map_path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.search(r"^\s*(0x[0-9a-fA-F]+)\s+PROVIDE \(_pl_rtt_cb", line)
            if m:
                return int(m.group(1), 16)
    raise SystemExit(f"_pl_rtt_cb not found in {map_path}")


class Telnet:
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=5)
        self.s.settimeout(8)
        time.sleep(0.2)
        self._recv_raw()  # 吞掉问候与协商

    def _recv_raw(self):
        try:
            return self.s.recv(65536)
        except socket.timeout:
            return b""

    @staticmethod
    def _strip(data):
        # 去掉 telnet 协商（IAC 打头）与非 ASCII 回显
        out = []
        i = 0
        while i < len(data):
            b = data[i]
            if b == IAC and i + 2 < len(data):
                i += 3
                continue
            if 32 <= b < 127 or b in (13, 10):
                out.append(chr(b))
            i += 1
        return "".join(out)

    def cmd(self, line):
        self.s.sendall((line + "\n").encode())
        text = ""
        deadline = time.time() + 8
        while time.time() < deadline:
            text += self._strip(self._recv_raw())
            if text.rstrip().endswith(">"):
                break
        return text

    def mdw(self, addr, count):
        text = self.cmd(f"mdw 0x{addr:08x} {count}")
        words = []
        for m in re.finditer(r"0x[0-9a-fA-F]+:\s*([0-9a-fA-F ]+)", text):
            words.extend(int(w, 16) for w in m.group(1).split())
        return words

    def mww(self, addr, value):
        """写一个 32 位字；成功返回 True。"""
        return ">" in self.cmd(f"mww 0x{addr:08x} 0x{value:08x}")

    def halt(self):
        self.cmd("halt")

    def resume(self):
        self.cmd("resume")

    def close(self):
        self.s.close()


def dump_once(t, cb, drained):
    cbw = t.mdw(cb, 12)
    if len(cbw) < 12:
        return b"", drained
    buf = cbw[7]
    size = cbw[8]
    wr = cbw[9]
    rd_off_addr = cb + 0x28            # 上行描述符 rd_off 字段
    if size == 0 or size > 65536 or buf < 0x20000000:
        return b"", drained
    if drained is None:
        drained = cbw[10]
    out = bytearray()
    while drained != wr:
        # 整段读到 size 步进（一次 mdw 请求整环），减少往返
        words_needed = ((size + 3) // 4)
        data = t.mdw(buf, words_needed)
        for _ in range(words_needed):
            w = data[_] if _ < len(data) else 0
            out.append(w & 0xFF)
            out.append((w >> 8) & 0xFF)
            out.append((w >> 16) & 0xFF)
            out.append((w >> 24) & 0xFF)
        drained = wr
        # 回写 rd_off：主机取走数据后固件侧才有空间继续写（RTT 协议约定）
        t.mww(rd_off_addr, drained)
        # 若期间又有新数据，再读一轮 wr
        cbw = t.mdw(cb, 12)
        wr = cbw[9]
    return bytes(out), drained


def main():
    ap = argparse.ArgumentParser(description="poor-man's RTT dumper via OpenOCD telnet")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4444)
    ap.add_argument("--cb", default=None, help="control block addr (e.g. 0x20023184)")
    ap.add_argument("--map", default=None, help="elf map file to resolve _pl_rtt_cb")
    ap.add_argument("--tail", action="store_true", help="keep polling new bytes")
    ap.add_argument("--interval", type=float, default=1.0)
    ap.add_argument("--halt-cycle", action="store_true",
                    help="halt target before each read, resume after (WCH fork cannot "
                         "read memory while running); halts must stay << IWDG 5s")
    args = ap.parse_args()

    cb = int(args.cb, 0) if args.cb else map_cb_addr(args.map)
    t = Telnet(args.host, args.port)
    try:
        drained = None
        while True:
            if args.halt_cycle:
                t.halt()
                time.sleep(0.15)
            data, drained = dump_once(t, cb, drained)
            if args.halt_cycle:
                t.resume()
                time.sleep(0.15)
            if data:
                sys.stdout.write(data.decode("utf-8", "replace"))
                sys.stdout.flush()
            if not args.tail:
                break
            time.sleep(args.interval)
    except KeyboardInterrupt:
        pass
    finally:
        t.close()


if __name__ == "__main__":
    main()
