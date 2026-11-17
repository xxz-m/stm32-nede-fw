"""幂等恢复 App 的 QV 分组、宏、链接、后处理和生成代码 USER CODE 接线。"""
from pathlib import Path
import re
import xml.etree.ElementTree as ET
ROOT = Path(__file__).resolve().parents[2]


def write_if_changed(path, data):
    if not path.exists() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return True
    return False


def user_hook(path, marker, content):
    text = path.read_text(encoding="utf-8-sig")
    pattern = rf"(/\* USER CODE BEGIN {re.escape(marker)} \*/).*?(/\* USER CODE END {re.escape(marker)} \*/)"
    match = re.search(pattern, text, re.S)
    if not match:
        raise RuntimeError(f"Missing USER CODE {marker} in {path}")
    old = match[0]
    if content.strip() not in match[0]:
        text = text.replace(old, match[1] + "\n" + content + "\n  " + match[2], 1)
        write_if_changed(path, text.replace("\n", "\r\n").encode("utf-8"))


def main():
    project = ROOT / "MDK-ARM/app.uvprojx"
    workspace = project.parent / "project.uvmpw"
    if not workspace.exists(): workspace.touch()
    original = project.read_bytes()
    text = original.decode("utf-8-sig").replace("\r\n", "\n")
    # CubeMX CLI 在此安装环境可能重复生成 User 组且把绝对路径拼进相对路径。
    text = re.sub(r"\s*<Group>\s*<GroupName>Application/User[^<]*</GroupName>.*?</Group>", "", text, flags=re.S)
    for name, value in {"uAC6":"1", "Optim":"7", "useUlib":"1", "umfTarg":"0", "useFile":"1",
                        "ScatterFile":"../App/bsp/app_standalone_memory.sct", "CreateHexFile":"0"}.items():
        text = re.sub(rf"<{name}>.*?</{name}>", f"<{name}>{value}</{name}>", text)
    text = re.sub(r"<Define>USE_HAL_DRIVER[^<]*</Define>", "<Define>USE_HAL_DRIVER,STM32F103xB,QV_PRJ</Define>", text)
    # Target 页同步显示真实 App 链接边界；设备原生容量仍由 Device/Cpu 描述。
    for region, address, size in (("IROM", "0x08000000", "0xF800"),
                                  ("OCR_RVCT4", "0x08000000", "0xF800"),
                                  ("OCR_RVCT5", "0x0", "0x0")):
        pattern = rf"(<{region}>.*?<StartAddress>).*?(</StartAddress>.*?<Size>).*?(</Size>.*?</{region}>)"
        text = re.sub(pattern, lambda m: m[1]+address+m[2]+size+m[3], text, flags=re.S)
    text = re.sub(r"<hadIROM2>.*?</hadIROM2>", "<hadIROM2>0</hadIROM2>", text)
    # Keil 原生下载 AXF；后处理完成前不得报告构建成功。
    command = 'python "../App/tools/post_build.py" --axf "#L" --layout standalone'
    after = f'''<AfterMake>
            <RunUserProg1>1</RunUserProg1><RunUserProg2>0</RunUserProg2>
            <UserProg1Name>{command}</UserProg1Name><UserProg2Name></UserProg2Name>
            <UserProg1Dos16Mode>0</UserProg1Dos16Mode><UserProg2Dos16Mode>0</UserProg2Dos16Mode>
            <nStopA1X>2</nStopA1X><nStopA2X>0</nStopA2X>
          </AfterMake>'''
    text = re.sub(r"<AfterMake>.*?</AfterMake>", lambda _: after, text, flags=re.S)
    text = re.sub(r"(<LDads>.*?<Misc>).*?(</Misc>)", r"\g<1>\2", text, flags=re.S)
    folders = [ROOT / "Core/Inc", ROOT / "Drivers/STM32F1xx_HAL_Driver/Inc", ROOT / "Drivers/STM32F1xx_HAL_Driver/Inc/Legacy",
               ROOT / "Drivers/CMSIS/Device/ST/STM32F1xx/Include", ROOT / "Drivers/CMSIS/Include"]
    folders += [p for base in (ROOT / "App", ROOT / "Qpc") for p in base.rglob("*")
                if p.is_dir() and "tools" not in p.relative_to(ROOT).parts and any(p.glob("*.h"))]
    paths = ";".join("../" + p.relative_to(ROOT).as_posix() for p in sorted(set(folders)))
    text = re.sub(r"(<Cads>.*?<IncludePath>).*?(</IncludePath>)", lambda m: m[1]+paths+m[2], text, count=1, flags=re.S)
    definitions = {"Application/User/Core": sorted(p for p in (ROOT/"Core/Src").glob("*.c") if p.name != "system_stm32f1xx.c"),
                   **{name: sorted((ROOT/"App"/layer).rglob("*.c")) for layer,name in
                      (("app","App"),("app_command","Command"),("service","Service"),
                       ("driver","Driver"),("component","Component"),("bsp","BSP")) if (ROOT/"App"/layer).is_dir()},
                   "QP/C/platform": sorted(p for p in (ROOT/"Qpc/platform/src").glob("*.c") if not p.name.startswith(("qk", "qxk"))),
                   "QP/C/port": sorted((ROOT/"Qpc/port/qv/src").glob("*.c"))}
    groups = []
    for name, files in definitions.items():
        text = re.sub(r"\s*<Group>\s*<GroupName>"+re.escape(name)+r"</GroupName>.*?</Group>", "", text, flags=re.S)
        items = []
        for file in files:
            items.append(f"            <File><FileName>{file.name}</FileName><FileType>1</FileType><FilePath>../{file.relative_to(ROOT).as_posix()}</FilePath></File>")
        groups.append(f"        <Group><GroupName>{name}</GroupName><Files>\n"+"\n".join(items)+"\n        </Files></Group>")
    text = re.sub(r"\s*</Groups>", "\n"+"\n".join(groups)+"\n      </Groups>", text)
    tree = ET.fromstring(text)
    missing = [p.text for p in tree.findall(".//FilePath") if not (project.parent / p.text).is_file()]
    if missing: raise RuntimeError(f"Missing source files: {missing}")
    changed = write_if_changed(project, text.replace("\n", "\r\n").encode("utf-8"))
    user_hook(ROOT/"Core/Src/main.c", "Includes", '#include "qpc.h"\n#include "bsp.h"\n#include "app.h"')
    user_hook(ROOT/"Core/Src/main.c", "1", '  BSP_vectorInit();')
    user_hook(ROOT/"Core/Src/main.c", "2", '  QF_init();\n  BSP_init();\n  App_start();\n  (void)QF_run();')
    user_hook(ROOT/"Core/Src/stm32f1xx_it.c", "Includes", '#include "qpc.h"\n#include "bsp.h"')
    user_hook(ROOT/"Core/Src/stm32f1xx_it.c", "SysTick_IRQn 1", '  QF_TICK_X(0U, (void *)0);')
    user_hook(ROOT/"Core/Src/stm32f1xx_it.c", "USART2_IRQn 0", '  BSP_rs485IdleIRQ();')
    user_hook(ROOT/"Core/Src/stm32f1xx_it.c", "DMA1_Channel6_IRQn 0", '  BSP_rs485DmaRxIRQ();')
    for base in (ROOT/"App", ROOT/"Core"):
        for path in base.rglob("*"):
            if path.suffix in (".c", ".h", ".ps1"):
                data = path.read_bytes(); content = data.decode("utf-8-sig")
                if any(ord(c) > 127 for c in content) and not data.startswith(b"\xef\xbb\xbf"):
                    path.write_bytes(b"\xef\xbb\xbf" + content.encode("utf-8"))
    print(f"Keil {'updated' if changed else 'unchanged'}; sources={len(tree.findall('.//FilePath'))}; missing=0")


if __name__ == "__main__": main()
