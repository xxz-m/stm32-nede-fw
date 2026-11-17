"""编译本机 HAL 端口，运行真实 QP/AO/串口/SPI/器件驱动与镜像测试。"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
ROOT = Path(__file__).resolve().parents[2]


def main():
    gcc = os.environ.get("APP_HOST_CC") or shutil.which("gcc") or "D:/Qt/Tools/mingw1310_64/bin/gcc.exe"
    tests = ROOT / "App/tools/tests"
    output = ROOT / "build/tests"
    output.mkdir(parents=True, exist_ok=True)
    sources = [tests / "host_board.c", tests/"host_sensor.c", tests/"host_adxl_api.c",
               tests/"host_stream.c", tests/"host_device.c"]
    sources += sorted((ROOT/"App/app").glob("*.c"))
    sources += sorted((ROOT/"App/service").glob("*.c"))
    sources += sorted((ROOT/"App/driver").glob("*.c"))
    sources += [ROOT/"App/bsp"/name for name in ("bsp_uart.c", "bsp_rs485.c", "bsp_rs485_buffer.c", "bsp_spi.c")]
    sources += sorted(p for p in (ROOT/"Qpc/platform/src").glob("*.c") if not p.name.startswith(("qk", "qxk")))
    includes = [tests/"fakes", ROOT/"App/app", ROOT/"App/driver", ROOT/"App/service", ROOT/"App/bsp", ROOT/"Qpc/platform/inc", ROOT/"Qpc/port/qv/inc"]
    cmd = [gcc, "-shared", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-DQV_PRJ",
           "-DAPP_CFG_SCL3300_ENABLE=0", "-DAPP_CFG_ACCEL_ENABLE=0", "-DAPP_CFG_ACCEL_STREAM_ENABLE=0"]
    cmd += ["-I"+str(p) for p in includes]
    cmd += [str(p) for p in sources] + ["-o", str(output/"app_host.dll")]
    env = os.environ.copy(); env["PATH"] = str(Path(gcc).parent) + os.pathsep + env.get("PATH", "")
    env["APP_HOST_DLL"] = str(output/"app_host.dll"); env["PYTHONUTF8"] = "1"
    subprocess.run(cmd, check=True, env=env)
    cmd_iap = cmd[:-1] + [str(output/"app_host_iap.dll"), "-DAPP_CFG_IAP_ENABLE=1"]
    subprocess.run(cmd_iap, check=True, env=env)
    env["APP_IAP_HOST_DLL"] = str(output/"app_host_iap.dll")
    cmd_sensor=[p.replace('APP_CFG_ACCEL_ENABLE=0','APP_CFG_ACCEL_ENABLE=1') for p in cmd[:-1]] + [str(output/"app_sensor_host.dll")]
    subprocess.run(cmd_sensor,check=True,env=env)
    env["APP_SENSOR_HOST_DLL"]=str(output/"app_sensor_host.dll")
    cmd_sensor_iap=cmd_sensor[:-1]+[str(output/"app_sensor_iap_host.dll"),"-DAPP_CFG_IAP_ENABLE=1"]
    subprocess.run(cmd_sensor_iap,check=True,env=env)
    env["APP_SENSOR_IAP_HOST_DLL"]=str(output/"app_sensor_iap_host.dll")
    cmd_stream = [p.replace('APP_CFG_ACCEL_STREAM_ENABLE=0', 'APP_CFG_ACCEL_STREAM_ENABLE=1')
                  for p in cmd_sensor[:-1]] + [str(output/"app_stream_host.dll")]
    subprocess.run(cmd_stream + ["-DAPP_CFG_DEVICE_PROTOCOL=0"], check=True, env=env)
    env["APP_STREAM_HOST_DLL"] = str(output/"app_stream_host.dll")
    subprocess.run(cmd_stream[:-1] + [str(output/"app_device_host.dll")], check=True, env=env)
    env["APP_DEVICE_HOST_DLL"] = str(output/"app_device_host.dll")
    cmd_stream_iap = cmd_stream[:-1] + [str(output/"app_stream_iap_host.dll"), "-DAPP_CFG_IAP_ENABLE=1"]
    subprocess.run(cmd_stream_iap, check=True, env=env)
    env["APP_STREAM_IAP_HOST_DLL"] = str(output/"app_stream_iap_host.dll")
    boot = ROOT.parent / "bootloadr"
    cmd = [gcc, "-shared", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror",
           "-Wno-pointer-to-int-cast", "-Wno-int-to-pointer-cast", "-DSTM32F103xB", "-DUSE_HAL_DRIVER"]
    cmd += ["-I"+str(boot/p) for p in ("App/app", "App/bsp", "App/service", "Core/Inc",
            "Drivers/STM32F1xx_HAL_Driver/Inc", "Drivers/CMSIS/Device/ST/STM32F1xx/Include", "Drivers/CMSIS/Include")]
    cmd += [str(tests/"boot_image_host.c"), "-o", str(output/"boot_image_host.dll")]
    subprocess.run(cmd, check=True, env=env)
    env["BOOT_IMAGE_DLL"] = str(output/"boot_image_host.dll")
    subprocess.run([sys.executable, "-m", "unittest", "discover", "-s", str(tests), "-p", "test_*.py", "-v"], check=True, env=env)


if __name__ == "__main__": main()
