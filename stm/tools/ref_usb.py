"""Dummy REF1 USB CDC updater. Serial I/O is opened only by explicit CLI operations."""
from __future__ import annotations
import argparse
from contextlib import suppress
from dataclasses import dataclass
from pathlib import Path
import re
import sys
import time
from ref_package import verify, read_small, version_code, require

ENTER = "!REF UPDATE ISOLATED"
REBOOT = "REF1 REBOOT"
READY = "REF1 READY"


@dataclass(frozen=True)
class Status:
    slot: str
    version: str
    previous: str
    state: str
    reason: int

    @classmethod
    def parse(cls, line):
        fields = line.split(" ")
        require(len(fields) == 6 and fields[0] == "REF1", "主控状态格式错误")
        _, slot, v, prev, phase, reason = fields
        require(slot in ("A", "B") and reason in ("0", "1", "2"), "主控槽位或回退标记错误")
        require(phase in ("idle", "checking", "boot", "recovery", "upload"), "主控状态未知")
        require(version_code(v) or (slot == "B" and phase in ("recovery", "upload")), "无效版本")
        if prev != "-":
            require(version_code(prev) > 0, "回退版本无效")
        return cls(slot, v, prev, phase, int(reason))

    @property
    def other(self):
        return "B" if self.slot == "A" else "A"

    def describe(self):
        return (f"当前槽 {self.slot}  版本 {self.version}  上一版本 {self.previous}  "
                f"状态 {self.state}  启动原因 {('正常','自动回退','手动回退')[self.reason]}")


class Rejected(RuntimeError):
    pass


def ports():
    from serial.tools.list_ports import comports
    return [p for p in comports() if (p.vid, p.pid) == (0x1209, 0x0D32)]


class Link:
    """Bind to the STM32's 12-character UID through both re-enumerations."""
    def __init__(self, device=None, uid=None):
        self.device = device.upper() if device else None
        self.uid = uid.upper() if uid else None
        self.stream = None

    def connect(self):
        import serial
        candidates = [p for p in ports() if
                      (not self.device or p.device.upper() == self.device)
                      and (not self.uid or (p.serial_number or "").upper() == self.uid)]
        if not candidates:
            raise OSError("没有找到指定的 REF USB CDC 串口，检查插头方向及驱动")
        require(len(candidates) == 1, "存在多个主控，请使用 --port 或 --serial 指定目标")
        p = candidates[0]
        uid = (p.serial_number or "").upper()
        require(re.fullmatch("[0-9A-F]{12}", uid), "无法确认 STM32 序列号，已停止")
        self.uid, self.device = uid, None
        self.stream = serial.Serial(p.device, 115200, timeout=.08, write_timeout=2)
        self.stream.reset_input_buffer()
        print(f"USB {self.uid}  {p.device}", flush=True)

    def close(self):
        if self.stream is not None:
            with suppress(OSError):
                self.stream.close()
            self.stream = None

    def exchange(self, command, timeout):
        if self.stream is None:
            self.connect()
        wire = (command + "\n").encode("ascii")
        if self.stream.write(wire) != len(wire):
            raise OSError("USB 数据未完整发送")
        end = time.monotonic() + timeout
        buf = bytearray()
        while time.monotonic() < end:
            buf += self.stream.read_until(b"\n", 256)
            if len(buf) > 512:
                raise ValueError("串口行长度超限")
            if not buf.endswith(b"\n"):
                continue
            raw = bytes(buf).removesuffix(b"\n").removesuffix(b"\r")
            buf.clear()
            if not raw.startswith(b"REF1 "):
                continue
            line = raw.decode("ascii")
            if line.startswith("REF1 ERR "):
                raise Rejected(line + ("，请先可靠支撑并失能，隔离电机动力后等待停稳"
                                       if line.endswith("BUSY") else ""))
            return line
        raise TimeoutError("主控未应答，检查 USB 和主控版本")


def poll(link, phases, seconds):
    until = time.monotonic() + seconds
    last = "未读到 REF1 主控版本"
    while time.monotonic() < until:
        try:
            s = Status.parse(link.exchange("?REF", .32))
            if phases is None or s.state in phases:
                return s
            last = s.describe()
        except OSError as exc:
            last = str(exc)
            link.close()
        time.sleep(.2)
    raise TimeoutError("等待目标状态超时，" + last)


def update(link, images=None, *, recover=False, progress=None):
    # recover is explicit: the cold-start loader ignores ordinary status probes.
    if recover:
        require(link.exchange(ENTER, 2) == READY, "未进入冷启动维护窗口，请先查询主控状态")
    first = poll(link, None, 4)
    print(first.describe())
    require(first.state in ("idle", "boot", "recovery"), "主控未就绪或已有升级在进行")
    if images is None:
        require(first.previous != "-" and first.state != "recovery", "没有可回退的已确认版本")
        wanted = first.previous
    else:
        img = images[first.other]
        wanted = img.version
        require(version_code(wanted) > version_code(first.version), "升级包必须高于已安装版本")
    print(f"目标 {first.other}  {wanted}", flush=True)
    if not recover:
        reply = link.exchange(ENTER, 2)
        require(reply in (REBOOT, READY), "主控未接受维护请求")
        if reply == REBOOT:
            link.close()
            time.sleep(.65)
    boot = poll(link, ("boot", "recovery"), 20)
    require((boot.slot, boot.version, boot.previous) == (first.slot, first.version, first.previous),
            "重新枚举后槽位或版本发生变化，取消操作")
    if images is not None:
        try:
            require(link.exchange("REF1 START " + img.header.hex(), 15) == READY, "未收到擦除确认")
            for offset in range(0, len(img.body), 512):
                part = img.body[offset:offset + 512]
                ack = link.exchange(f"REF1 DATA {offset} {part.hex()}", 3)
                written = offset + len(part)
                require(ack == f"REF1 OK {written}", "写入偏移未确认，已停止")
                if progress:
                    progress(written, len(img.body))
        except (OSError, ValueError, KeyboardInterrupt, Rejected):
            with suppress(OSError, ValueError, Rejected):
                link.exchange("REF1 ABORT", 2)
            raise
    try:
        answer = link.exchange("REF1 FINISH" if images is not None else "REF1 ROLLBACK", 10)
        if answer != REBOOT:
            print("未收到最终确认，将只读核对启动结果")
    except (OSError, ValueError):
        print("最终确认丢失，将只读核对启动结果")
    link.close()
    time.sleep(.75)
    result = poll(link, ("idle",), 65)
    print(result.describe())
    require(result.slot == first.other and result.version == wanted and
            result.reason == (2 if images is None else 0),
            "结果与预期不符，可能已自动回退，禁止使能并检查状态")
    print("主控已确认启动。保持动力隔离，完成现场检查后再操作。")
    return result


def main():
    p = argparse.ArgumentParser(description="Dummy REF 主控 USB 维护工具，不发送电机指令")
    p.add_argument("--port", help="首次连接的主控串口，如 COM11")
    p.add_argument("--serial", help="指定 STM32 USB 序列号")
    sub = p.add_subparsers(dest="action", required=True)
    sub.add_parser("list", help="只列出 REF USB 串口")
    sub.add_parser("status", help="只读状态")
    sub.add_parser("verify", help="离线验签").add_argument("file", type=Path)
    for action in ("update", "rollback", "abort"):
        a = sub.add_parser(action)
        a.add_argument("--isolated", required=True, action="store_true",
                       help="确认已可靠支撑、停稳、无负载、失能、动力隔离且无人并行操作")
        if action == "update":
            a.add_argument("file", type=Path)
            a.add_argument("--recovery-window", action="store_true", help="手动复位后立即申请维护")
    args = p.parse_args()
    if args.action == "list":
        for item in ports():
            print(item.device, item.serial_number or "序列号未知")
        return
    images = None
    if args.action in ("update", "verify"):
        images = verify(read_small(args.file))
        for i in images.values():
            print(i.slot, i.version, len(i.body), i.digest)
        print("双槽签名及摘要校验通过")
        if args.action == "verify":
            return
    link = Link(args.port, args.serial)
    try:
        if args.action in ("status", "abort"):
            state = poll(link, None, 5)
            print(state.describe())
            if args.action == "abort":
                require(state.state in ("upload", "boot"), "主控当前没有待取消的维护操作")
                require(link.exchange("REF1 ABORT", 2) == "REF1 ABORTED", "未收到取消确认")
                print("已取消，请查询状态确认结果")
            return
        def progress(n, total):
            print(f"\r已确认 {n}/{total} 字节  {n*100/total:5.1f}%", end="\n" if n == total else "", flush=True)
        update(link, images, recover=args.recovery_window, progress=progress)
    finally:
        link.close()


if __name__ == "__main__":
    try:
        main()
    except (ImportError, ValueError, OSError, Rejected, KeyboardInterrupt) as error:
        print("\n操作未确认完成，请保持动力隔离，使用 status 查询。", str(error), file=sys.stderr)
        sys.exit(1)
