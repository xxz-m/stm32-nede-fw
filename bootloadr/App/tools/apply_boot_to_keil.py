"""幂等恢复 Bootloader 的 App 分组、头文件路径与中文源码 BOM。"""
from pathlib import Path
import re
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]


def main():
    project = ROOT / "MDK-ARM/bootloadr.uvprojx"
    original = project.read_bytes()
    text = original.decode("utf-8-sig").replace("\r\n", "\n")
    # 只替换本工程的自研分组及原 IAP 文件项，保留厂商组和全部链接参数。
    text = re.sub(r"\s*<File>\s*<FileName>iap_(?:boot|image)\.c</FileName>.*?</File>", "", text, flags=re.S)
    text = re.sub(r"\n        <Group>\s*<GroupName>App/[^<]+</GroupName>.*?</Group>", "", text, flags=re.S)
    groups = []
    for folder in sorted((ROOT / "App").iterdir()):
        sources = sorted(folder.glob("*.c"))
        if not sources:
            continue
        items = []
        for path in sources:
            relative = "../" + path.relative_to(ROOT).as_posix()
            items.append(f"            <File>\n              <FileName>{path.name}</FileName>\n"
                         f"              <FileType>1</FileType>\n              <FilePath>{relative}</FilePath>\n            </File>")
        groups.append(f"        <Group>\n          <GroupName>App/{folder.name}</GroupName>\n          <Files>\n" +
                      "\n".join(items) + "\n          </Files>\n        </Group>")
    text = text.replace("      </Groups>", "\n".join(groups) + "\n      </Groups>")
    paths = ["../Core/Inc", "../Drivers/STM32F1xx_HAL_Driver/Inc", "../Drivers/STM32F1xx_HAL_Driver/Inc/Legacy",
             "../Drivers/CMSIS/Device/ST/STM32F1xx/Include", "../Drivers/CMSIS/Include"]
    paths += ["../" + p.relative_to(ROOT).as_posix() for p in sorted((ROOT / "App").rglob("*"))
              if p.is_dir() and any(p.glob("*.h"))]
    text = re.sub(r"(<Cads>.*?<IncludePath>).*?(</IncludePath>)",
                  lambda m: m[1] + ";".join(paths) + m[2], text, count=1, flags=re.S)
    text = re.sub(r"<uAC6>.*?</uAC6>", "<uAC6>1</uAC6>", text)
    # AC6 的选项 7 对应 -Oz；16 KiB Bootloader 按体积优化，与命令行构建一致。
    text = re.sub(r"(<Cads>.*?<Optim>).*?(</Optim>)", r"\g<1>7\2", text, count=1, flags=re.S)
    # 恢复链接器实际使用的区域；IROM/IRAM 器件描述仍保留芯片标称容量。
    for region, start, size in (("OCR_RVCT4", "0x8000000", "0x4000"),
                                ("OCR_RVCT9", "0x20000000", "0x5000")):
        text = re.sub(rf"(<{region}>.*?<StartAddress>).*?(</StartAddress>\s*<Size>).*?(</Size>)",
                      lambda m: m[1] + start + m[2] + size + m[3], text, count=1, flags=re.S)
    data = text.replace("\n", "\r\n").encode("utf-8")
    tree = ET.fromstring(data)
    if len(tree.findall("./Targets/Target")) != 1:
        raise RuntimeError("本工程只允许一个 Bootloader 目标")
    missing = [p.text for p in tree.findall(".//FilePath") if not (project.parent / p.text).is_file()]
    if missing:
        raise RuntimeError(f"缺失文件：{missing}")
    if data != original:
        project.write_bytes(data)
        print("Keil 分组及路径已恢复")
    else:
        print("Keil 无需修改")
    for path in (ROOT / "App").rglob("*"):
        if path.suffix in (".c", ".h", ".ps1"):
            raw = path.read_bytes()
            content = raw.decode("utf-8-sig")
            if any(ord(c) > 127 for c in content) and not raw.startswith(b"\xef\xbb\xbf"):
                path.write_bytes(b"\xef\xbb\xbf" + content.encode("utf-8"))
    print(f"源码引用 {len(tree.findall('.//FilePath'))}，缺失 = {len(missing)}")


if __name__ == "__main__":
    main()
