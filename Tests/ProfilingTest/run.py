"""Compatibility entrypoint; implementation lives in FeiLib."""
from pathlib import Path
import subprocess
import sys
root = Path(sys.argv[1]).resolve() / "FeiLib"
subprocess.run([sys.executable, str(root / "Tests/ProfilingTest/run.py"), str(root), str(Path(sys.argv[2]).resolve())], check=True)
