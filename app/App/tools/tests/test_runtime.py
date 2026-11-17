"""通过真实 QP/C、AO 和 BSP 验证分段、收发所有权与升级收尾。"""
import ctypes as C
import os
import unittest


class Stats(C.Structure):
    _fields_ = [(n, C.c_uint32) for n in
                ('rxFrames', 'rxBytes', 'txFrames', 'txBytes', 'rxDrops', 'txDrops', 'errors')]


class Runtime(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.normal = C.CDLL(os.environ['APP_HOST_DLL'])
        cls.iap = C.CDLL(os.environ['APP_IAP_HOST_DLL'])
        for h in (cls.normal,cls.iap):
            for name in ('host_rx', 'host_debug_input', 'host_write', 'host_rx_defer_last_irq'):
                getattr(h, name).argtypes = [C.c_char_p, C.c_uint32] + ([C.c_int] if name == 'host_rx' else [])
            h.host_stats.argtypes = [C.POINTER(Stats)]

    def setUp(self):
        self.h = self.iap if self._testMethodName.startswith('test_boot_') else self.normal
        self.h.host_reset()
        self.debug()

    def debug(self):
        self.h.host_debug_drain()
        buf = C.create_string_buffer(262144)
        size = self.h.host_debug_output(buf)
        return buf.raw[:size]

    def wire(self):
        buf = C.create_string_buffer(262144)
        size = self.h.host_rs485_output(buf)
        return buf.raw[:size]

    def stats(self):
        s = Stats(); self.h.host_stats(C.byref(s)); return s

    def receive(self, data, idle=True):
        self.h.host_rx(data, len(data), idle)
        self.h.host_run()

    def finish(self):
        for _ in range(12):
            if not self.h.host_tx_busy(): break
            self.h.host_tc(); self.h.host_run()
        self.assertFalse(self.h.host_tx_busy())
        return self.wire()

    def command(self, text):
        self.h.host_debug_input(text, len(text)); self.h.host_run()

    def test_heartbeat_and_version(self):
        self.h.host_tick(99); self.assertNotIn(b'heartbeat:', self.debug())
        self.h.host_tick(1); output = self.debug()
        self.assertIn(b'heartbeat: seq=1 ms=1000', output)
        self.command(b'AT\r\nIAP VERSION\n')
        self.assertEqual(self.debug(), b'OK\r\nAPP VERSION 1\r\n')

    def test_standalone_boot_command_does_not_reset(self):
        self.command(b'IAP BOOT\n'); self.h.host_tick(110)
        self.assertIn(b'IAP ERROR 3',self.debug())
        self.assertEqual(self.h.host_resets(),0)
        self.receive(b'continue'); self.assertEqual(self.finish(),b'continue')

    def test_invalid_and_overlong_debug_commands(self):
        self.command(b'IAP\x00 BOOT\n'); self.assertEqual(self.debug(), b'ERROR\r\n')
        self.command(b'X' * 80 + b'\n'); self.h.host_tick(1)
        self.assertEqual(self.debug(), b'ERROR\r\n')
        self.command(b'IAP VERSION\n'); self.assertIn(b'APP VERSION 1', self.debug())

    def test_binary_and_all_dma_boundaries(self):
        for size in (1, 3, 127, 128, 129, 255, 256, 257, 511, 512):
            with self.subTest(size=size):
                data = bytes((i * 17) % 256 for i in range(size))
                self.receive(data, False)
                self.assertFalse(self.h.host_tx_busy(), 'HT/TC must not seal a frame')
                self.h.host_idle_before_late_dma(); self.h.host_run()
                self.assertTrue(self.h.host_tx_busy())
                self.assertEqual(self.finish(), data)
                self.debug()
        self.assertEqual(self.stats().rxFrames, 10)
        self.assertEqual(self.stats().txFrames, 10)

    def test_empty_repeated_idle_does_not_duplicate(self):
        self.receive(b'\x00\xff\x01'); self.assertEqual(self.finish(), b'\x00\xff\x01')
        for _ in range(5): self.h.host_idle_before_late_dma(); self.h.host_run()
        self.assertEqual(self.finish(), b'')
        self.assertEqual(self.stats().rxFrames, 1)
        output = self.debug(); self.assertIn(b'rx len=3', output); self.assertIn(b'00 FF 01 ', output)

    def test_idle_preempts_last_ht_or_tc_callback(self):
        for size in (128,256,512):
            self.h.host_reset(); self.debug()
            data = bytes(i%256 for i in range(size))
            self.h.host_rx_defer_last_irq(data,len(data)); self.h.host_run()
            self.assertEqual(self.finish(),data)
            self.assertEqual((self.stats().rxFrames,self.stats().txFrames),(1,1))

    def test_long_frame_discard_until_idle_then_recover(self):
        self.receive(bytes(range(256)) * 3, False)
        self.receive(b'XYZ', True)
        self.assertEqual(self.finish(), b'')
        self.assertEqual(self.stats().rxDrops, 1)
        self.receive(b'next'); self.assertEqual(self.finish(), b'next')

    def test_rx_queue_full_preserves_whole_oldest_frames(self):
        frames = [bytes([i]) * (33+i) for i in range(6)]
        for data in frames: self.h.host_rx(data, len(data), True)
        self.h.host_run()
        self.assertEqual(self.finish(), b''.join(frames[:4]))
        self.assertEqual(self.stats().rxDrops, 2)
        self.receive(b'new'); self.assertEqual(self.finish(), b'new')

    def test_tx_ownership_until_uart_tc_and_echo_suppression(self):
        original = b'\x00\xfffirst'
        self.receive(original)
        self.assertFalse(self.h.host_rx_enabled())
        self.h.host_dma_only()
        self.assertTrue(self.h.host_tx_busy()); self.assertFalse(self.h.host_rx_enabled())
        self.receive(original)  # 自动方向模块的本地回显，RE 已关闭。
        for i in range(3): self.assertTrue(self.h.host_write(bytes([i]), 1))
        self.assertFalse(self.h.host_write(b'overflow', 8))
        self.assertEqual(self.finish(), original + b'\x00\x01\x02')
        self.assertTrue(self.h.host_rx_enabled())
        self.assertEqual(self.stats().rxFrames, 1)
        self.assertEqual(self.stats().txDrops, 1)

    def test_errors_abort_queued_data_and_retry_receive(self):
        self.receive(b'old')
        self.h.host_error(2); self.h.host_run()
        self.h.host_tick(3)
        self.assertFalse(self.h.host_tx_busy()); self.assertGreaterEqual(self.stats().errors, 1)
        self.assertEqual(self.stats().txDrops, 1)
        self.receive(b'good'); self.assertEqual(self.finish(), b'good')

    def test_lost_dma_lap_discards_whole_frame(self):
        self.receive(b'partial', False); self.h.host_lapped()
        self.receive(b'rest', True)
        self.assertEqual(self.finish(), b''); self.assertEqual(self.stats().rxDrops, 1)
        self.assertEqual(self.stats().errors, 1)
        self.receive(b'ok'); self.assertEqual(self.finish(), b'ok')

    def test_idle_with_uart_error_or_delayed_full_lap(self):
        for dma_lapped in (0,1):
            self.h.host_reset(); self.debug()
            self.receive(b'damaged',False)
            self.h.host_idle_fault(dma_lapped); self.h.host_run()
            self.assertEqual(self.finish(),b'')
            self.assertEqual((self.stats().rxDrops,self.stats().errors),(1,1))
            self.receive(b'ok'); self.assertEqual(self.finish(),b'ok')

    def test_debug_congestion_never_blocks_echo_or_control(self):
        data = bytes(range(256)) * 2
        for _ in range(20):
            self.receive(data); self.assertEqual(self.finish(), data)
        self.assertGreater(self.h.host_logdrops(), 0)
        self.assertEqual(self.stats().txDrops, 0)
        self.debug(); self.command(b'IAP VERSION\n')
        self.assertIn(b'APP VERSION 1', self.debug())
        self.h.host_tick(100); self.assertIn(b'logdrop=', self.debug())

    def test_100_frames_at_250ms_intervals(self):
        for n in range(100):
            data = bytes((i+n) % 256 for i in range(512))
            self.receive(data); self.assertEqual(self.finish(), data)
            self.debug(); self.h.host_tick(25); self.debug()
        s = self.stats()
        self.assertEqual((s.rxFrames, s.txFrames, s.rxBytes, s.txBytes), (100,100,51200,51200))
        self.assertEqual((s.rxDrops,s.txDrops,s.errors), (0,0,0))

    def test_boot_waits_for_rs485_and_debug_uart_tc(self):
        self.receive(b'pending')
        self.command(b'IAP BOOT\n'); self.h.host_tick(2)
        self.assertEqual(self.h.host_resets(), 0)
        self.assertNotIn(b'IAP BOOTING', self.debug())
        self.assertEqual(self.finish(), b'pending')
        self.assertEqual(self.h.host_resets(), 0)
        self.assertEqual(self.debug(), b'IAP BOOTING\r\n')
        self.assertEqual(self.h.host_resets(), 0)
        self.h.host_tick(1); self.assertEqual(self.h.host_resets(), 1)

    def test_boot_timeout_resumes_heartbeat_and_receive(self):
        self.receive(b'stalled'); self.command(b'IAP BOOT\n')
        self.h.host_tick(101)
        self.assertEqual(self.h.host_resets(), 0)
        self.assertIn(b'IAP ERROR 3', self.debug())
        self.finish(); self.h.host_tick(2)
        self.receive(b'after'); self.assertEqual(self.finish(), b'after')
        self.h.host_tick(100); self.assertIn(b'heartbeat:', self.debug())


if __name__ == '__main__': unittest.main()
