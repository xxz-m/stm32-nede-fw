"""兼容旧命令入口，实际脚本位于 App/tools。"""
import runpy
from pathlib import Path
runpy.run_path(str(Path(__file__).resolve().parents[1] / "App/tools/build_keil.py"), run_name="__main__")
