"""编译真实 C 安装与 YMODEM 模拟库，再运行 Python 协议及故障注入测试。"""
import os
import shutil
import subprocess
import sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]


def main():
    compiler = os.environ.get("IAP_HOST_CC") or shutil.which("gcc")
    if not compiler:
        raise RuntimeError("Set IAP_HOST_CC to native MinGW gcc.exe")
    out = ROOT / "build/tests"
    out.mkdir(parents=True, exist_ok=True)
    dll = out / "iap_host.dll"
    cmd = [compiler, "-shared", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror",
           "-Wno-pointer-to-int-cast", "-Wno-int-to-pointer-cast", "-DSTM32F103xB", "-DUSE_HAL_DRIVER"]
    for folder in ["App/app", "App/bsp", "App/service", "Core/Inc", "Drivers/STM32F1xx_HAL_Driver/Inc",
                   "Drivers/CMSIS/Device/ST/STM32F1xx/Include", "Drivers/CMSIS/Include"]:
        cmd.append("-I" + str(ROOT / folder))
    cmd += [str(ROOT / "tests/test_storage.c"), "-o", str(dll)]
    env = os.environ.copy()
    env["PATH"] = str(Path(compiler).parent) + os.pathsep + env.get("PATH", "")
    env["IAP_HOST_DLL"] = str(dll)
    env["PYTHONUTF8"] = "1"
    subprocess.run(cmd, cwd=ROOT, env=env, check=True)
    subprocess.run([sys.executable, "-m", "unittest", "discover", "-s", "tests",
                    "-p", "test_host.py", "-v"], cwd=ROOT, env=env, check=True)


if __name__ == "__main__":
    main()
