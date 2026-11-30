"""直接驱动真实 Bootloader C 代码，验证文件协议、Flash 事务和 Python 升级端。"""
import binascii
import contextlib
import ctypes as ct
import io
import os
import struct
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "App/tools"))
import iap
import ymodem_host as ym


def image(size=513):
    return struct.pack("<II", 0x20005000, 0x08004009) + bytes((n * 17 & 255 for n in range(size - 8)))


class PackageTests(unittest.TestCase):
    def test_crc_vectors(self):
        self.assertEqual(iap.crc(b"123456789"), 0xcbf43926)
        self.assertEqual(binascii.crc_hqx(b"123456789", 0), 0x31c3)

    def test_package_sizes(self):
        for n in (9, 127, 128, 513, 1024, iap.APP_MAX):
            self.assertEqual(iap.unpack(iap.pack(image(n), 42))[1:], (image(n), 42))
        for n in (8, iap.APP_MAX + 1):
            with self.assertRaises(ValueError):
                iap.pack(image(n))

    def test_corruption_and_truncation(self):
        package = iap.pack(image())
        for at in (0, 4, 8, 12, 16, 20, 24, 28, 40, len(package) - 1):
            bad = bytearray(package); bad[at] ^= 1
            with self.assertRaises(ValueError):
                iap.unpack(bad)
        for bad in (package[:10], package[:-1], package + b"x"):
            with self.assertRaises(ValueError):
                iap.unpack(bad)

    def test_vectors_and_version(self):
        for sp, reset in ((0x20006000, 0x08004009), (0x20000000, 0x08004009),
                          (0x20004fff, 0x08004009), (0x20005000, 0x08000001),
                          (0x20005000, 0x08004008)):
            with self.assertRaises(ValueError):
                iap.pack(struct.pack("<II", sp, reset) + bytes(32))
        for version in (-1, 0x100000000):
            with self.assertRaises(ValueError):
                iap.pack(image(), version)


class ReceiverTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.c = ct.CDLL(os.environ["IAP_HOST_DLL"])
        cls.c.host_feed.argtypes = [ct.c_void_p, ct.c_uint32]
        cls.c.host_output.argtypes = [ct.c_void_p]
        cls.c.host_copy.argtypes = [ct.c_uint32, ct.c_void_p, ct.c_uint32]
        cls.c.host_first_erase.restype = ct.c_uint32
        cls.c.host_reset.argtypes = [ct.c_int, ct.c_int]
        cls.c.host_tick.argtypes = [ct.c_uint32]
        cls.c.host_corrupt.argtypes = [ct.c_uint32]

    def setUp(self):
        self.address = 0xFF
        self.c.host_reset(1, 0); self.output()

    def tearDown(self):
        self.assertTrue(self.c.host_boot_intact())
        self.assertTrue(self.c.host_config_intact())

    def output(self):
        buf = ct.create_string_buffer(65536)
        size = self.c.host_output(buf)
        return buf.raw[:size]

    def feed(self, data):
        self.c.host_feed(bytes(data), len(data)); return self.output()

    def request(self, code):
        return self.feed(iap.control_frame(self.address, code))

    def reply(self, code, *fields):
        return iap.control_frame(self.address, code, iap.REPLIES[code].pack(*fields))

    def start(self, package, size=None):
        self.assertEqual(self.request(iap.RECEIVE), self.reply(iap.RECEIVE, 0) + b"C")
        head = b"image.iap\0" + str(len(package) if size is None else size).encode() + b"\0"
        frame = ym.packet(0, head.ljust(128, b"\0"))
        self.assertEqual(self.feed(frame), bytes([ym.ACK, ym.C]))
        return frame

    def blocks(self, package, block=1024, duplicate=False):
        for n, off in enumerate(range(0, len(package), block), 1):
            frame = ym.packet(n & 255, package[off:off + block].ljust(block, b"\x1a"))
            self.assertEqual(self.feed(frame), bytes([ym.ACK]))
            if duplicate:
                writes = self.c.host_writes()
                self.assertEqual(self.feed(frame), bytes([ym.ACK]))
                self.assertEqual(self.c.host_writes(), writes)
            self.assertFalse(self.c.host_valid())

    def end(self):
        self.assertEqual(self.feed(bytes([ym.EOT])), bytes([ym.NAK]))
        self.assertEqual(self.feed(bytes([ym.EOT])), bytes([ym.ACK, ym.C]))
        return self.feed(ym.packet(0, bytes(128)))

    def install(self, n=513, block=1024, duplicate=False):
        package = iap.pack(image(n), 42)
        head = self.start(package)
        if duplicate:
            self.assertEqual(self.feed(head), bytes([ym.ACK, ym.C]))
            self.assertEqual(self.c.host_erases(), 0)
        self.blocks(package, block, duplicate)
        self.assertEqual(self.end(), bytes([ym.ACK]))
        self.assertTrue(self.c.host_valid())
        return package

    def test_lengths_blocks_rollover_and_duplicates(self):
        for block in (128, 1024):
            for length in (9, 95, 96, 97, 127, 128, 129, 513, 1024, 1025, 128 * 257 + 1, iap.APP_MAX):
                self.c.host_reset(1, 0); self.output()
                self.install(length, block, True)
                buf = ct.create_string_buffer(length)
                self.c.host_copy(iap.APP_BASE, buf, length)
                self.assertEqual(buf.raw, image(length))
                self.assertEqual(self.c.host_first_erase(), iap.META_BASE)

    def test_rs485_layout_capacity(self):
        self.assertEqual(iap.APP_MAX, 45 * 1024)
        self.assertEqual(self.request(iap.INFO), self.reply(iap.INFO, 2, 0, 1, 46080, iap.BOARD))
        # 旧分区上限以内、新分区上限之外的文件在擦写前拒绝。
        self.request(iap.RECEIVE)
        head = b"oversize.iap\0" + str(46081 + iap.HEADER.size).encode() + b"\0"
        self.assertIn(bytes([ym.CAN, ym.CAN]), self.feed(ym.packet(0, head.ljust(128, b"\0"))))
        self.assertEqual(self.c.host_erases(), 0)
        self.assertEqual(self.c.host_writes(), 0)

    def test_final_ack_loss_and_status(self):
        self.install()
        writes = self.c.host_writes()
        self.assertEqual(self.feed(ym.packet(0, bytes(128))), bytes([ym.ACK]))
        self.assertEqual(self.c.host_writes(), writes)
        self.assertEqual(self.request(iap.STATUS), self.reply(iap.STATUS, 0, 1, 42, iap.crc(image())))

    def test_header_validation_preserves_old_app(self):
        original = self.install()
        for offset in (0, 8, 12, 16, 28, 32):
            self.c.host_reset(0, 1); self.output()
            bad = bytearray(original); bad[offset] ^= 1
            if offset == 32:
                bad[offset:offset+4] = struct.pack("<I", 0x20006000)
                struct.pack_into("<I", bad, 20, iap.crc(bad[32:]))
                struct.pack_into("<I", bad, 28, iap.crc(bad[:28]))
            self.start(bad)
            self.assertIn(bytes([ym.CAN, ym.CAN]), self.feed(ym.packet(1, bad.ljust(1024, b"\x1a"))))
            self.assertEqual(self.c.host_erases(), 0)
            self.assertTrue(self.c.host_valid())

    def test_file_length_mismatch(self):
        p = iap.pack(image()); self.start(p, len(p) + 1)
        self.feed(ym.packet(1, p.ljust(1024, b"\x1a")))
        self.assertEqual(self.c.host_erases(), 0)
        self.assertEqual(self.c.host_result(), 2)

    def test_invalid_and_empty_file_headers(self):
        for data in (bytes(128), b"f\0" + b"9" * 126, b"f\0-1\0", b"f\0" + str(iap.APP_MAX + 33).encode() + b"\0"):
            self.request(iap.RECEIVE)
            self.feed(ym.packet(0, data.ljust(128, b"\0")))
            self.assertEqual(self.c.host_result(), 2)
            self.assertEqual(self.c.host_erases(), 0)

    def test_crc_sequence_and_partial_frame(self):
        p = iap.pack(image()); self.start(p)
        frame = ym.packet(1, p.ljust(1024, b"\x1a"))
        bad = bytearray(frame); bad[-1] ^= 1
        self.assertEqual(self.feed(bad), bytes([ym.NAK]))
        wrong = ym.packet(2, p.ljust(1024, b"\x1a"))
        self.assertEqual(self.feed(wrong), bytes([ym.NAK]))
        self.feed(frame[:30]); self.c.host_tick(1000)
        self.feed(frame[30:]); self.c.host_tick(1200)
        self.assertEqual(self.output(), bytes([ym.NAK]))
        self.assertEqual(self.c.host_erases(), 0)
        self.assertEqual(self.feed(frame), bytes([ym.ACK]))
        self.assertEqual(self.end(), bytes([ym.ACK]))

    def test_cancel_and_redownload(self):
        p = iap.pack(image(2048)); self.start(p)
        self.feed(ym.packet(1, p[:1024]))
        self.feed(bytes([ym.CAN])); self.assertEqual(self.c.host_result(), 100)
        self.feed(bytes([ym.CAN])); self.assertEqual(self.c.host_result(), 8)
        self.assertFalse(self.c.host_valid())
        self.install()

    def test_incomplete_eot_and_extra_file(self):
        p = iap.pack(image()); self.start(p)
        self.feed(bytes([ym.EOT])); self.assertFalse(self.c.host_valid())
        self.blocks(p)
        self.feed(bytes([ym.EOT, ym.EOT]))
        self.feed(ym.packet(0, b"second.bin\0".ljust(128, b"\0")))
        self.assertEqual(self.c.host_result(), 2)
        self.assertFalse(self.c.host_valid())

    def test_timeouts_and_noise_are_bounded(self):
        self.request(iap.RECEIVE)
        for _ in range(61):
            self.c.host_tick(1000); self.output()
        self.assertEqual(self.c.host_result(), 9)
        p = iap.pack(image()); self.start(p)
        for _ in range(11):
            self.feed(b"noise"); self.c.host_tick(10000); self.output()
        self.assertEqual(self.c.host_result(), 9)
        self.assertFalse(self.c.host_valid())

    def test_erase_failures(self):
        self.install()
        for failure in (1, 2):
            self.c.host_reset(0, 1); self.output()
            self.c.host_fail(failure, 0)
            p = iap.pack(image()); self.start(p)
            self.feed(ym.packet(1, p.ljust(1024, b"\x1a")))
            self.assertEqual(self.c.host_result(), 5)
            self.assertEqual(bool(self.c.host_valid()), failure == 1)

    def test_program_failure(self):
        p = iap.pack(image()); self.start(p); self.c.host_fail(0, 2)
        self.feed(ym.packet(1, p.ljust(1024, b"\x1a")))
        self.assertEqual(self.c.host_result(), 5)
        self.assertFalse(self.c.host_valid())
        self.install()

    def test_all_18_metadata_write_failures(self):
        for halfword in range(1, 19):
            self.c.host_reset(1, 0); self.output()
            p = iap.pack(image()); self.start(p); self.blocks(p)
            self.c.host_fail(0, self.c.host_writes() + halfword)
            self.end(); self.assertEqual(self.c.host_result(), 5)
            self.c.host_reset(0, 0); self.output()
            self.assertFalse(self.c.host_valid())

    def test_power_loss_at_each_data_boundary(self):
        p = iap.pack(image(1025))
        for stop in range(0, len(p) + 128, 128):
            self.c.host_reset(1, 0); self.output(); self.start(p)
            for n, off in enumerate(range(0, min(stop, len(p)), 128), 1):
                self.feed(ym.packet(n, p[off:off+128].ljust(128, b"\x1a")))
            self.c.host_reset(0, 0); self.output()
            self.assertFalse(self.c.host_valid())
        self.install()

    def test_full_flash_crc_before_commit(self):
        p = iap.pack(image()); self.start(p); self.blocks(p)
        self.c.host_corrupt(iap.APP_BASE + 20)
        self.end(); self.assertEqual(self.c.host_result(), 6)
        self.assertFalse(self.c.host_valid())

    def test_boot_decision_request_and_run(self):
        self.assertEqual(self.request(iap.RUN), self.reply(iap.RUN, 3, 0))
        self.c.host_tick(100000); self.assertEqual(self.c.host_jumps(), 0)
        self.install()
        self.c.host_reset(0, 0); self.output()
        self.assertEqual(self.request(iap.INFO), self.reply(iap.INFO, 2, 1, 1, 46080, iap.BOARD))
        self.assertEqual(self.request(iap.STATUS), self.reply(iap.STATUS, 101, 1, 42, iap.crc(image())))
        self.c.host_tick(3000); self.assertEqual(self.c.host_jumps(), 1)
        self.c.host_reset(0, 0); self.output()
        self.assertEqual(self.request(iap.ENTER), self.reply(iap.ENTER, 0))
        self.c.host_tick(3000); self.assertEqual(self.c.host_jumps(), 0)
        self.c.host_reset(0, 1); self.output()
        self.c.host_tick(3000); self.assertEqual(self.c.host_jumps(), 0)
        self.assertEqual(self.request(iap.RUN), self.reply(iap.RUN, 0, 42))
        self.assertEqual(self.c.host_jumps(), 1)

    def test_command_address_crc_resync_and_boot_protection(self):
        self.assertEqual(iap.crc16(bytes.fromhex("02 02 00 00 00")), 0x785C)
        self.assertEqual(self.feed(b"x" * 100 + b"IAP RECEIVE\n"), b"")
        self.assertEqual(self.feed(iap.control_frame(0xFE, iap.RECEIVE)), b"")
        request = iap.control_frame(0xFF, iap.RECEIVE)
        self.assertEqual(self.feed(request[:-1] + bytes([request[-1] ^ 1])), b"")
        self.assertFalse(self.c.host_writes())
        self.assertEqual(self.c.host_result(), 101)
        self.assertEqual(self.feed(request[:3]), b"")
        self.c.host_tick(10)
        self.assertEqual(self.feed(request[3:]), b"")
        self.assertEqual(self.request(iap.INFO), self.reply(iap.INFO, 2, 0, 1, 46080, iap.BOARD))
        self.assertTrue(self.c.host_bounds())
        self.assertEqual(self.c.host_erases(), 0)

    def test_address_one_and_final_header_retransmission(self):
        def config(sequence, address, commit):
            data = struct.pack("<HHBBBB", 0x3301, sequence, address, 1, 0, 2)
            return data + struct.pack("<HH", iap.crc16(data), commit)

        setter = self.c.host_set_config
        setter.argtypes = [ct.c_uint8, ct.c_char_p]
        try:
            setter(0, config(65535, 1, 0xA55A))
            setter(1, config(0, 2, 0xFFFF))
            self.c.host_reset(0, 0)
            self.assertEqual(self.request(iap.INFO), b"")
            self.address = 1
            self.install()
            expected = self.reply(iap.STATUS, 0, 1, 42, iap.crc(image()))
            self.assertEqual(self.request(iap.STATUS), expected)
            self.assertEqual(self.feed(ym.packet(0, bytes(128))), bytes([ym.ACK]))
            setter(1, config(0, 2, 0xA55A))
            self.c.host_reset(0, 0)
            self.assertEqual(self.request(iap.INFO), b"")
            self.address = 2
            self.assertEqual(self.request(iap.INFO), self.reply(iap.INFO, 2, 1, 1, 46080, iap.BOARD))
        finally:
            self.c.host_reset(1, 0)

    def test_python_sender_with_real_receiver(self):
        parent = self
        class Serial:
            def __init__(self, drop_receive_reply):
                self.input = bytearray()
                self.drop_receive_reply = drop_receive_reply

            def write(self, data):
                reply = parent.feed(data)
                if self.drop_receive_reply and data == iap.control_frame(0xFF, iap.RECEIVE):
                    self.drop_receive_reply = False
                else:
                    self.input.extend(reply)
                return len(data)

            def flush(self): pass
            def read(self, n):
                value = bytes(self.input[:n]); del self.input[:n]; return value
        for block in (128, 1024):
            self.c.host_reset(1, 0); self.output()
            serial = Serial(drop_receive_reply=block == 128); link = iap.Link(serial)
            self.assertEqual(iap.connect(link, 1), [2, 0, 1, iap.APP_MAX, iap.BOARD])
            with contextlib.redirect_stdout(io.StringIO()):
                iap.update(link, iap.pack(image(128*257+1), 42), block)
            self.assertTrue(self.c.host_valid())
            self.assertEqual(link.command(iap.RUN), [0, 42])

    def test_python_discards_corrupt_reply_and_sends_run_once(self):
        self.install()
        parent = self

        class Serial:
            def __init__(self):
                self.input = bytearray()
                self.writes = 0

            def write(self, data):
                self.writes += 1
                response = parent.feed(data)
                self.input.extend(response[:-1] + bytes([response[-1] ^ 1]) + response)
                return len(data)

            def flush(self):
                pass

            def read(self, size):
                data = bytes(self.input[:size])
                del self.input[:size]
                return data

        serial = Serial()
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            iap.run_app(iap.Link(serial), 42)
        self.assertEqual(serial.writes, 1)
        self.assertEqual(self.c.host_jumps(), 1)
        self.assertIn("App startup pending verification", captured.getvalue())


if __name__ == "__main__":
    unittest.main()
