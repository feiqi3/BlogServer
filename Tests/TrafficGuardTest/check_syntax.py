import json
import pathlib
import shlex
import subprocess
root = pathlib.Path(__file__).resolve().parents[2]
commands = json.loads((root / "build-linux/compile_commands.json").read_text())
for suffix in ["/Service/TrafficGuard.cpp", "/DAO/DataBaseOperation.cpp",
               "/Controller/FrontGroundController.cpp", "/Service/Index.cpp"]:
    entry = next(item for item in commands if item["file"].endswith(suffix))
    args = shlex.split(entry["command"])
    index = args.index("-o")
    del args[index:index + 2]
    args.remove("-c")
    print("CHECK", suffix, flush=True)
    subprocess.run(args + ["-fsyntax-only"], cwd=entry["directory"], check=True)
