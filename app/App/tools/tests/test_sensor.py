"""真实SPI字节引擎、器件驱动、Sensor AO和USART2 DMA的链路验证。"""
import ctypes as C
import os
import unittest


class Sensor(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h=C.CDLL(os.environ['APP_SENSOR_HOST_DLL'])
        cls.h.host_decode.argtypes=[C.c_char_p]; cls.h.host_decode.restype=C.c_int32
        cls.h.host_microg.argtypes=[C.c_int32,C.c_uint8]; cls.h.host_microg.restype=C.c_int32

    def setUp(self):
        self.h.host_reset(); self.h.host_sensor_present(1)
        self.h.host_sensor_xyz(0,-1,256000)

    def output(self):
        for _ in range(16):
            if not self.h.host_tx_busy(): break
            self.h.host_tc(); self.h.host_run()
        buf=C.create_string_buffer(262144); n=self.h.host_rs485_output(buf); return buf.raw[:n]

    def test_identity_config_and_signed_three_axes(self):
        self.h.host_tick(20); output=self.output()
        self.assertIn(b'ADXL355 READY id=AD,1D,ED rev=1 range=2g odr_code=7',output)
        self.assertIn(b'raw=0,-1,256000 mg=0.000,-0.004,1000.000',output)
        self.assertTrue(self.h.host_spi_cs())
        trace=C.create_string_buffer(512); n=self.h.host_spi_trace(trace)
        self.assertIn(bytes([0x01]),trace.raw[:n]); self.assertIn(bytes([0x11]),trace.raw[:n])
        self.assertNotIn(bytes([0x5E]),trace.raw[:n], 'Must not issue software reset with Rev.D erratum')

    def test_drdy_event_starts_dma_without_waiting_for_tick(self):
        self.h.host_tick(20); self.output()
        trace=C.create_string_buffer(512); before=self.h.host_spi_trace(trace)
        self.h.host_sensor_event(); self.h.host_run()
        after=self.h.host_spi_trace(trace)
        self.assertEqual(trace.raw[before:after],bytes([0x11]))

    def test_twos_complement_extremes_and_scaling(self):
        for raw in (0,1,-1,524287,-524288,256000,-256000):
            packed=((raw&0xFFFFF)<<4 | 0xF).to_bytes(3,'big')
            self.assertEqual(self.h.host_decode(packed),raw)
        self.assertEqual(self.h.host_microg(256000,1),1000000)
        self.assertEqual(self.h.host_microg(-128000,2),-1000000)
        self.assertEqual(self.h.host_microg(64000,3),1000000)

    def test_missing_or_wrong_id_never_prints_measurements(self):
        for value in (0,0xFF,0xE1):
            self.h.host_reset(); self.h.host_sensor_present(1); self.h.host_sensor_reg(2,value)
            self.h.host_tick(20); output=self.output()
            self.assertIn(b'ADXL355 ERROR code=2',output)
            self.assertNotIn(b'raw=',output)

    def test_write_readback_failure(self):
        self.h.host_spi_bad_config(1); self.h.host_tick(20)
        output=self.output(); self.assertIn(b'ADXL355 ERROR code=3',output); self.assertNotIn(b'raw=',output)

    def test_nvm_busy_is_bounded(self):
        self.h.host_sensor_reg(4,0x10); self.h.host_tick(60)
        self.assertIn(b'ADXL355 ERROR code=4',self.output())

    def test_stalled_spi_timeout_releases_cs_and_retries(self):
        self.h.host_spi_stall(1); self.h.host_tick(10)
        self.assertTrue(self.h.host_spi_cs())
        self.assertIn(b'ADXL355 ERROR code=1',self.output())
        self.h.host_spi_stall(0); self.h.host_tick(110)
        self.assertIn(b'ADXL355 READY',self.output())

    def test_uart2_output_continues_without_debug_drain(self):
        received=b''
        for _ in range(100):
            self.h.host_tick(10); received+=self.output()
        self.assertEqual(received.count(b'raw='),100)
        self.assertIn(b'mg=0.000,-0.004,1000.000',received)
        self.assertNotIn(b'ADXL355 ERROR',received)

    def test_spi_bsy_must_clear_before_releasing_cs(self):
        self.h.host_spi_busy(1); self.h.host_tick(3)
        self.assertFalse(self.h.host_spi_cs())
        self.h.host_spi_busy(0); self.h.host_tick(15)
        self.assertIn(b'ADXL355 READY',self.output())

    def test_spi_error_drops_transaction_and_recovers(self):
        self.h.host_spi_stall(1); self.h.host_tick(3)
        self.h.host_spi_error(); self.h.host_run()
        self.assertTrue(self.h.host_spi_cs())
        self.assertIn(b'ADXL355 ERROR code=1',self.output())
        self.h.host_spi_stall(0); self.h.host_tick(110)
        self.assertIn(b'ADXL355 READY',self.output())

    def test_no_drdy_reports_stale_without_repeating_old_sample(self):
        self.h.host_tick(20); self.output()
        self.h.host_sensor_drdy_disable(); self.h.host_tick(60)
        output=self.output()
        self.assertIn(b'ADXL355 ERROR code=5',output)
        self.assertNotIn(b'raw=',output)

    def test_iap_boot_pauses_sensor_before_communication_ack(self):
        self.h=C.CDLL(os.environ['APP_SENSOR_IAP_HOST_DLL'])
        self.h.host_debug_input.argtypes=[C.c_char_p,C.c_uint32]
        self.h.host_reset(); self.h.host_sensor_present(1); self.h.host_tick(20)
        self.h.host_debug_drain()
        buf=C.create_string_buffer(262144); self.h.host_debug_output(buf)
        self.h.host_debug_input(b'IAP BOOT\n',9); self.h.host_run()
        self.assertEqual(self.h.host_resets(),0)
        self.output(); self.h.host_debug_drain()
        n=self.h.host_debug_output(buf); self.assertIn(b'IAP BOOTING',buf.raw[:n])
        self.h.host_tick(1); self.assertEqual(self.h.host_resets(),1)
        self.assertFalse(self.h.host_tx_busy())


if __name__=='__main__': unittest.main()
