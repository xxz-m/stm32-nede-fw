"""构建后回填原生 AXF/ELF 元数据，并生成仅 App BIN、IAP 和 SWD HEX。"""
import argparse
import importlib.util
from pathlib import Path
import struct
import sys
from elf_image import ElfImage, intel_hex, APP_BASE, META_BASE

ROOT = Path(__file__).resolve().parents[2]


def packer():
    # 只复用构建期格式工具，不跨固件链接函数/变量。
    path = ROOT.parent / "bootloadr/App/tools/iap.py"
    sys.path.insert(0, str(path.parent))
    spec = importlib.util.spec_from_file_location("boot_iap_format", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def process(path, layout="iap"):
    raw = path.read_bytes()
    elf = ElfImage(raw,layout)
    if layout == "standalone":
        binary=elf.app_bytes(); version=elf.version()
        if any(s[1]==1 and s[3]==META_BASE and s[5]==36 for s in elf.sections):
            raise ValueError("Standalone must not contain IAP metadata")
        path.with_suffix(".bin").write_bytes(binary)
        path.with_suffix(".hex").write_text(intel_hex([(elf.base,binary)]),encoding="ascii")
        path.with_suffix(".iap").unlink(missing_ok=True)
        print(f"Standalone App {len(binary)}/{elf.end - elf.base} B; base=0x08000000; version {version}; config pages reserved")
        return binary,b""
    binary, version, offset = elf.app_bytes(), elf.version(), elf.metadata_offset()
    package = packer().pack(binary, version)
    metadata = package[:32] + struct.pack("<I", 0xA55A3CC3)
    changed = bytearray(raw)
    changed[offset:offset+36] = metadata
    check = ElfImage(changed)
    if check.app_bytes() != binary or check.version() != version:
        raise RuntimeError("Metadata patch changed App or symbols")
    # 所有检查通过后才原子替换，避免中断后遗留半个下载文件。
    temporary = path.with_suffix(path.suffix + ".pending")
    temporary.write_bytes(changed)
    temporary.replace(path)
    path.with_suffix(".bin").write_bytes(binary)
    path.with_suffix(".iap").write_bytes(package)
    path.with_suffix(".hex").write_text(intel_hex([(APP_BASE, binary), (META_BASE, metadata)]), encoding="ascii")
    print(f"App {len(binary)}/48128 B; metadata 36 B; version {version}; AXF symbols preserved")
    return binary, metadata


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--axf", type=Path, required=True)
    parser.add_argument("--layout", choices=("standalone","iap"), default="standalone")
    args = parser.parse_args()
    process(args.axf.resolve(),args.layout)
