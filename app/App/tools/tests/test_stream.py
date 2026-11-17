"""真实高速AO/FIFO/组帧服务回归；UART按460800线速推进，SPI端口仍为理想模型。"""
import ctypes as C
import os
import re
import struct
import unittest


EXAMPLE = bytes.fromhex(
    'FF0301 3F355EBB04568EBCBA497C3F1E01483C0B00 '
    '5EBA89BB3333A3BC58397C3F1E011B440B00 '
    '643B9FBBFA7E8ABC31087C3F1E01E94C0B00 '
    '1F85EBBACDCC6CBC1D5A7C3F1E01BD540B00 C3EF'
)


def crc16(data):
    crc = 0xffff
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xa001 if crc & 1 else 0)
    return crc


def fifo_records(first, count):
    result = bytearray()
    for index in range(first, first + count):
        for axis, raw in enumerate((index, -index, 256000)):
            result += (((raw & 0xfffff) << 4) | (axis == 0)).to_bytes(3, 'big')
    return bytes(result)


class Stream(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = C.CDLL(os.environ['APP_STREAM_HOST_DLL'])
        cls.h.host_fifo.argtypes = [C.c_char_p, C.c_uint32]
        cls.h.host_fifo_append.argtypes = [C.c_char_p, C.c_uint32]
        cls.h.host_packet_append.argtypes = [C.c_int32, C.c_int32, C.c_int32,
                                            C.c_uint8, C.c_int16, C.c_uint32]

    def setUp(self):
        self.h.host_reset()
        self.h.host_sensor_present(1)
        # 原始温度1852码，标称换算28.646℃，线上四舍五入为286。
        self.h.host_sensor_reg(6, 7)
        self.h.host_sensor_reg(7, 0x3c)
        self.h.host_tick(10)
        self.h.host_packet_init()

    def wire(self):
        output = C.create_string_buffer(262144)
        size = self.h.host_rs485_output(output)
        return output.raw[:size]

    def debug(self):
        self.h.host_debug_drain()
        output = C.create_string_buffer(262144)
        size = self.h.host_debug_output(output)
        return output.raw[:size]

    def decode(self, wire):
        self.assertEqual(len(wire) % 77, 0)
        records = []
        for offset in range(0, len(wire), 77):
            packet = wire[offset:offset + 77]
            self.assertEqual(packet[:3], b'\xff\x03\x01')
            self.assertEqual(int.from_bytes(packet[75:], 'little'), crc16(packet[:75]))
            records.extend(struct.unpack_from('<fffhI', packet, 3 + 18 * i) for i in range(4))
        return records

    def feed(self, first, count=4):
        self.h.host_fifo_append(fifo_records(first, count), count * 9)
        self.h.host_sensor_event()
        self.h.host_run()

    def test_high_speed_spi_error_has_no_uart2_ascii_and_recovers(self):
        self.h.host_spi_stall(1)
        self.h.host_stream_advance(2000)
        self.feed(0)
        self.h.host_spi_error()
        self.h.host_run()
        self.assertTrue(self.h.host_spi_cs())
        self.assertEqual(self.wire(), b'')
        self.assertIn(b'discontinuity', self.debug())
        self.h.host_spi_stall(0)
        self.h.host_tick(110)
        self.h.host_stream_advance(2000)
        self.feed(200)
        self.h.host_stream_advance(10000)
        records = self.decode(self.wire())
        self.assertEqual(len(records), 4)
        self.assertAlmostEqual(records[0][0] * 256000, 200, delta=0.001)

    def test_high_speed_iap_pauses_without_mixing_boot_reply_into_binary(self):
        self.h = C.CDLL(os.environ['APP_STREAM_IAP_HOST_DLL'])
        self.h.host_debug_input.argtypes = [C.c_char_p, C.c_uint32]
        self.h.host_reset()
        self.h.host_sensor_present(1)
        self.h.host_tick(10)
        self.h.host_debug_drain()
        self.h.host_debug_input(b'IAP BOOT\n', 9)
        self.h.host_run()
        self.h.host_debug_drain()
        self.h.host_tick(1)
        self.assertEqual(self.h.host_resets(), 1)
        self.assertEqual(self.wire(), b'')
        self.assertIn(b'IAP BOOTING', self.debug())

    def test_matches_user_example_byte_for_byte(self):
        for index in range(4):
            x, y, z, temperature, timestamp = struct.unpack_from('<fffhI', EXAMPLE, 3 + 18 * index)
            self.assertEqual(self.h.host_packet_append(round(x * 256000), round(y * 256000),
                                                       round(z * 256000), 1, temperature, timestamp), 1)
        output = C.create_string_buffer(77)
        self.assertEqual(self.h.host_packet_take(output), 77)
        self.assertEqual(output.raw, EXAMPLE)

    def test_high_speed_registers_and_no_uart2_ascii(self):
        self.assertEqual(self.h.host_sensor_reg_get(0x28), 0x21)
        self.assertEqual(self.h.host_sensor_reg_get(0x29), 12)
        self.assertEqual(self.h.host_sensor_reg_get(0x2a), 2)
        self.assertTrue(self.h.host_sensor_reg_get(0x2c) & 0x40)
        self.assertIn(b'stream: ready', self.debug())
        self.assertEqual(self.wire(), b'')

    def test_2000_samples_per_second_order_crc_temperature_and_time(self):
        data = bytearray()
        for index in range(0, 2000, 4):
            self.h.host_stream_advance(2000)
            self.feed(index)
            data += self.wire()
        self.h.host_stream_advance(20000)
        data += self.wire()
        records = self.decode(data)
        self.assertEqual(len(records), 2000)
        for index, record in enumerate(records):
            self.assertAlmostEqual(record[0] * 256000, index, delta=0.001)
            self.assertAlmostEqual(record[1] * 256000, -index, delta=0.001)
            self.assertEqual(record[3], 286)
        for previous, current in zip(records, records[1:]):
            self.assertEqual((current[4] - previous[4]) & 0xffffffff, 500)
        diagnostics = self.debug()
        self.assertTrue(all(int(value) == 0 for value in re.findall(rb'sampledrop=(\d+)', diagnostics)))
        self.assertEqual(len(data), 38500)

    def test_full_32_sample_fifo_burst_is_not_truncated(self):
        self.h.host_stream_advance(2000)
        self.feed(0, 32)
        self.h.host_stream_advance(25000)
        records = self.decode(self.wire())
        self.assertEqual(len(records), 32)
        self.assertAlmostEqual(records[-1][0] * 256000, 31, delta=0.001)

    def test_overrun_discards_uncertain_batch_and_recovers(self):
        self.h.host_stream_advance(2000)
        self.h.host_sensor_reg(4, 4)
        self.feed(0)
        self.h.host_stream_advance(2000)
        self.assertEqual(self.wire(), b'')
        self.feed(100)
        self.h.host_stream_advance(5000)
        records = self.decode(self.wire())
        self.assertEqual(len(records), 4)
        self.assertAlmostEqual(records[0][0] * 256000, 100, delta=0.001)
        self.assertIn(b'discontinuity', self.debug())

    def test_short_uart_backpressure_preserves_pending_frames(self):
        # 不推进UART时间，连续提交12帧，覆盖BSP四槽之外的软件背压队列。
        for index in range(0, 48, 4):
            self.h.host_tick(1)
            self.feed(index)
        self.h.host_stream_advance(50000)
        records = self.decode(self.wire())
        self.assertEqual(len(records), 48)
        for index, record in enumerate(records):
            self.assertAlmostEqual(record[0] * 256000, index, delta=0.001)

    def test_service_queue_overflow_is_counted_and_old_frames_retained(self):
        for index in range(64):
            self.assertEqual(self.h.host_packet_append(index, 0, 0, 1, -125, index * 500), 1)
        self.assertEqual(self.h.host_packet_append(999, 0, 0, 1, 0, 999), 0)
        self.assertEqual(self.h.host_packet_drops(), 1)
        packet = C.create_string_buffer(77)
        self.assertEqual(self.h.host_packet_take(packet), 77)
        self.assertEqual(struct.unpack_from('<h', packet.raw, 15)[0], -125)
        self.assertEqual(struct.unpack_from('<f', packet.raw, 3)[0], 0.0)

    def test_break_does_not_mix_partial_samples_and_time_wrap_is_explicit(self):
        self.h.host_packet_append(1, 0, 0, 1, 0, 0)
        self.h.host_packet_break()
        for index in range(4):
            self.h.host_packet_append(100 + index, 0, 0, 1, 0, (0xffffff00 + index * 500) & 0xffffffff)
        packet = C.create_string_buffer(77)
        self.assertEqual(self.h.host_packet_take(packet), 77)
        records = self.decode(packet.raw)
        self.assertAlmostEqual(records[0][0] * 256000, 100, delta=0.001)
        self.assertEqual(records[1][4], 244)
        self.assertEqual(self.h.host_packet_drops(), 1)


if __name__ == '__main__':
    unittest.main()
