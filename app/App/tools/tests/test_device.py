"""独立 V0.4 App 会话回归，复用生产 AO、组帧和双页提交。"""
import ctypes as C
import os
import struct
import unittest

from test_stream import crc16, fifo_records


def frame(payload):
    return payload + struct.pack('<H', crc16(payload))


class Device(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = C.CDLL(os.environ['APP_DEVICE_HOST_DLL'])
        cls.h.host_rx.argtypes = [C.c_char_p, C.c_uint32, C.c_int]
        cls.h.host_fifo_append.argtypes = [C.c_char_p, C.c_uint32]

    def setUp(self):
        self.h.host_flash_blank()
        self.boot()
        self.assertEqual(self.wire(), self.report())

    def boot(self):
        self.h.host_reset()
        self.h.host_sensor_present(1)
        self.h.host_sensor_reg(6, 7)
        self.h.host_sensor_reg(7, 0x3c)
        self.h.host_stream_advance(150000)
        self.assertTrue(self.h.host_rx_enabled())

    @staticmethod
    def report(addr=0xff, baud=1, span=2, hpf=2):
        return frame(bytes((addr, 0x43, baud, span, hpf)))

    def wire(self):
        output = C.create_string_buffer(262144)
        size = self.h.host_rs485_output(output)
        return output.raw[:size]

    def send(self, message):
        self.h.host_rx(message, len(message), 1)
        self.h.host_run()

    def write(self, reg, value, addr=0xff):
        message = frame(struct.pack('<BHH', addr, reg, value))
        self.send(message)
        return message

    def start(self, hz, total, groups):
        self.send(frame(struct.pack('<BBB H I B', 0xff, 3, 0, hz, total, groups)))

    def arm(self, axes=7, threshold=100, hits=0, duration=0, hz=500):
        self.send(frame(struct.pack('<BBBHBBHBH', 0xff, 3, 4, hz, 4,
                                    axes, threshold, hits, duration)))

    def arm_without_hpf(self, axes=7, hits=0, duration=0, hz=500):
        self.write(0x1003, 0)
        self.h.host_stream_advance(200000)
        self.wire()
        self.arm(axes=axes, hits=hits, duration=duration, hz=hz)
        self.h.host_stream_advance(40000)
        self.assertEqual(self.wire(), b'')
        self.feed(0, 8)
        self.h.host_stream_advance(40000)
        self.assertEqual(self.wire(), bytes.fromhex('FF 03 05 00 C3 60'))

    def select_fast_baud(self):
        message = self.write(0x1001, 3)
        self.h.host_tick(10)
        self.assertEqual(self.wire(), b'')
        self.assertEqual(self.h.host_baud(), 115200)
        self.assertEqual(self.h.host_resets(), 0)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), message)
        self.assertEqual(self.h.host_resets(), 1)
        self.boot()
        self.assertEqual(self.wire(), self.report(baud=3))
        self.assertEqual(self.h.host_baud(), 460800)

    def feed(self, first, count):
        data = fifo_records(first, count)
        self.h.host_fifo_append(data, len(data))
        self.h.host_sensor_event()
        self.h.host_run()

    def warmup(self, groups, period_us=500):
        """按名义线速喂入带明显标记的初始样本，确认均未上报。"""
        for offset in range(0, groups, 4):
            batch = min(4, groups - offset)
            self.h.host_stream_advance(batch * period_us)
            self.feed(20000 + offset, batch)
        self.assertEqual(self.wire(), b'')

    def test_report_discovery_and_targeted_config(self):
        self.assertEqual(self.h.host_baud(), 115200)
        self.send(bytes.fromhex('02 02 00 00 00 5C 78'))
        self.assertFalse(self.h.host_rx_enabled())
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), frame(bytes.fromhex('02 02 00 00 FF')))
        self.send(frame(bytes.fromhex('02 02 00 00 01')))
        self.send(bytes.fromhex('02 02 00 00 FF 00 00'))
        self.assertEqual(self.wire(), b'')
        self.send(frame(bytes.fromhex('02 02 00 00 FF')))
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), self.report())

    def test_address_echo_precedes_reset_and_new_address_report(self):
        message = bytes.fromhex('01 02 00 00 02 99 B9')
        self.send(message)
        self.h.host_tick(10)
        self.assertEqual(self.h.host_resets(), 0)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), message)
        self.assertEqual(self.h.host_resets(), 1)
        self.boot()
        self.assertEqual(self.wire(), self.report(addr=2))

    def test_reset_register_in_standby(self):
        self.write(0x1004, 0)
        self.write(0x1004, 1, addr=0x01)
        self.assertFalse(self.h.host_tx_busy())
        message = self.write(0x1004, 1)
        self.assertTrue(self.h.host_tx_busy())
        self.assertEqual(self.h.host_resets(), 0)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), message)
        self.assertEqual(self.h.host_resets(), 1)

    def test_reset_during_finite_capture_at_9600(self):
        message = self.write(0x1001, 0)
        self.h.host_tick(10)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), message)
        self.boot()
        self.assertEqual(self.wire(), self.report(baud=0))
        self.start(31, 100, 4)
        self.assertTrue(self.h.host_rx_enabled())
        message = frame(bytes.fromhex('FF 04 10 01 00'))
        # 9600/8N1，7 字节加 1 字符时间的 IDLE，约 8.34 ms。
        for byte in message:
            self.h.host_stream_advance(1042)
            self.h.host_rx(bytes((byte,)), 1, 0)
        self.h.host_stream_advance(1042)
        self.send(b'')
        self.assertTrue(self.h.host_tx_busy())
        self.assertEqual(self.h.host_resets(), 0)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), message)
        self.assertEqual(self.h.host_resets(), 1)

    def test_reset_window_finishes_inflight_frame_and_drops_queued_waveform(self):
        self.select_fast_baud()
        message = self.write(0x1003, 0)
        self.h.host_stream_advance(200000)
        self.assertEqual(self.wire(), message)
        self.start(2000, 0, 4)
        self.h.host_stream_advance(249000)
        self.feed(1, 8)
        self.assertTrue(self.h.host_tx_busy())
        self.assertFalse(self.h.host_rx_enabled())
        self.h.host_stream_advance(4000)
        waveform = self.wire()
        self.assertEqual(len(waveform), 77)
        self.assertEqual(waveform, frame(waveform[:-2]))
        self.assertTrue(self.h.host_rx_enabled())
        self.assertFalse(self.h.host_tx_busy())
        self.write(0x1002, 4)
        self.write(0x1004, 0)
        self.write(0x1004, 1, addr=0x01)
        self.send(bytes.fromhex('FF 04 10 01 00 00 00'))
        self.assertEqual(self.h.host_resets(), 0)
        self.assertFalse(self.h.host_tx_busy())
        message = self.write(0x1004, 1)
        self.assertTrue(self.h.host_tx_busy())
        self.assertEqual(self.h.host_resets(), 0)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), message)
        self.assertEqual(self.h.host_resets(), 1)
        self.boot()
        self.assertEqual(self.wire(), self.report(baud=3, hpf=0))

    def test_online_configuration_retained_and_failed_save_restores_it(self):
        message = self.write(0x1002, 4)
        self.h.host_stream_advance(200000)
        self.assertEqual(self.wire(), message)
        self.assertEqual(self.h.host_resets(), 0)
        self.assertEqual(self.h.host_sensor_reg_get(0x2c) & 3, 2)
        self.h.host_flash_fail()
        self.write(0x1002, 8)
        self.h.host_stream_advance(250000)
        self.assertEqual(self.wire(), b'')
        self.assertEqual(self.h.host_sensor_reg_get(0x2c) & 3, 2)
        self.boot()
        self.assertEqual(self.wire(), self.report(span=4))

    def test_power_cycle_before_commit_and_after_commit_before_echo(self):
        self.write(0x1003, 3)
        self.h.host_stream_advance(200000)
        self.wire()
        self.write(0x1001, 3)
        self.h.host_tick(5)
        self.boot()
        self.assertEqual(self.wire(), self.report(hpf=3))
        self.write(0x1001, 3)
        self.h.host_tick(7)
        self.assertTrue(self.h.host_tx_busy())
        self.assertEqual(self.wire(), b'')
        self.boot()
        self.assertEqual(self.wire(), self.report(baud=3, hpf=3))

    def test_rate_errors_and_finite_padding_with_last_tc(self):
        self.start(2000, 7, 4)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), frame(bytes.fromhex('FF 03 02 01 F4 01')))
        self.start(123, 7, 4)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), frame(bytes.fromhex('FF 03 02 03 00 00')))
        self.select_fast_baud()
        self.start(2000, 7, 4)
        self.h.host_tick(4)
        self.warmup(1770)
        self.h.host_stream_advance(4000)
        # 最后一组稳定期样本与本轮 7 组有效值落在同一 FIFO 批次。
        self.feed(0, 8)
        self.write(0x1002, 4)
        self.start(500, 0, 4)
        self.arm()
        self.h.host_tick(4)
        self.assertFalse(self.h.host_rx_enabled())
        self.h.host_tc()
        self.h.host_run()
        self.assertFalse(self.h.host_rx_enabled())
        self.h.host_tc()
        self.assertTrue(self.h.host_rx_enabled())
        query = frame(bytes.fromhex('02 02 00 00 FF'))
        self.h.host_rx(query, len(query), 1)
        self.h.host_run()
        self.assertTrue(self.h.host_rx_enabled())
        wire = self.wire()
        self.assertEqual(len(wire), 154)
        samples = []
        for offset in (0, 77):
            packet = wire[offset:offset + 77]
            self.assertEqual(packet[:3], b'\xff\x03\x01')
            self.assertEqual(packet, frame(packet[:-2]))
            samples.extend(struct.unpack_from('<fffhI', packet, 3 + 18 * i) for i in range(4))
        self.assertEqual([round(s[0] * 256000) for s in samples], list(range(1, 8)) + [0])
        self.assertEqual(samples[-1], (0, 0, 0, 0, 0))
        for a, b in zip(samples[:6], samples[1:7]):
            self.assertEqual((b[4] - a[4]) & 0xffffffff, 500)
        self.assertEqual(self.h.host_sensor_reg_get(0x2c) & 3, 1)
        self.h.host_tick(1)
        self.h.host_tc()
        self.h.host_run()
        self.assertEqual(self.wire(), self.report(baud=3))

    def test_monitor_triggers_on_first_selected_hit_and_keeps_streaming(self):
        self.arm_without_hpf(axes=2)
        self.start(500, 7, 4)
        self.start(500, 0, 4)
        self.arm()
        self.h.host_stream_advance(8000)
        self.feed(10, 4)
        self.h.host_stream_advance(8000)
        self.assertEqual(self.wire(), b'')
        self.feed(30000, 4)
        self.h.host_stream_advance(8000)
        triggered = self.wire()
        self.assertEqual(triggered[:3], b'\xff\x03\x01')
        self.assertEqual(triggered, frame(triggered[:-2]))
        self.assertEqual(round(struct.unpack_from('<f', triggered, 3)[0] * 256000), 30000)
        self.feed(10, 4)
        self.h.host_stream_advance(8000)
        self.assertEqual(len(self.wire()), 77)

    def test_monitor_rearms_after_each_timed_capture(self):
        self.arm_without_hpf(axes=2, duration=1, hz=125)
        # 等待触发时间可以超过请求的采样时长。
        for _ in range(35):
            self.h.host_stream_advance(32000)
            self.feed(0, 4)
        self.assertEqual(self.wire(), b'')

        self.check_monitor_burst(30000)
        self.assertTrue(self.h.host_rx_enabled())
        self.start(500, 7, 4)
        self.start(500, 0, 4)
        self.arm()
        self.h.host_stream_advance(32000)
        self.feed(0, 4)
        self.h.host_stream_advance(32000)
        self.assertEqual(self.wire(), b'')
        self.check_monitor_burst(40000)
        self.assertEqual(self.h.host_resets(), 0)
        reset = self.write(0x1004, 1)
        self.h.host_stream_advance(40000)
        self.assertEqual(self.wire(), reset)
        self.assertEqual(self.h.host_resets(), 1)
        self.boot()
        self.assertEqual(self.wire(), self.report(hpf=0))
        self.start(500, 4, 4)
        self.h.host_stream_advance(40000)
        self.feed(0, 4)
        self.h.host_stream_advance(40000)
        self.assertEqual(len(self.wire()), 77)

    def check_monitor_burst(self, first):
        """核对 125 Hz × 1 秒的有效数据、补零及结束状态。"""
        for batch in range(32):
            self.h.host_stream_advance(32000)
            self.feed(first + batch * 4, 4)
        self.h.host_stream_advance(40000)
        output = self.wire()
        self.assertEqual(len(output), 32 * 77 + 6)
        self.assertEqual(output[-6:], bytes.fromhex('FF 03 05 01 02 A0'))
        frames = [output[offset:offset + 77] for offset in range(0, 32 * 77, 77)]
        for packet in frames:
            self.assertEqual(packet[:3], b'\xff\x03\x01')
            self.assertEqual(packet, frame(packet[:-2]))
        groups = [struct.unpack_from('<fffhI', packet, 3 + 18 * index)
                  for packet in frames for index in range(4)]
        self.assertEqual([round(sample[0] * 256000) for sample in groups[:125]],
                         list(range(first, first + 125)))
        self.assertEqual(groups[125:], [(0, 0, 0, 0, 0)] * 3)

    def test_monitor_consecutive_hits_restart_after_a_miss(self):
        self.arm_without_hpf(hits=2)
        for raw in (30000, 0, 31000):
            self.h.host_stream_advance(2000)
            self.feed(raw, 1)
        self.h.host_stream_advance(10000)
        self.assertEqual(self.wire(), b'')
        self.feed(32000, 4)
        self.h.host_stream_advance(10000)
        triggered = self.wire()
        self.assertEqual(len(triggered), 77)
        self.assertEqual(round(struct.unpack_from('<f', triggered, 3)[0] * 256000), 32000)

    def test_finite_timeout_recovers_continuous_timeout_accepts_only_reset(self):
        self.start(125, 7, 4)
        self.h.host_stream_advance(1300000)
        self.assertEqual(self.wire(), b'')
        self.assertTrue(self.h.host_rx_enabled())
        self.start(125, 0, 4)
        self.h.host_stream_advance(1300000)
        self.assertEqual(self.wire(), b'')
        self.assertTrue(self.h.host_rx_enabled())
        self.write(0x1003, 5)
        self.h.host_stream_advance(200000)
        self.assertEqual(self.wire(), b'')
        reset = self.write(0x1004, 1)
        self.h.host_stream_advance(40000)
        self.assertEqual(self.wire(), reset)
        self.assertEqual(self.h.host_resets(), 1)
        self.boot()
        self.assertEqual(self.wire(), self.report())

    def test_monitor_can_reset_if_sensor_recovery_fails(self):
        self.arm_without_hpf()
        self.h.host_sensor_present(0)
        self.h.host_stream_advance(1800000)
        self.assertTrue(self.h.host_rx_enabled())
        reset = self.write(0x1004, 1)
        self.h.host_stream_advance(40000)
        self.assertEqual(self.wire(), reset)
        self.assertEqual(self.h.host_resets(), 1)

    def test_2000_xyz_groups_in_one_second_at_460800(self):
        self.select_fast_baud()
        self.start(2000, 2000, 4)
        self.h.host_stream_advance(40000)
        self.warmup(1771)
        output = bytearray()
        for index in range(0, 2000, 4):
            self.h.host_stream_advance(2000)
            self.feed(index, 4)
            output.extend(self.wire())
        self.h.host_stream_advance(40000)
        output.extend(self.wire())
        self.assertEqual(len(output), 38500)
        self.assertTrue(self.h.host_rx_enabled())
        for index in range(500):
            packet = output[index * 77:(index + 1) * 77]
            self.assertEqual(packet, frame(packet[:-2]))
            self.assertEqual(packet[:3], b'\xff\x03\x01')
            for group in range(4):
                x, y, z, temp, _ = struct.unpack_from('<fffhI', packet, 3 + group * 18)
                self.assertEqual(round(x * 256000), index * 4 + group)
                self.assertAlmostEqual(x, -y)
                self.assertEqual(z, 1)
                self.assertEqual(temp, 286)

    def test_reset_windows_preserve_single_group_frames(self):
        self.select_fast_baud()
        self.start(1000, 1000, 1)
        self.h.host_stream_advance(40000)
        self.warmup(900, 1000)
        output = bytearray()
        for index in range(1000):
            self.h.host_stream_advance(1000)
            self.feed(index, 1)
            output.extend(self.wire())
        self.h.host_stream_advance(40000)
        output.extend(self.wire())
        self.assertEqual(len(output), 1000 * 23)
        self.assertTrue(self.h.host_rx_enabled())
        for index in range(1000):
            packet = output[index * 23:(index + 1) * 23]
            self.assertEqual(packet, frame(packet[:-2]))
            self.assertEqual(round(struct.unpack_from('<f', packet, 3)[0] * 256000), index)

    def test_65535_finite_samples_do_not_wrap_and_pad_once(self):
        self.select_fast_baud()
        self.start(2000, 65535, 4)
        self.h.host_stream_advance(40000)
        self.warmup(1771)
        total_bytes = 0
        for index in range(0, 65532, 4):
            self.h.host_stream_advance(2000)
            self.feed(index, 4)
            total_bytes += len(self.wire())
        self.assertFalse(self.h.host_rx_enabled())
        self.h.host_stream_advance(2000)
        self.feed(65532, 3)
        self.h.host_stream_advance(40000)
        tail = self.wire()
        self.assertEqual(total_bytes + len(tail), 16384 * 77)
        last = tail[-77:]
        self.assertEqual(last, frame(last[:-2]))
        self.assertEqual(last[-20:-2], bytes(18))
        self.assertEqual([round(struct.unpack_from('<f', last, 3 + 18 * i)[0] * 256000)
                          for i in range(3)], [65532, 65533, 65534])
        self.assertTrue(self.h.host_rx_enabled())

    def test_slow_high_pass_warmup_is_capped(self):
        message = self.write(0x1003, 6)
        self.h.host_stream_advance(200000)
        self.assertEqual(self.wire(), message)
        self.start(125, 1, 1)
        self.h.host_stream_advance(40000)
        self.warmup(112, 8000)
        self.h.host_stream_advance(8000)
        self.feed(42, 1)
        self.h.host_stream_advance(40000)
        packet = self.wire()
        self.assertEqual(len(packet), 23)
        self.assertEqual(packet, frame(packet[:-2]))
        self.assertEqual(round(struct.unpack_from('<f', packet, 3)[0] * 256000), 42)
