"""Verify the runtime catalogue, then join it to the full --test census."""
from pathlib import Path
import argparse
import csv
import re

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("report", type=Path, nargs="?", default=root / "results/biomes/test.txt")
parser.add_argument("--out", type=Path, default=root / "LeWorld-Catalog.csv")
args = parser.parse_args()
with (root / "tools/part-dimensions.csv").open(encoding="utf-8-sig") as file:
    dimensions = list(csv.DictReader(file))
with (root / "masses.csv").open(encoding="utf-8-sig") as file:
    masses = list(csv.DictReader(file))
body = (root / "src/world.hpp").read_text("utf8").split("constexpr Part parts[]={")[1].split("};")[0]
parts = re.findall(r"\{(\d+),(\d+),(\d+),(true|false)(?:,nullptr,(\w+))?\}", body)
mass_src = (root / "src/mass.cpp").read_text("utf8")
runtime = re.findall(r'\{L"(\w+)",([\d.]+)f\}', mass_src)
text = args.report.read_text("utf-8-sig")
counts = {int(i): tuple(map(int, data)) for i, *data in re.findall(
    r"Part (\d+) (\d+)x(\d+)x(\d+) ground=(\d+) rotated=(\d+) vegetation=(\d+)", text)}
if "ERROR:" in text or not (len(counts) == len(dimensions) == len(masses) == len(runtime) == len(parts)):
    raise ValueError("Missing designs or incomplete --test report")
rows = []
for i, (entry, mass, part, runtime_part) in enumerate(zip(dimensions, masses, parts, runtime)):
    design = entry["design"]
    expected = tuple(int(entry[k]) for k in ("run", "cross", "plates"))
    size = tuple(map(int, part[:3]))
    profile = part[4] or "Classic"
    if not (size == expected == counts[i][:3] and profile == entry["profile"]
            and (part[3] == "true") == (profile in {"Classic", "Tile"})
            and int(mass["type"]) == i and runtime_part[0] == mass["reference"] == design
            and float(runtime_part[1]) == float(mass["grams"]) > 0):
        raise ValueError(f"Mismatch at type {i}, design {design}")
    w, d, h = size
    studs = 0 if profile in {"Tile", "Disc", "Wedge", "Ridge"} else d if profile == "Slope" else w*d
    base = d if profile == "Inverted" else w*d
    ground, rotated, vegetation = counts[i][3:]
    rows.append([i, design, profile, w, d, h, studs, base, mass["grams"], ground, rotated, vegetation,
                 f"https://www.bricklink.com/v2/catalog/catalogitem.page?P={design}"])
with args.out.open("w", newline="", encoding="utf-8-sig") as dest:
    writer = csv.writer(dest)
    writer.writerow(["ID", "Артикул", "Профиль", "Длина вдоль скоса", "Ширина", "Высота в пластинах",
                     "Шипов", "Позиций снизу в игре", "Масса, г", "Грунт", "Из них повёрнуты на 90 или 270",
                     "Растения при 100%", "Карточка BrickLink"])
    writer.writerows(rows)
print(f"Verified {len(rows)} parts. Missing from this world: {[r[1] for r in rows if not r[9] and not r[11]]}")
