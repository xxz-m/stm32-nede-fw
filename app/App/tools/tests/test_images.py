"""用既有 Bootloader 的真实安装/校验 C 逻辑验证构建镜像。"""
import contextlib
import ctypes as C
import io
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
from elf_image import ElfImage, APP_BASE, META_BASE
from post_build import process, packer, ROOT
sys.path.insert(0, str(ROOT.parent/'bootloadr/App/tools'))
import iap
import ymodem_host as ym


def artifacts():
    paths = [ROOT/'build/app_iap/app_iap.axf', ROOT/'build/gcc/app_iap/app_iap.elf']
    for p in paths:
        if not p.is_file(): raise RuntimeError(f'Build AC6 and GCC first: {p}')
    return paths


class Images(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.boot = C.CDLL(os.environ['BOOT_IMAGE_DLL'])
        cls.boot.host_load_swd.argtypes = [C.c_char_p, C.c_uint32, C.c_char_p]
        cls.boot.host_feed.argtypes = [C.c_char_p, C.c_uint32]
        cls.boot.host_copy.argtypes = [C.c_uint32, C.c_void_p, C.c_uint32]
        cls.boot.host_corrupt.argtypes = [C.c_uint32]

    def output(self):
        buf = C.create_string_buffer(65536)
        n = self.boot.host_output(buf); return buf.raw[:n]

    def feed(self, data):
        self.boot.host_feed(data, len(data)); return self.output()

    def test_default_standalone_vector_and_no_iap_metadata(self):
        for path in (ROOT/'MDK-ARM/app/app.axf',ROOT/'build/gcc/app/app.elf'):
            with self.subTest(path=path):
                elf=ElfImage(path.read_bytes(),'standalone'); binary=elf.app_bytes()
                sp,reset=struct.unpack_from('<II',binary)
                self.assertTrue(0x20000000 < sp <= 0x20005000)
                self.assertTrue(0x08000008 <= (reset&~1) < 0x08000000+len(binary))
                self.assertTrue(reset&1)
                self.assertEqual(binary,path.with_suffix('.bin').read_bytes())
                self.assertFalse(path.with_suffix('.iap').exists())
                self.assertLessEqual(len(binary), 62 * 1024)
                with self.assertRaises(ValueError): elf.metadata_offset()

    def test_swd_bootloader_accepts_payload_and_metadata(self):
        for path in artifacts():
            with self.subTest(path=path):
                elf = ElfImage(path.read_bytes()); binary = elf.app_bytes()
                metadata = elf.slice(elf.metadata_offset(), 36)
                self.boot.host_reset(1, 1); self.output()
                self.boot.host_load_swd(binary, len(binary), metadata)
                self.assertTrue(self.boot.host_valid()); self.assertTrue(self.boot.host_boot_intact())
                self.assertEqual(binary, path.with_suffix('.bin').read_bytes())
                self.assertEqual(packer().unpack(path.with_suffix('.iap').read_bytes())[1:], (binary, elf.version()))
                for address in (APP_BASE+100, META_BASE+20, META_BASE+32):
                    self.boot.host_corrupt(address); self.assertFalse(self.boot.host_valid())
                    self.boot.host_corrupt(address); self.assertTrue(self.boot.host_valid())

    def test_real_ymodem_install_generated_packages(self):
        for path in artifacts():
            with self.subTest(path=path):
                package = path.with_suffix('.iap').read_bytes()
                self.boot.host_reset(1, 1); self.output()
                request = iap.control_frame(0xFF, iap.RECEIVE)
                reply = iap.control_frame(0xFF, iap.RECEIVE, bytes([0]))
                self.assertEqual(self.feed(request), reply + b'C')
                head = b'app.iap\0' + str(len(package)).encode() + b'\0'
                self.assertEqual(self.feed(ym.packet(0,head.ljust(128,b'\0'))), bytes([ym.ACK,ym.C]))
                for n, offset in enumerate(range(0,len(package),1024),1):
                    self.assertEqual(self.feed(ym.packet(n&255,package[offset:offset+1024].ljust(1024,b'\x1a'))), bytes([ym.ACK]))
                    self.assertFalse(self.boot.host_valid())
                self.assertEqual(self.feed(bytes([ym.EOT])), bytes([ym.NAK]))
                self.assertEqual(self.feed(bytes([ym.EOT])), bytes([ym.ACK,ym.C]))
                self.assertEqual(self.feed(ym.packet(0,bytes(128))), bytes([ym.ACK]))
                self.assertTrue(self.boot.host_valid()); self.assertTrue(self.boot.host_boot_intact())

    def test_metadata_patch_only_36_bytes_and_preserves_symbols(self):
        for path in artifacts():
            raw = bytearray(path.read_bytes()); original = ElfImage(raw)
            off = original.metadata_offset(); raw[off:off+36] = b'\xff'*36
            with tempfile.TemporaryDirectory() as temp:
                target = Path(temp)/'app.axf'; target.write_bytes(raw)
                with contextlib.redirect_stdout(io.StringIO()): process(target)
                result = target.read_bytes()
                self.assertEqual(raw[:off],result[:off]); self.assertEqual(raw[off+36:],result[off+36:])
                elf = ElfImage(result)
                self.assertEqual(elf.app_bytes(), original.app_bytes()); self.assertEqual(elf.version(),1)
                with contextlib.redirect_stdout(io.StringIO()): process(target)
                self.assertEqual(result,target.read_bytes())

    def test_hex_exactly_matches_app_and_metadata(self):
        for path in artifacts():
            mapped, upper = {}, 0
            for line in path.with_suffix('.hex').read_text().splitlines():
                r = bytes.fromhex(line[1:]); self.assertEqual(sum(r)&255,0)
                size,address,kind = r[0],int.from_bytes(r[1:3],'big'),r[3]
                if kind == 4: upper = int.from_bytes(r[4:6],'big') << 16
                elif kind == 0:
                    for i,b in enumerate(r[4:4+size]):
                        a = upper+address+i; self.assertNotIn(a,mapped); mapped[a]=b
                else: self.assertEqual(kind,1)
            elf=ElfImage(path.read_bytes()); binary=elf.app_bytes()
            expected = {APP_BASE+i:b for i,b in enumerate(binary)}
            expected.update({META_BASE+i:b for i,b in enumerate(elf.slice(elf.metadata_offset(),36))})
            self.assertEqual(mapped,expected)
            self.assertLessEqual(len(binary),48128)
            self.assertLess(len(binary),META_BASE-APP_BASE)

    def test_bad_elf_tables_ranges_and_missing_metadata_rejected(self):
        raw = artifacts()[0].read_bytes(); h = struct.unpack_from('<16sHHIIIIIHHHHHH',raw)
        for data in (b'',raw[:40],raw[:h[5]+10]):
            with self.assertRaises(ValueError): ElfImage(data)
        bad = bytearray(raw)
        struct.pack_into('<I',bad,h[5]+12,0x08000000)
        with self.assertRaises(ValueError): ElfImage(bad)
        bad = bytearray(raw)
        for i in range(h[12]):
            at=h[6]+i*40
            if struct.unpack_from('<I',bad,at+12)[0] == META_BASE:
                struct.pack_into('<I',bad,at+20,32)
        with self.assertRaises(ValueError): ElfImage(bad).metadata_offset()


if __name__ == '__main__': unittest.main()
