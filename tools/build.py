#!/usr/bin/env python3
"""Build the locked firmware and package installable images. Requires PlatformIO and esptool v5."""
import argparse
import hashlib
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOARD = "m5stack-cores3"


WAMR_COMMIT = "8c18e3f68b16c4bcaf05996b2636f6ed2b4cf629"

def prepare_wamr(stage: Path, source: Path | None = None) -> None:
    """Use a shallow verified checkout to avoid downloading the complete Git history."""
    if source is None:
        source = stage / "upstream-wamr"
        subprocess.run(["git", "clone", "--quiet", "--depth", "1", "--branch", "WAMR-2.4.4",
                        "https://github.com/bytecodealliance/wasm-micro-runtime.git", str(source)], check=True)
    source = source.resolve()
    revision = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    if revision != WAMR_COMMIT:
        raise ValueError("WAMR source revision differs from the release lock")
    subprocess.run(["git", "-C", str(source), "diff", "--quiet", "HEAD", "--"], check=True)
    local = stage / "third_party/wasm-micro-runtime"
    local.mkdir(parents=True, exist_ok=True)
    for directory in ("core", "build-scripts"):
        shutil.copytree(source / directory, local / directory, dirs_exist_ok=True)
    for filename in ("CMakeLists.txt", "idf_component.yml", "LICENSE"):
        shutil.copy2(source / filename, local / filename)
    manifest = stage / "main/idf_component.yml"
    original = manifest.read_text().split("  wasm-micro-runtime:")[0]
    import json
    manifest.write_text(original + "  wasm-micro-runtime:\n    override_path: " + json.dumps(str(local)) + "\n")


def package(build: Path) -> None:
    out = ROOT / "dist"
    out.mkdir(exist_ok=True)
    # Offsets match partitions.csv and the ESP32-S3 bootloader layout.
    subprocess.run([
        "esptool", "--chip", "esp32s3", "merge-bin", "--output", str(out / "daylight-cores3.bin"),
        "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "16MB",
        "0x0", str(build / "bootloader.bin"), "0x8000", str(build / "partitions.bin"),
        "0x10000", str(build / "firmware.bin"),
        # A blank choice of copy: the first one starts.
        "0x4f0000", str(build / "ota_data_initial.bin"),
    ], check=True)
    shutil.copyfile(build / "firmware.bin", out / "daylight-app.bin")
    images = sorted(out.glob("daylight-*.bin"))
    (out / "SHA256SUMS").write_text("".join(
        f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in images
    ))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package-build", type=Path, help="Package an existing PlatformIO environment build directory")
    args = parser.parse_args()
    if args.package_build:
        package(args.package_build)
        return
    # Some ESP-IDF build tools require paths without spaces; the source directory can be anywhere.
    with tempfile.TemporaryDirectory(prefix="daylight-") as stage_name:
        stage = Path(stage_name)
        for name in ("platformio.ini", "sdkconfig.defaults", "partitions.csv", "CMakeLists.txt", "dependencies.lock"):
            shutil.copy2(ROOT / name, stage / name)
        shutil.copytree(ROOT / "main", stage / "main")
        prepare_wamr(stage)
        subprocess.run(["pio", "run", "-d", str(stage)], check=True)
        package(stage / ".pio" / "build" / BOARD)


if __name__ == "__main__":
    main()
