"""chip/ is the HAL's lowest layer (docs/CHIP.md): its files include ESP-IDF, the C++ library and each other, no other
module of the HAL. And it is the one place that asks for the chip's identity: no other source reads it itself."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
# Not the board's own code: tests, the simulator's ESP-IDF, examples (they show ESP-IDF's calls), builds and worktrees.
APART = {"tests", "web", "examples", "chip", "docs", "tools", ".worktrees", ".git", "managed_components", "build"}
ASKS = re.compile(r"\b(esp_read_mac|esp_efuse_mac_get_default|esp_chip_info|esp_efuse_read_field_\w+|esp_flash_read_unique_chip_id"
                  r"|esp_flash_read_id|esp_flash_get_size|esp_flash_get_physical_size|esp_psram_get_size)\s*\(")

bad = []
for path in sorted((ROOT / "chip").iterdir()):
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        include = re.match(r'\s*#\s*include\s*"([^"]+)"', line)
        if include and not include.group(1).startswith("chip/"):
            bad.append(f"{path.relative_to(ROOT)}:{number}: includes {include.group(1)}; chip/ has only ESP-IDF below it")
for path in sorted(ROOT.rglob("*")):
    parts = path.relative_to(ROOT).parts
    if parts[0] in APART or path.suffix not in {".cpp", ".h", ".c"}:
        continue
    for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        asked = ASKS.search(line.split("//")[0])
        if asked:
            bad.append(f"{path.relative_to(ROOT)}:{number}: {asked.group(1)}: ask Chip::Get() or Chip::Address (chip/chip.h)")
print("\n".join(bad) or "ok")
sys.exit(1 if bad else 0)
