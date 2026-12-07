#!/usr/bin/env python3
"""Stage a cumulative qualification build in an existing, space-free IDF build directory."""
import argparse
import re
import shutil
from build import prepare_wamr
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("stage", type=int, choices=range(1, 5))
parser.add_argument("destination", type=Path)
parser.add_argument("--wamr-source", type=Path, help="Verified upstream checkout for an offline build")
args = parser.parse_args()
target = args.destination.resolve()
if target == ROOT or " " in str(target):
    parser.error("Use a separate, space-free build directory")
target.mkdir(parents=True, exist_ok=True)
for filename in ("platformio.ini", "sdkconfig.defaults", "CMakeLists.txt", "partitions.csv"):
    shutil.copy2(ROOT / filename, target / filename)
shutil.copytree(ROOT / "main", target / "main", dirs_exist_ok=True)
header = target / "main/os_stage.h"
header.write_text(header.read_text().replace("DAYLIGHT_STAGE 4", f"DAYLIGHT_STAGE {args.stage}"))
cmake = target / "CMakeLists.txt"
if args.stage < 4:
    cmake.write_text(re.sub(r'set\(PROJECT_VER "[^"]+"\)', f'set(PROJECT_VER "0.{args.stage + 3}.0")', cmake.read_text()))
if args.stage < 3:
    manifest = target / "main/idf_component.yml"
    manifest.write_text(manifest.read_text().split("  wasm-micro-runtime:")[0])

elif args.wamr_source:
    prepare_wamr(target,args.wamr_source)
