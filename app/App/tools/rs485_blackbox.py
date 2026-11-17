"""使用单台实物和 USB 转 RS485 验收用户手册 V0.4，依赖 pyserial。"""
import argparse
from dataclasses import asdict, dataclass, replace
import json
import math
from pathlib import Path
import struct
import time


# 预期值取自手册表 5.2，不读取固件常量或运行模拟固件。
BAUDS = (9600, 115200, 256000, 460800)
LIMITS = ((35, 39, 40, 40), (425, 477, 497, 500),
          (946, 1000, 1000, 1000), (1702, 1910, 1991, 2000))
NATIVE_CASES = ((31, 32000), (500, 2000), (1000, 1000), (2000, 500))
DISCOVERY = bytes.fromhex("02 02 00 00 00 5C 78")


class Failure(RuntimeError):
    """线上观察与该用例的预期不符。"""


def check(condition, message):
    if not condition:
        raise Failure(message)


def frame(payload):
    """附加 CRC16/MODBUS，线序低字节在前。"""
    crc = 0xffff
    for byte in payload:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xa001 if crc & 1 else 0)
    return payload + struct.pack("<H", crc)


def capture(address, hz, total, groups):
    return frame(struct.pack("<BBB H I B", address, 3, 0, hz, total, groups))


def register(address, reg, value):
    return frame(struct.pack("<BHH", address, reg, value))


@dataclass(frozen=True)
class Config:
    address: int
    baud: int
    span: int
    hpf: int

    def report(self):
        return frame(bytes((self.address, 0x43, self.baud, self.span, self.hpf)))


def decode_config(packet):
    check(len(packet) == 7 and packet[1] == 0x43 and frame(packet[:-2]) == packet,
          f"无效配置回复 {packet.hex(' ')}")
    config = Config(packet[0], packet[2], packet[3], packet[4])
    check(config.address and config.baud < 4 and config.span in (2, 4, 8) and config.hpf <= 6,
          f"配置字段越界 {packet.hex(' ')}")
    return config


class Bench:
    """只通过物理串口收发；失败时记录报文并停止，配置恢复另行确认。"""

    def __init__(self, port, results):
        self.port = port
        self.results = results

    def send(self, packet):
        check(self.port.write(packet) == len(packet), f"发送不完整 {packet.hex(' ')}")
        self.port.flush()

    def read(self, size, seconds=0.8):
        deadline = time.monotonic() + seconds
        data = bytearray()
        while len(data) < size and time.monotonic() < deadline:
            data.extend(self.port.read(size - len(data)))
        return bytes(data)

    def exchange(self, request, expected, seconds=0.8):
        self.send(request)
        got = self.read(len(expected), seconds)
        check(got == expected, f"TX {request.hex(' ')}，预期 {expected.hex(' ')}，收到 {got.hex(' ')}")
        return got.hex(" ")

    def quiet(self, seconds=0.12):
        got = self.read(1, seconds)
        check(not got, f"预期无数据，收到 {got.hex(' ')}")

    def query(self, address):
        self.send(frame(bytes((2, 2, 0, 0, address))))
        config = decode_config(self.read(7))
        check(config.address == address and BAUDS[config.baud] == self.port.baudrate,
              f"定向回复与当前地址/波特率不符 {config}")
        return config

    def discover(self):
        """仅在已确认单机的总线上使用，确认启动配置后才允许写入。"""
        failures = []
        speeds = dict.fromkeys((self.port.baudrate, 115200, 460800, 256000, 9600))
        for speed in speeds:
            try:
                self.port.baudrate = speed
                self.port.reset_input_buffer()
                self.quiet(0.12)
                self.send(DISCOVERY)
                reply = self.read(7, 0.45)
                check(reply[:4] == DISCOVERY[:4] and len(reply) == 7 and reply[4] and
                      frame(reply[:-2]) == reply, f"无有效发现回复 {reply.hex(' ')}")
                return self.query(reply[4])
            except (OSError, Failure, ValueError) as error:
                failures.append(f"{speed}: {error}")
        raise Failure("各档发现失败：" + "；".join(failures))

    def configure(self, before, after, require_banner=True):
        """单次更改一个字段，回填完成后核对实际配置。"""
        if before == after:
            return self.query(after.address)
        if before.address != after.address:
            request = frame(bytes((1, 2, 0, 0, after.address)))
        elif before.baud != after.baud:
            request = register(before.address, 0x1001, after.baud)
        elif before.span != after.span:
            request = register(before.address, 0x1002, after.span)
        else:
            request = register(before.address, 0x1003, after.hpf)
        self.exchange(request, request)
        if before.baud != after.baud:
            self.port.baudrate = BAUDS[after.baud]
        if (before.address, before.baud) != (after.address, after.baud):
            banner = self.read(7, 0.6)
            if require_banner:
                check(banner == after.report(), f"预期重启报告 {after.report().hex(' ')}，收到 {banner.hex(' ')}")
        else:
            # 手册规定量程/高通修改后继续待命，不应主动发重启报告。
            self.quiet()
        actual = self.query(after.address)
        check(actual == after, f"配置读回不符，预期 {after}，实际 {actual}")
        return actual

    def measure(self, config, hz, period, total, groups, continuous=False, during_start=None):
        """逐帧验证物理流，无自动重同步，避免隐藏错帧、截断或缺样。"""
        measured_at = time.monotonic()
        self.send(capture(config.address, hz, 0 if continuous else total, groups))
        if during_start is not None:
            during_start()
        frames = (total + groups - 1) // groups
        first_rx = last_rx = None
        previous = None
        peak = [0.0, 0.0, 0.0]
        temperature = [math.inf, -math.inf]
        for index in range(frames):
            packet = self.read(5 + 18 * groups, 3.0 if index == 0 else 1.0)
            at = time.monotonic()
            check(len(packet) == 5 + 18 * groups and packet[:3] == bytes((config.address, 3, 1)),
                  f"第 {index + 1}/{frames} 帧长度或帧头异常 {packet[:24].hex(' ')} ({len(packet)} B)")
            check(frame(packet[:-2]) == packet, f"第 {index + 1}/{frames} 帧 CRC 错误")
            first_rx = at if first_rx is None else first_rx
            last_rx = at
            valid = min(groups, total - index * groups)
            check(packet[3 + valid * 18:-2] == bytes((groups - valid) * 18),
                  f"末帧填充异常，第 {index + 1} 帧")
            for x, y, z, temp, timestamp in struct.iter_unpack("<fffhI", packet[3:3 + valid * 18]):
                for axis, value in enumerate((x, y, z)):
                    check(math.isfinite(value), f"第 {index + 1} 帧出现非有限加速度")
                    peak[axis] = max(peak[axis], abs(value))
                temperature[0] = min(temperature[0], temp / 10)
                temperature[1] = max(temperature[1], temp / 10)
                if previous is not None:
                    check((timestamp - previous) & 0xffffffff == period,
                          f"第 {index + 1}/{frames} 帧时间跳变 {previous} → {timestamp}，期望间隔 {period} µs")
                previous = timestamp
        if not continuous:
            self.quiet()
            check(self.query(config.address) == config, "末帧后未恢复待命")
        detail = {"baud": self.port.baudrate, "hz": hz, "valid_groups": total, "frames": frames,
                  "frame_groups": groups, "pad_groups": frames * groups - total, "interval_us": period,
                  "first_frame_ms": round((first_rx - measured_at) * 1000, 1),
                  "peak_g": peak, "chip_temp_c": temperature}
        if last_rx - first_rx >= 1.0:
            duration = last_rx - first_rx
            detail["host_duration_s"] = round(duration, 3)
            detail["host_groups_per_second"] = round((total - groups) / duration, 2)
        return detail

    def wait_for_power_report(self, config, seconds=90):
        """连续采集仍在发送；只监听，等待操作者重上电发出的配置报告。"""
        banner = config.report()
        tail = b""
        reconnected = False
        last_rx = time.monotonic()
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            try:
                data = self.port.read(min(4096, self.port.in_waiting or 1))
            except OSError:
                self.reopen(deadline)
                reconnected = True
                last_rx = time.monotonic()
                tail = b""
                continue
            if data:
                last_rx = time.monotonic()
            combined = tail + data
            if banner in combined:
                self.quiet()
                actual = self.query(config.address)
                check(actual == config, f"重上电配置变更 {actual}")
                return {"startup_report": banner.hex(" "), "readback": asdict(actual),
                        "usb_reconnected": reconnected}
            if reconnected and time.monotonic() - last_rx >= 0.25:
                # USB 重新枚举可能晚于启动帧。总线已静默时只查询，独立记录未捕获项。
                actual = self.query(config.address)
                check(actual == config, f"USB 重连后配置变更 {actual}")
                return {"startup_report": None, "readback": asdict(actual),
                        "usb_reconnected": True}
            tail = combined[-6:]
        raise Failure("等待重上电超时，须先结束持续采集再恢复测试前配置")

    def reopen(self, deadline):
        """USB 句柄失效后重开同一串口，沿用已确认的端口和速率。"""
        self.port.close()
        while time.monotonic() < deadline:
            time.sleep(0.25)
            try:
                self.port.open()
                return
            except OSError:
                continue
        raise Failure("USB 转接器在期限内未恢复")

    def run_case(self, name, action):
        try:
            detail = action()
        except (Failure, OSError, ValueError) as error:
            self.results.append({"case": name, "result": "FAIL", "detail": str(error)})
            print(f"FAIL {name} {error}", flush=True)
            raise
        partial = isinstance(detail, dict) and "startup_report" in detail and detail["startup_report"] is None
        result = "PARTIAL" if partial else "PASS"
        self.results.append({"case": name, "result": result, "detail": detail})
        print(f"{result} {name} {detail}", flush=True)
        return detail

    def reject_invalid(self, config):
        malformed = [DISCOVERY[:-1] + bytes((DISCOVERY[-1] ^ 1,)), DISCOVERY[:-1],
                     frame(bytes((2, 2, 0, 0, config.address % 255 + 1))),
                     register(config.address, 0x1001, 4), register(config.address, 0x1002, 3),
                     register(config.address, 0x1003, 7), frame(bytes((1, 2, 0, 0, 0)))]
        for request in malformed:
            self.send(request)
            try:
                self.quiet()
            except Failure as error:
                raise Failure(f"非法请求 {request.hex(' ')}：{error}") from error
        check(self.query(config.address) == config, "非法命令改变了设备配置")
        return len(malformed)

    def bandwidth(self, config):
        vectors = []
        for groups in (1, 2, 3, 4, 13):
            maximum = LIMITS[config.baud][min(groups, 4) - 1]
            vectors.append((maximum + 1, groups, 1, maximum))
        vectors.extend(((0, 4, 2, 0), (4, 0, 2, 0), (4, 14, 2, 0), (5, 4, 3, 0)))
        for hz, groups, code, maximum in vectors:
            expected = frame(struct.pack("<BBBBH", config.address, 3, 2, code, maximum))
            self.exchange(capture(config.address, hz, 1, groups), expected)
        return {"baud": BAUDS[config.baud], "vectors": len(vectors)}

    def reject_while_sampling(self, config):
        """在 4 Hz 首帧前的空闲总线上尝试命令，避免和波形同时驱动总线。"""
        def inject():
            new_span = 4 if config.span == 2 else 2
            commands = (frame(bytes((2, 2, 0, 0, config.address))),
                        register(config.address, 0x1002, new_span),
                        capture(config.address, 4, 1, 1))
            for request in commands:
                time.sleep(0.02)
                self.send(request)

        detail = self.measure(config, 4, 256000, 7, 1, during_start=inject)
        detail["ignored_commands"] = 3
        return detail

    def restore(self, original):
        actual = self.discover()
        for field in ("span", "hpf", "address", "baud"):
            if getattr(actual, field) != getattr(original, field):
                actual = self.configure(actual, replace(actual, **{field: getattr(original, field)}),
                                        require_banner=False)
        check(actual == original, f"原配置恢复失败 {actual}")
        return asdict(actual)

    def suite(self, original, long_run):
        actual = self.run_case("BB-01 单机发现与配置读回", self.discover)
        check(actual == original, "两次探测之间配置发生变化")
        self.run_case("BB-02 无效报文与参数拒绝", lambda: self.reject_invalid(actual))
        for span in (2, 4, 8):
            actual = self.run_case(f"BB-03 量程 ±{span}g", lambda: self.configure(actual, replace(actual, span=span)))
        for hpf in range(7):
            actual = self.run_case(f"BB-04 高通 {hpf} 档", lambda: self.configure(actual, replace(actual, hpf=hpf)))
        next_address = original.address % 255 + 1
        actual = self.run_case("BB-05 改地址、重启及参数保留",
                               lambda: self.configure(actual, replace(actual, address=next_address)))
        for code, (hz, period) in enumerate(NATIVE_CASES):
            actual = self.run_case(f"BB-06 波特率 {BAUDS[code]}",
                                   lambda: self.configure(actual, replace(actual, baud=code)))
            self.run_case(f"BB-07 准入矩阵 {BAUDS[code]}", lambda: self.bandwidth(actual))
            self.run_case(f"BB-08 有限采集 {hz} Hz，7 组/N=4",
                          lambda: self.measure(actual, hz, period, 7, 4))
        for groups in (1, 13):
            hz, period = (1000, 1000) if groups == 1 else (2000, 500)
            self.run_case(f"BB-09 边界 N={groups}", lambda: self.measure(actual, hz, period, 27, groups))
        if long_run:
            self.run_case("BB-10 2 kHz 65535 组", lambda: self.measure(actual, 2000, 500, 65535, 4))
        self.run_case("BB-11b 采集中拒绝普通命令", lambda: self.reject_while_sampling(actual))


def self_check():
    """验证测试工具产生的报文与手册固定向量逐字节相同。"""
    check(frame(DISCOVERY[:-2]) == DISCOVERY, "发现向量")
    check(capture(255, 2000, 65535, 4) == bytes.fromhex("FF 03 00 D0 07 FF FF 00 00 04 A4 BD"), "采集向量")
    check(Config(1, 1, 2, 2).report() == bytes.fromhex("01 43 01 02 02 DD 25"), "信息向量")
    check(register(1, 0x1001, 3) == bytes.fromhex("01 01 10 03 00 19 09"), "写寄存器向量")
    sample = bytes.fromhex(
        "FF0301 3F355EBB04568EBCBA497C3F1E01483C0B00 "
        "5EBA89BB3333A3BC58397C3F1E011B440B00 "
        "643B9FBBFA7E8ABC31087C3F1E01E94C0B00 "
        "1F85EBBACDCC6CBC1D5A7C3F1E01BD540B00 C3EF"
    )
    check(len(sample) == 77 and frame(sample[:-2]) == sample, "波形向量")
    x, y, z, temp, stamp = struct.unpack_from("<fffhI", sample, 3)
    check(abs(x + 0.003390625) < 1e-8 and abs(y + 0.017375) < 1e-8 and abs(z - 0.9855) < 1e-7
          and temp == 286 and stamp == 736328, "样本字段解析")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="确认连接单台传感器的 USB 转 RS485 串口")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--full", action="store_true", help="执行写配置并自动恢复；追加 65535 组实板长测")
    mode.add_argument("--continuous", action="store_true",
                      help="执行约 61 秒持续上报，再等待操作者断电重上电")
    parser.add_argument("--report", type=Path, help="将实板观测写入指定 JSON 文件")
    args = parser.parse_args()
    self_check()
    if not args.port:
        print("手册固定报文自检通过；未连接实物。")
        return 0

    import serial

    results = []
    evidence = {"port": args.port, "manual": "V0.4", "cases": results}
    status = 0
    try:
        with serial.Serial(args.port, 115200, timeout=0.03, write_timeout=1.0) as port:
            bench = Bench(port, results)
            original = bench.discover()
            evidence["original"] = asdict(original)
            if args.full:
                try:
                    bench.suite(original, long_run=True)
                finally:
                    bench.run_case("BB-R 恢复测试前配置", lambda: bench.restore(original))
            elif args.continuous:
                try:
                    actual = bench.configure(original, replace(original, baud=3))
                    try:
                        bench.run_case("BB-11 持续上报 2 kHz",
                                       lambda: bench.measure(actual, 2000, 500, 122000, 4, continuous=True))
                    finally:
                        print("POWER_CYCLE_NOW", flush=True)
                        bench.run_case("BB-11/12 断电退出持续上报并保留配置",
                                       lambda: bench.wait_for_power_report(actual))
                finally:
                    bench.run_case("BB-R 恢复测试前配置", lambda: bench.restore(original))
            else:
                bench.run_case("BB-01 单机发现与配置读回", lambda: asdict(original))
    except (OSError, ValueError, Failure) as error:
        print(f"停止：{error}", flush=True)
        evidence["error"] = str(error)
        status = 1
    finally:
        if args.report:
            args.report.write_text(json.dumps(evidence, ensure_ascii=False, indent=2, default=asdict),
                                   encoding="utf-8")
    if status == 0 and any(case["result"] == "PARTIAL" for case in results):
        return 2
    return status


if __name__ == "__main__":
    raise SystemExit(main())
