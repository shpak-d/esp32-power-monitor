"""Keep the standalone Arduino IDE sketch in sync with the PlatformIO sources."""
from pathlib import Path
import shutil
import sys

root = Path(__file__).resolve().parents[1]
destination = root / "arduino" / "PowerMonitor"
sources = [root / "src" / "main.cpp", *sorted((root / "include").glob("*.h")),
           *sorted((root / "include").glob("*.h.example"))]
# Private configs belong to each build independently and must never be copied by this script.
sources = [p for p in sources if not p.name.startswith("config.") or p.name.endswith(".example")]
different = [p for p in sources if not (destination / p.name).exists()
             or p.read_bytes() != (destination / p.name).read_bytes()]
if "--check" in sys.argv:
    for source in different:
        print(f"Out of sync: {source.name}")
    raise SystemExit(bool(different))
for source in different:
    shutil.copyfile(source, destination / source.name)
print(f"Arduino sources synchronized ({len(different)} files updated).")
