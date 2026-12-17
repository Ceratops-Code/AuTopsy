"""Print the Inno Setup engine version for Ceratops without creating an installer."""

import re
import shutil
import subprocess

compiler = shutil.which("ISCC.exe")
if compiler is None:
    raise SystemExit("ISCC.exe was not found on PATH.")

# ISCC exposes the engine version during compilation. Read a
# minimal script from stdin with installer output disabled.
command = [compiler, "/O-", "-"]
script = (
    "[Setup]\n"
    "AppName=Inno Setup version probe\n"
    "AppVersion=1\n"
    "CreateAppDir=no\n"
    "Uninstallable=no\n"
    "Output=no\n"
)
result = subprocess.run(
    command, input=script, capture_output=True, text=True,
    errors="replace", timeout=10, check=False,
)
version = re.search(
    r"^Compiler engine version: Inno Setup (\d+\.\d+\.\d+)[ \t]*$",
    result.stdout, re.MULTILINE,
)
if result.returncode or version is None:
    raise SystemExit(
        f"Cannot read the Inno Setup version. {command!r} exited {result.returncode}.\n"
        f"stdout:\n{result.stdout or '(empty)'}\n"
        f"stderr:\n{result.stderr or '(empty)'}"
    )
print(version[1])
