"""STM32F103C8 固件打包与 YMODEM 单 App 升级；Python 3.9+。"""
import argparse
import struct
import sys
import time
import zlib
from pathlib import Path
from ymodem_host import CAN, send, write

APP_BASE, APP_END, META_BASE = 0x08004000, 0x0800F400, 0x0800FC00
APP_MAX = APP_END - APP_BASE
MAGIC, BOARD = 0x31504149, 0x0103C808
HEADER = struct.Struct("<8I")


def crc(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def validate_vectors(image):
    if not 8 <= len(image) <= APP_MAX:
        raise ValueError(f"App must be 8..{APP_MAX} bytes")
    sp, reset = struct.unpack_from("<II", image)
    if not (0x20000000 < sp <= 0x20005000 and sp % 8 == 0):
        raise ValueError("Initial MSP must be aligned inside 20 KiB SRAM")
    if not (reset & 1 and APP_BASE + 8 <= reset & ~1 < APP_BASE + len(image)):
        raise ValueError("Reset vector outside App; link at 0x08004000")


def pack(image, version=1):
    validate_vectors(image)
    if not 0 <= version <= 0xFFFFFFFF:
        raise ValueError("Version must fit uint32")
    prefix = struct.pack("<7I", MAGIC, 1, BOARD, APP_BASE, len(image), crc(image), version)
    return prefix + struct.pack("<I", crc(prefix)) + image


def unpack(package):
    if len(package) < HEADER.size:
        raise ValueError("Truncated package")
    magic, fmt, board, address, size, checksum, version, header_crc = HEADER.unpack_from(package)
    if (magic, fmt, board, address) != (MAGIC, 1, BOARD, APP_BASE):
        raise ValueError("Wrong package format, board or App address")
    if crc(package[:28]) != header_crc or len(package) != HEADER.size + size:
        raise ValueError("Header CRC or package size mismatch")
    image = package[HEADER.size:]
    validate_vectors(image)
    if crc(image) != checksum:
        raise ValueError("App CRC mismatch")
    return package[:HEADER.size], image, version


# 控制帧格式沿用设备手册。YMODEM 数据阶段使用单独的 CRC16/XMODEM。
GROUP = 0x03
ENTER, RECEIVE, STATUS, RUN, INFO = range(0x20, 0x25)
CONTROL_VERSION = 2
REPLIES = {
    ENTER: struct.Struct("<B"),
    RECEIVE: struct.Struct("<B"),
    STATUS: struct.Struct("<BBII"),
    RUN: struct.Struct("<BI"),
    INFO: struct.Struct("<BBBII"),
}


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xA001 if crc & 1 else 0)
    return crc


def control_frame(address, code, payload=b""):
    frame = bytes([address, GROUP, code]) + payload
    return frame + crc16(frame).to_bytes(2, "little")


class Link:
    def __init__(self, serial_port, address=0xFF):
        self.serial = serial_port
        self.address = address

    def response(self, code, timeout):
        deadline = time.monotonic() + timeout
        header = bytes([self.address, GROUP, code])
        layout = REPLIES[code]
        size = 5 + layout.size
        candidate = bytearray()
        while time.monotonic() < deadline:
            byte = self.serial.read(1)
            if not byte:
                continue
            candidate.extend(byte)
            if len(candidate) < size:
                continue
            if candidate.startswith(header) and crc16(candidate[:-2]) == int.from_bytes(candidate[-2:], "little"):
                return list(layout.unpack(candidate[3:-2]))
            del candidate[0]
        raise TimeoutError(f"Response timeout for command 03 {code:02X}")

    def command(self, code, timeout=1, attempts=3):
        request = control_frame(self.address, code)
        for attempt in range(attempts):
            write(self.serial, request)
            try:
                return self.response(code, timeout)
            except TimeoutError:
                if attempt == attempts - 1:
                    raise


def connect(link, wait_seconds, code=INFO):
    deadline = time.monotonic() + wait_seconds
    while time.monotonic() < deadline:
        try:
            return link.command(code, timeout=0.3, attempts=1)
        except TimeoutError:
            pass
    raise TimeoutError("Bootloader not found. Press RESET while updater is waiting.")


def update(link, package, block_size=1024):
    _, image, version = unpack(package)
    expected_crc = crc(image)
    # 确认帧丢失时接收端可能已进入 YMODEM，先取消该空会话再重试控制请求。
    try:
        ready = link.command(RECEIVE, attempts=1)
    except TimeoutError:
        write(link.serial, bytes([CAN, CAN]))
        ready = link.command(RECEIVE, attempts=1)
    if ready != [0]:
        raise RuntimeError("Receiver rejected firmware transfer")
    send(link.serial, package, block_size,
         lambda n, total: print(f"\rTransferred {n}/{total} bytes", end="", flush=True))
    result = link.command(STATUS, timeout=3)
    if result != [0, 1, version, expected_crc]:
        raise RuntimeError(f"Installation verification failed: {result}")
    print("\nFlash CRC verified; valid marker committed.")


def run_app(link, version=None):
    result, installed = link.command(RUN, attempts=1)
    if result or (version is not None and installed != version):
        raise RuntimeError(f"Run rejected or version mismatch: result={result}, version={installed}")
    print(f"Bootloader accepted run request for version {installed}; App startup pending verification.")


def device_address(value):
    address = int(value, 16)
    if not 1 <= address <= 0xFF:
        raise argparse.ArgumentTypeError("Use a device address in hex, 01..FF")
    return address


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("pack")
    p.add_argument("binary", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--version", type=int, default=1)
    for action in ("flash", "info", "run"):
        p = sub.add_parser(action)
        p.add_argument("port")
        p.add_argument("--address", type=device_address, default=0xFF, help="device address in hex (default FF)")
        p.add_argument("--wait", type=float, default=15)
        if action == "flash":
            p.add_argument("package", type=Path)
            p.add_argument("--no-run", action="store_true")
            p.add_argument("--block-size", type=int, choices=(128, 1024), default=1024)
    args = parser.parse_args()
    if args.action == "pack":
        args.output.write_bytes(pack(args.binary.read_bytes(), args.version))
        print(f"Saved {args.output}")
        return
    if args.action == "flash":
        package = args.package.read_bytes()
        _, _, version = unpack(package)
    import serial
    with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=2,
                       rtscts=False, dsrdtr=False, xonxoff=False) as port:
        link = Link(port, args.address)
        print("Waiting for bootloader; press RESET if needed...")
        if args.action == "info":
            info = connect(link, args.wait)
            if info[0] != CONTROL_VERSION:
                raise RuntimeError(f"Unsupported control version: {info[0]}")
            print(f"App valid: {bool(info[1])}; boot hardware WRP: {bool(info[2])}; "
                  f"capacity: {info[3]}; board: {info[4]:08X}")
            return
        if connect(link, args.wait, ENTER) != [0]:
            raise RuntimeError("Bootloader rejected upgrade session")
        if args.action == "flash":
            update(link, package, args.block_size)
            if not args.no_run:
                run_app(link, version)
        else:
            run_app(link)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, RuntimeError, TimeoutError, OSError, ImportError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        sys.exit(1)
