"""使用 Keil Arm Compiler 6 构建 Bootloader，无需启动 uVision。"""
import argparse
import subprocess
from pathlib import Path
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]


def run(args):
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin-dir", required=True, type=Path,
                        help="Keil_v5/ARM/ARMCLANG/bin directory")
    args = parser.parse_args()
    tools = args.bin_dir
    project = ET.parse(ROOT / "MDK-ARM/bootloadr.uvprojx")
    target = project.find("./Targets/Target")
    sources = [(ROOT / "MDK-ARM" / p.text).resolve()
               for p in target.findall("./Groups/Group/Files/File/FilePath")
               if p.text.lower().endswith(".c")]
    flags = ["--target=arm-arm-none-eabi", "-mcpu=cortex-m3", "-mthumb", "-Oz",
             "-g", "-std=c11", "-Wall", "-ffunction-sections", "-fdata-sections",
             "-DUSE_HAL_DRIVER", "-DSTM32F103xB", "-D__MICROLIB"]
    for folder in target.findtext(".//Cads/VariousControls/IncludePath").split(";"):
        flags += ["-I" + str((ROOT / "MDK-ARM" / folder).resolve())]
    for name, base, capacity in [("bootloader", 0x08000000, 0x4000)]:
        out = ROOT / "build" / name
        out.mkdir(parents=True, exist_ok=True)
        objects = []
        for source in sources:
            obj = out / (source.stem + ".o")
            run([tools / "armclang.exe", *flags, "-c", source, "-o", obj])
            objects.append(obj)
        obj = out / "startup.o"
        run([tools / "armasm.exe", "--cpu", "Cortex-M3", "--apcs=interwork",
             "--pd", "__MICROLIB SETA 1", ROOT / "MDK-ARM/startup_stm32f103xb.s", "-o", obj])
        objects.append(obj)
        scatter = out / "memory.sct"
        scatter.write_text(f"""LR_IROM1 0x{base:08X} 0x{capacity:X} {{
 ER_IROM1 0x{base:08X} 0x{capacity:X} {{
  startup.o (RESET, +First)
  *(InRoot$$Sections)
  .ANY (+RO)
  .ANY (+XO)
 }}
 RW_IRAM1 0x20000000 0x5000 {{ .ANY (+RW +ZI) }}
}}
""", encoding="utf-8")
        axf = out / (name + ".axf")
        run([tools / "armlink.exe", "--cpu=Cortex-M3", "--library_type=microlib",
             "--scatter", scatter, "--entry=Reset_Handler", "--map", "--symbols",
             "--info=sizes", "--list", out / (name + ".map"), *objects, "-o", axf])
        run([tools / "fromelf.exe", "--bin", "--output", out / (name + ".bin"), axf])
        run([tools / "fromelf.exe", "--i32combined", "--output", out / (name + ".hex"), axf])


if __name__ == "__main__":
    main()
