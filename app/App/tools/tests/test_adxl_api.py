"""实际C驱动API与DMA BSP回归；寄存器响应由host_sensor模拟。"""
import ctypes as C
import os
import unittest


def word(value, flags=0):
    return (((value & 0xfffff) << 4) | flags).to_bytes(3, 'big')


class AdxlApi(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = C.CDLL(os.environ['APP_HOST_DLL'])
        for name in ('host_spi_start', 'host_spi_take', 'host_fifo', 'host_fifo_decode'):
            getattr(cls.h, name).argtypes = [C.c_void_p, C.c_uint16] + ([C.c_void_p] if name == 'host_fifo_decode' else [])
        cls.h.host_api_take.argtypes = [C.c_void_p, C.c_void_p]
        cls.h.host_temperature.argtypes = [C.c_uint16]
        cls.h.host_temperature.restype = C.c_int32

    def setUp(self):
        self.h.host_api_init()
        self.assertEqual(self.until(2), 2)

    def until(self, expected=3, limit=200):
        for _ in range(limit):
            result = self.h.host_api_step(10)
            if result:
                return result
        self.fail('API did not finish within bounded simulated time')

    def take(self):
        data = C.create_string_buffer(288); meta = (C.c_uint32 * 6)()
        code = self.h.host_api_take(data, meta)
        return code, data.raw[:meta[0]], list(meta)

    def request(self, kind, a=0, b=0, c=0):
        self.assertEqual(self.h.host_api_request(kind, a, b, c), 0)
        self.assertEqual(self.until(), 3)
        return self.take()

    def test_range_filter_and_live_hpf_preserve_other_fields(self):
        self.assertEqual(self.request(1, 3)[0], 0)
        self.assertEqual(self.h.host_sensor_reg_get(0x2c), 0x83)
        self.assertEqual(self.request(2, 4, 2)[0], 0)
        self.assertEqual(self.h.host_sensor_reg_get(0x28), 0x24)
        trace = C.create_string_buffer(2048); n = self.h.host_spi_trace(trace)
        self.assertEqual(self.request(3, 6)[0], 0)
        m = self.h.host_spi_trace(trace)
        self.assertEqual(trace.raw[n:m], bytes([0x50, 0x51]))
        self.assertEqual(self.h.host_sensor_reg_get(0x28), 0x64)
        self.assertEqual(self.h.host_sensor_reg_get(0x2c), 0x83)

    def test_watermark_interrupts_activity_offsets_power_and_sync(self):
        for args in ((4, 48), (5, 0x62, 1), (6, 5, 0x1234, 7), (7, -80, 32767, -32768), (9, 2)):
            self.assertEqual(self.request(*args)[0], 0)
        values = [self.h.host_sensor_reg_get(a) for a in range(0x1e, 0x2e)]
        self.assertEqual(values[:6], [0xff, 0xb0, 0x7f, 0xff, 0x80, 0])
        self.assertEqual(values[6:10], [5, 0x12, 0x34, 7])
        self.assertEqual(values[11:15], [48, 0x62, 2, 0xc1])
        self.assertEqual(self.request(8, 1, 0, 0)[0], 0)
        self.assertEqual(self.h.host_sensor_reg_get(0x2d), 7)
        self.assertEqual(self.h.host_api_request(11, 0, 0, 0), -3)

    def test_rejects_invalid_parameters_and_reserved_writes(self):
        for args in ((1, 0), (1, 257), (2, 11, 0), (2, 0, 7), (3, -1), (4, 0), (4, 97),
                     (6, 8, 1, 1), (6, 1, 1, 0), (9, 1), (9, 3), (10, 2),
                     (14, 0), (14, 33), (16, 8, 10), (16, 0x12, 1), (16, 0x2f, 1),
                     (17, 0, 1), (17, 0x2c, 4), (17, 0x28, 0x77), (17, 0x50, 1), (17, 0x2f, 0x52)):
            self.assertEqual(self.h.host_api_request(*args, *([0] * (4-len(args)))), -2, args)
        self.assertTrue(self.h.host_api_ready())
        self.assertEqual(self.request(17, 0x28, 0x27)[0], 0)
        self.assertEqual(self.h.host_sensor_reg_get(0x28), 0x27)

    def test_result_must_be_consumed_before_next_request(self):
        self.assertEqual(self.h.host_api_request(13, 0, 0, 0), 0)
        self.assertEqual(self.h.host_api_request(13, 0, 0, 0), -1)
        self.assertEqual(self.until(), 3)
        self.assertEqual(self.h.host_api_request(13, 0, 0, 0), -1)
        self.assertEqual(self.h.host_api_step(50), 0)
        self.assertEqual(self.take()[0], 0)
        self.assertEqual(self.request(13)[0], 0)

    def test_temperature_nominal_coherence_retry_and_off(self):
        self.h.host_sensor_reg(6, 7); self.h.host_sensor_reg(7, 0x5d)
        self.assertEqual(self.request(12)[1], bytes([7, 0x5d]))
        self.assertEqual(self.h.host_temperature(1885), 25000)
        self.h.host_temp_flip(1)
        self.assertEqual(self.request(12)[1], bytes([8, 0x5d]))
        self.h.host_temp_flip(-1)
        self.assertEqual(self.request(12)[0], -9)
        self.assertTrue(self.h.host_api_ready())
        self.h.host_temp_flip(0)
        self.assertEqual(self.request(8, 0, 0, 1)[0], 0)
        self.assertEqual(self.h.host_api_request(12, 0, 0, 0), -3)

    def test_sample_signed_extremes_and_selftest_control(self):
        self.h.host_sensor_xyz(-524288, 524287, -1)
        code, data, _ = self.request(11)
        self.assertEqual(code, 0)
        self.assertEqual(data, word(-524288) + word(524287) + word(-1))
        for mode in (1, 3, 0):
            self.assertEqual(self.request(10, mode)[0], 0)
            self.assertEqual(self.h.host_sensor_reg_get(0x2e), mode)

    def test_fifo_maximum_dma_burst_and_empty(self):
        data = b''.join(word(i, 1) + word(-i) + word(256000) for i in range(32))
        self.h.host_fifo(data, len(data))
        code, output, meta = self.request(14, 32)
        self.assertEqual((code, output, meta[3]), (0, data, 96))
        out = (C.c_int32 * 97)()
        self.assertEqual(self.h.host_fifo_decode(data, len(data), out), 0)
        self.assertEqual((out[0], out[94], out[95], out[96]), (32, 31, -31, 256000))
        self.assertEqual(meta[5],0)
        self.assertEqual(self.request(14, 32)[1], b'')

    def test_fifo_partial_drain_acknowledges_level_and_reports_remainder(self):
        self.assertEqual(self.request(4, 3)[0],0)
        data = (word(1,1)+word(2)+word(3))*2
        self.h.host_fifo(data,len(data))
        code, output, meta = self.request(14,1)
        self.assertEqual((code,len(output),meta[3],meta[5]),(0,9,6,3))
        self.assertEqual(self.h.host_sensor_reg_get(4)&2,2)
        code, output, meta = self.request(14,1)
        self.assertEqual(meta[5],0)
        self.assertEqual(self.h.host_sensor_reg_get(4)&2,0)

    def test_fifo_overrun_and_alignment_are_reported(self):
        data = word(10, 1) + word(20) + word(30)
        self.h.host_fifo(data, len(data)); self.h.host_sensor_reg(4, 4)
        code, output, meta = self.request(14, 32)
        self.assertEqual(code, -11); self.assertEqual(output, data); self.assertEqual(meta[2] & 4, 4)
        bad = word(999) + data + word(1, 2)
        out = (C.c_int32 * 97)()
        self.assertEqual(self.h.host_fifo_decode(bad, len(bad), out), -10)
        self.assertEqual(list(out[:4]), [1, 10, 20, 30])
        self.h.host_fifo(data[:-1] + bytes([2]), len(data))
        self.assertEqual(self.request(14, 32)[0], -10)

    def test_reset_shadow_retry_and_configuration_restore(self):
        self.assertEqual(self.request(2, 4, 2)[0], 0)
        self.h.host_reset_bad(1)
        self.assertEqual(self.request(15)[0], 0)
        self.assertEqual(self.h.host_sensor_reset_count(), 2)
        self.assertEqual(self.h.host_sensor_reg_get(0x28), 0x24)
        self.assertTrue(self.h.host_api_ready())

    def test_reset_mismatch_never_accepts_new_bad_baseline(self):
        self.h.host_reset_bad(-1)
        self.assertEqual(self.request(15)[0], -8)
        self.assertEqual(self.h.host_sensor_reset_count(), 3)
        self.assertFalse(self.h.host_api_ready())
        self.h.host_api_reinitialize()
        self.assertEqual(self.until(-1), -1)
        self.assertFalse(self.h.host_api_ready())

    def test_api_timeout_and_configuration_readback_failure(self):
        self.h.host_spi_stall(1)
        self.assertEqual(self.request(13)[0], -5)
        self.assertTrue(self.h.host_spi_cs()); self.assertFalse(self.h.host_api_ready())
        self.h.host_spi_stall(0); self.h.host_api_reinitialize(); self.assertEqual(self.until(2), 2)
        self.h.host_spi_bad_config(1)
        self.assertEqual(self.request(2, 4, 0)[0], -6)
        self.assertFalse(self.h.host_api_ready())

    def test_dma_completion_order_and_bsy_gate(self):
        self.h.host_spi_stall(1)
        for first in (0, 1):
            self.assertEqual(self.h.host_spi_start(bytes([1, 0]), 2), 1)
            out = C.create_string_buffer(2)
            self.h.host_dma_done(first)
            self.assertEqual(self.h.host_spi_take(out, 2), 0)
            self.assertFalse(self.h.host_spi_cs())
            self.h.host_spi_busy(1); self.h.host_dma_done(1-first)
            self.assertEqual(self.h.host_spi_take(out, 2), 0)
            self.h.host_spi_busy(0)
            self.assertEqual(self.h.host_spi_take(out, 2), 1)
            self.assertTrue(self.h.host_spi_cs())

    def test_identity_and_verified_config_snapshot(self):
        self.assertEqual(self.request(18)[1], bytes([0xad, 0x1d, 0xed, 1]))
        out = C.create_string_buffer(4)
        self.assertEqual(self.h.host_api_config(out), 0)
        self.assertEqual(out.raw, bytes([1, 7, 0, 96]))
        self.assertEqual(self.h.host_api_request(1, 3, 0, 0), 0)
        self.assertEqual(self.h.host_api_config(out), -1)
        self.assertEqual(self.until(), 3); self.take()
        self.assertEqual(self.h.host_api_config(out), 0)
        self.assertEqual(out.raw[0], 3)

    def test_status_does_not_fabricate_sample_and_runtime_scale_is_used(self):
        before=self.h.host_api_last_sample()
        self.assertEqual(self.request(13)[0],0)
        self.assertEqual(self.h.host_api_last_sample(),before)
        self.assertEqual(self.request(11)[0],0)
        self.assertGreater(self.h.host_api_last_sample(),before)
        out=C.create_string_buffer(192)
        self.h.host_format_range(64000,3,out)
        self.assertIn(b'mg=1000.000,0.000,0.000',out.value)

    def test_dma_error_both_channels_and_cancel(self):
        self.h.host_spi_stall(1)
        for tx in (0, 1):
            self.assertEqual(self.h.host_spi_start(bytes([1, 0]), 2), 1)
            self.h.host_dma_error(tx)
            self.assertEqual(self.h.host_spi_take(C.create_string_buffer(2), 2), -1)
            self.h.host_spi_cancel(); self.assertTrue(self.h.host_spi_cs())


if __name__ == '__main__':
    unittest.main()
