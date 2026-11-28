"""Compile and run the portable C++ tests; set CXX to choose a compiler."""
import os
from pathlib import Path
import shutil
import subprocess

root = Path(__file__).resolve().parents[1]
compiler = os.environ.get("CXX") or shutil.which("g++")
if not compiler:
    local = root / ".pio-host" / "tools" / "toolchain-gccmingw32" / "bin" / "g++.exe"
    if local.exists():
        compiler = str(local)
if not compiler:
    raise SystemExit("Install a C++ compiler or set CXX to its executable path.")
build = root / ".test-build"
build.mkdir(exist_ok=True)
env = dict(os.environ)
env["PATH"] = str(Path(compiler).parent) + os.pathsep + env.get("PATH", "")
for source in sorted((root / "tests").glob("*_test.cpp")):
    executable = build / (source.stem + (".exe" if os.name == "nt" else ""))
    subprocess.run([compiler, "-std=c++11", "-D__STDC_FORMAT_MACROS", "-D__USE_MINGW_ANSI_STDIO=1",
                    "-Wall", "-Wextra", "-pedantic", "-Itests/stubs",
                    str(source.relative_to(root)), "-o", str(executable)], cwd=root, env=env, check=True)
    subprocess.run([str(executable)], cwd=root, env=env, check=True)
