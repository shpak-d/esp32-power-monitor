"""Audit the exact Git index before committing or publishing; never print secret values."""
from pathlib import Path
import re
import subprocess

root = Path(__file__).resolve().parents[1]
paths = subprocess.check_output(["git", "diff", "--cached", "--name-only", "--diff-filter=ACMRT", "-z"], cwd=root).decode().split("\0")
paths = [p for p in paths if p]
if not paths:
    raise SystemExit("Nothing staged: stage the intended source files before auditing.")

private_values = set()
for directory in (root / "include", root / "arduino" / "PowerMonitor"):
    for config in directory.glob("config*.h"):
        for name, value in re.findall(r'constexpr\s+char\s+(\w+)\[\]\s*=\s*"([^"\r\n]*)"', config.read_text(encoding="utf-8")):
            if name in {"WIFI_SSID", "WIFI_PASSWORD", "WIFI_BACKUP_SSID", "WIFI_BACKUP_PASSWORD",
                        "TELEGRAM_BOT_TOKEN", "TELEGRAM_CHAT_ID", "PASSWORD", "ADMIN_USER_ID", "USER_CHAT_ID"} and value:
                private_values.add(value.encode())

problems = []
for name in paths:
    path = Path(name)
    if (any(part.startswith(".pio") or part in {".test-build", ".vscode", "__pycache__"} for part in path.parts)
            or (path.name.startswith("config") and path.suffix == ".h")
            or path.suffix.lower() in {".bin", ".elf", ".log", ".map", ".exe", ".key", ".pem", ".zip"}
            or path.name.startswith(".env")):
        problems.append((name, "private config or generated artifact"))
        continue
    data = subprocess.check_output(["git", "show", f":{name}"], cwd=root)
    if any(value in data for value in private_values):
        problems.append((name, "local private value found"))
    if re.search(rb'\b\d{6,12}:[A-Za-z0-9_-]{30,50}\b|-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----', data):
        problems.append((name, "credential pattern found"))
    if b"\0" in data:
        problems.append((name, "unexpected binary file"))
for name, reason in problems:
    print(f"BLOCKED: {name}: {reason}")
if problems:
    raise SystemExit(1)
print(f"Publication audit passed: {len(paths)} staged text source files; no local secrets or build artifacts.")
