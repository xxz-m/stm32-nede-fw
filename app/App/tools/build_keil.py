"""使用 Keil Arm Compiler 6 构建独立 App，无需启动 uVision。"""
import argparse
import subprocess
from pathlib import Path
import xml.etree.ElementTree as ET
from apply_qp_to_keil import main as restore
from post_build import process

ROOT = Path(__file__).resolve().parents[2]


def run(args):
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin-dir", required=True, type=Path,
                        help="Keil_v5/ARM/ARMCLANG/bin directory")
    parser.add_argument("--iap", action="store_true", help="Explicit product IAP build at 0x08004000")
    args = parser.parse_args()
    tools = args.bin_dir
    restore()
    project = ET.parse(ROOT / "MDK-ARM/app.uvprojx")
    target = project.find("./Targets/Target")
    sources = [(ROOT / "MDK-ARM" / p.text).resolve()
               for p in target.findall("./Groups/Group/Files/File/FilePath")
               if p.text.lower().endswith(".c")]
    flags = ["--target=arm-arm-none-eabi", "-mcpu=cortex-m3", "-mthumb", "-Oz",
             "-g", "-std=c11", "-Wall", "-ffunction-sections", "-fdata-sections",
             "-DUSE_HAL_DRIVER", "-DSTM32F103xB", "-D__MICROLIB", "-DQV_PRJ"]
    flags += ["-DAPP_CFG_IAP_ENABLE="+str(int(args.iap))]
    for folder in target.findtext(".//Cads/VariousControls/IncludePath").split(";"):
        flags += ["-I" + str((ROOT / "MDK-ARM" / folder).resolve())]
    for name in [("app_iap" if args.iap else "app")]:
        out = ROOT / "build" / name
        out.mkdir(parents=True, exist_ok=True)
        objects = []
        for source in sources:
            obj = out / (source.stem + ".o")
            run([tools / "armclang.exe", *flags, "-c", source, "-o", obj])
            objects.append(obj)
        obj = out / "startup_stm32f103xb.o"
        run([tools / "armasm.exe", "--cpu", "Cortex-M3", "--apcs=interwork",
             "--pd", "__MICROLIB SETA 1", ROOT / "MDK-ARM/startup_stm32f103xb.s", "-o", obj])
        objects.append(obj)
        scatter = ROOT / ("App/bsp/app_memory.sct" if args.iap else "App/bsp/app_standalone_memory.sct")
        axf = out / (name + ".axf")
        keep = ["--keep=*.o(.app_metadata)"] if args.iap else []
        run([tools / "armlink.exe", "--cpu=Cortex-M3", "--library_type=microlib",
             "--scatter", scatter, "--entry=Reset_Handler", "--map", "--symbols",
             "--info=sizes", *keep, "--list", out / (name + ".map"), *objects, "-o", axf])
        process(axf,"iap" if args.iap else "standalone")



if __name__ == "__main__":
    main()
