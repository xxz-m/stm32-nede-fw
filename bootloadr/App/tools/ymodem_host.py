"""标准 YMODEM-CRC 单文件发送；不依赖具体串口库，不采用 YMODEM-g。"""
import binascii
import time

ACK, NAK, CAN, EOT, C = 6, 21, 24, 4, 67


def packet(number, payload):
    if len(payload) not in (128, 1024):
        raise ValueError("Invalid YMODEM block size")
    return bytes([1 if len(payload) == 128 else 2, number, number ^ 255]) + payload + binascii.crc_hqx(payload, 0).to_bytes(2, "big")


def write(serial, data):
    if serial.write(data) != len(data):
        raise OSError("Incomplete serial write")
    serial.flush()


def wait(serial, accepted, timeout):
    deadline = time.monotonic() + timeout
    cancels = 0
    while time.monotonic() < deadline:
        value = serial.read(1)
        if not value:
            continue
        byte = value[0]
        if byte == CAN:
            cancels += 1
            if cancels >= 2:
                raise RuntimeError("Receiver cancelled; query command 03 22 for installation error")
            continue
        cancels = 0
        if byte in accepted:
            return byte
    raise TimeoutError("YMODEM response timeout")


def confirmed(serial, frame, timeout=12):
    for _ in range(11):
        write(serial, frame)
        try:
            if wait(serial, {ACK, NAK, C}, timeout) == ACK:
                return
        except TimeoutError:
            pass
    raise TimeoutError("YMODEM retry limit exceeded")


def send(serial, content, block_size=1024, progress=None):
    if block_size not in (128, 1024):
        raise ValueError("Use 128 or 1024 byte blocks")
    try:
        wait(serial, {C}, 60)
        head = b"firmware.iap\0" + str(len(content)).encode("ascii") + b"\0"
        header = packet(0, head.ljust(128, b"\0"))
        # ACK 或后续 C 丢失时，重发完全相同的文件头。
        for attempt in range(11):
            confirmed(serial, header)
            try:
                wait(serial, {C}, 12)
                break
            except TimeoutError:
                if attempt == 10:
                    raise
        offset, number = 0, 1
        while offset < len(content):
            size = 128 if block_size == 128 or len(content) - offset <= 128 else 1024
            part = content[offset:offset + size]
            confirmed(serial, packet(number, part.ljust(size, b"\x1a")))
            offset += len(part)
            number = (number + 1) & 255
            if progress:
                progress(offset, len(content))
        # 兼容一次 ACK 和标准 EOT/NAK/EOT/ACK；ACK 后等待最终 C。
        for attempt in range(11):
            write(serial, bytes([EOT]))
            try:
                reply = wait(serial, {ACK, NAK, C}, 12)
                if reply == C:
                    break
                if reply == ACK:
                    wait(serial, {C}, 12)
                    break
            except TimeoutError:
                pass
            if attempt == 10:
                raise TimeoutError("YMODEM EOT timeout")
        confirmed(serial, packet(0, bytes(128)))
    except (Exception, KeyboardInterrupt):
        write(serial, bytes([CAN]) * 8)
        raise
