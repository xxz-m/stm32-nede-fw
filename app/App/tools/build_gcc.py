"""使用 arm-none-eabi-gcc 构建独立 App，无需启动 IDE。"""
import re
import argparse
import shutil
import subprocess
import sys
from pathlib import Path
import xml.etree.ElementTree as ET
from apply_qp_to_keil import main as restore
from post_build import process

ROOT = Path(__file__).resolve().parents[2]


def run(args):
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True)


def startup_text():
    # 从厂商启动文件复用 IRQ 表，避免维护两份不同的向量清单。
    text = (ROOT / "MDK-ARM/startup_stm32f103xb.s").read_text(encoding="utf-8-sig")
    vectors = re.findall(r"\bDCD\s+(\w+)", text.split("__Vectors_End\r")[0]
                         if "__Vectors_End\r" in text else text)
    if not vectors or vectors[0] != "__initial_sp" or len(vectors) != 59:
        raise RuntimeError("Unexpected STM32F103xB vector table")
    lines = ["/* 中断清单取自厂商 MDK-ARM/startup_stm32f103xb.s。 */",
             ".syntax unified", ".cpu cortex-m3", ".thumb",
             '.section .isr_vector,"a",%progbits', ".global g_pfnVectors", "g_pfnVectors:"]
    lines += [f".word {'_estack' if v == '__initial_sp' else v}" for v in vectors]
    lines += ['.section .text.Reset_Handler,"ax",%progbits', ".global Reset_Handler",
              ".type Reset_Handler,%function", ".thumb_func", "Reset_Handler:",
              "bl SystemInit", "ldr r0, =_sidata", "ldr r1, =_sdata", "ldr r2, =_edata",
              "1:", "cmp r1, r2", "bcs 2f", "ldr r3, [r0], #4", "str r3, [r1], #4",
              "b 1b", "2:", "ldr r1, =_sbss", "ldr r2, =_ebss", "movs r3, #0",
              "3:", "cmp r1, r2", "bcs 4f", "str r3, [r1], #4", "b 3b", "4:",
              "bl main", "b .", ".size Reset_Handler, .-Reset_Handler",
              '.section .text.Default_Handler,"ax",%progbits', ".thumb_func",
              "Default_Handler:", "b ."]
    for v in vectors[2:]:
        if v != "0":
            lines += [f".weak {v}", f".thumb_set {v}, Default_Handler"]
    return "\n".join(lines) + "\n"


def linker_text(base, size, iap=False):
    meta = ' .app_metadata : { KEEP(*(.app_metadata)) } > META' if iap else ''
    return f"""ENTRY(Reset_Handler)
MEMORY {{ FLASH (rx) : ORIGIN = 0x{base:08X}, LENGTH = 0x{size:X}
         META (r) : ORIGIN = 0x0800FC00, LENGTH = 0x400
         RAM (xrw) : ORIGIN = 0x20000000, LENGTH = 0x5000 }}
_estack = ORIGIN(RAM) + LENGTH(RAM);
SECTIONS {{
 .isr_vector : {{ KEEP(*(.isr_vector)) }} > FLASH
 .text : {{ *(.text*) *(.rodata*) . = ALIGN(4); }} > FLASH
 .ARM.extab : {{ *(.ARM.extab*) }} > FLASH
 .ARM.exidx : {{ __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; }} > FLASH
 .data : {{ . = ALIGN(4); _sdata = .; *(.data*) . = ALIGN(4); _edata = .; }} > RAM AT > FLASH
 _sidata = LOADADDR(.data);
 .bss (NOLOAD) : {{ . = ALIGN(4); _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; }} > RAM
 {meta}
 .stack_check (NOLOAD) : {{ . = ALIGN(8); . += 0x800; }} > RAM
 /DISCARD/ : {{ *(.note*) *(.comment*) }}
}}
"""


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iap",action="store_true",help="Explicit product IAP build at 0x08004000")
    args=parser.parse_args()
    gcc = shutil.which("arm-none-eabi-gcc")
    if not gcc:
        raise RuntimeError("Put GNU Arm Embedded Toolchain / STM32CubeCLT bin on PATH")
    bin_dir = Path(gcc).parent
    suffix = ".exe" if sys.platform == "win32" else ""
    objcopy = bin_dir / ("arm-none-eabi-objcopy" + suffix)
    size_tool = bin_dir / ("arm-none-eabi-size" + suffix)
    restore()
    project = ET.parse(ROOT / "MDK-ARM/app.uvprojx")
    target = project.find("./Targets/Target")
    sources = [(ROOT / "MDK-ARM" / p.text).resolve()
               for p in target.findall("./Groups/Group/Files/File/FilePath")
               if p.text.lower().endswith(".c")]
    includes = [(ROOT / "MDK-ARM" / p).resolve()
                for p in target.findtext(".//Cads/VariousControls/IncludePath").split(";")]
    common = ["-mcpu=cortex-m3", "-mthumb", "-Os", "-g3", "-std=c11", "-Wall",
              "-ffunction-sections", "-fdata-sections", "-DUSE_HAL_DRIVER", "-DSTM32F103xB", "-DQV_PRJ"]
    common += ["-I" + str(p) for p in includes]
    common += ["-DAPP_CFG_IAP_ENABLE="+str(int(args.iap))]
    for name, base, capacity in ([("app_iap",0x08004000,0xBC00)] if args.iap else [("app",0x08000000,0xF800)]):
        out = ROOT / "build" / "gcc" / name
        out.mkdir(parents=True, exist_ok=True)
        startup = out / "startup.S"
        startup.write_text(startup_text(), encoding="utf-8")
        linker = out / "memory.ld"
        linker.write_text(linker_text(base, capacity,args.iap), encoding="utf-8")
        flags = common
        objects = []
        for source in sources + [startup]:
            obj = out / (source.stem + ".o")
            run([gcc, *flags, "-c", source, "-o", obj])
            objects.append(obj)
        elf = out / (name + ".elf")
        run([gcc, "-mcpu=cortex-m3", "-mthumb", "-nostartfiles", "--specs=nano.specs",
             "--specs=nosys.specs", "-T", linker, "-Wl,--gc-sections",
             "-Wl,-Map=" + str(out / (name + ".map")), *objects, "-o", elf])
        process(elf,"iap" if args.iap else "standalone")
        run([size_tool, elf])


if __name__ == "__main__":
    main()
