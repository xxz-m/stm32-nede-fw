"""兼容旧命令入口；实际实现位于 App/tools。"""
import runpy
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "App/tools"))
globals().update(runpy.run_path(str(Path(__file__).resolve().parents[1] / "App/tools/iap.py"), run_name=__name__))
