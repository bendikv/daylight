#!/usr/bin/env python3
"""Build the 16 MiB VIEWESMART EMO-Dot 1.8. Never flash or publish."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile

from build import ROOT, prepare_wamr

BOARD = ROOT / "boards/emodot"


def prepare(stage, wamr):
    stage.mkdir(parents=True, exist_ok=True)
    if " " in str(stage.resolve()):
        raise ValueError("Use a staging directory without spaces")
    marker = stage / ".daylight-emodot"
    if not marker.exists() and any(stage.iterdir()):
        raise ValueError("Use an empty build directory")
    marker.touch()
    shutil.copy2(ROOT / "CMakeLists.txt", stage)
    for name in ("platformio.ini", "partitions.csv"):
        shutil.copy2(BOARD / name, stage)
    defaults = (ROOT / "sdkconfig.defaults").read_text().splitlines()
    skip = ("CONFIG_SPIRAM_MODE_", "CONFIG_SPIRAM_SPEED_", "CONFIG_SPIRAM_IGNORE_NOTFOUND",
            "CONFIG_BSP_", "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE",
            "CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT", "CONFIG_COMPILER_OPTIMIZATION_CHECKS_SILENT",
            "CONFIG_LOG_DEFAULT_LEVEL_ERROR", "CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT", "CONFIG_MBEDTLS_TLS_CLIENT_ONLY")
    defaults = [s for s in defaults if not s.startswith(skip)]
    defaults += ["CONFIG_PARTITION_TABLE_CUSTOM=y", 'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"',
                 "CONFIG_SPIRAM_MODE_OCT=y", "CONFIG_SPIRAM_SPEED_80M=y",
                 "CONFIG_SPIRAM_IGNORE_NOTFOUND=n", "CONFIG_CODEC_ES8311_SUPPORT=y",
                 "CONFIG_CODEC_ES7210_SUPPORT=y", "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=n"]
    (stage / "sdkconfig.defaults").write_text("\n".join(defaults) + "\n")
    dst = stage / "main"
    dst.mkdir(exist_ok=True)
    sources = {p.name: p for p in (ROOT / "main").iterdir() if p.is_file()}
    for name in ("board.c", "core_touch.c"):
        del sources[name]
    sources.update({p.name: p for p in BOARD.iterdir() if p.suffix in (".c", ".h", ".yml", ".projbuild")})
    for file in dst.glob("*.c"):
        if file.name not in sources:
            file.unlink()
    for name, path in sources.items():
        shutil.copy2(path, dst / name)
    prepare_wamr(stage, wamr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, help="Reuse a dedicated build directory")
    parser.add_argument("--wamr", type=Path, help="Existing checkout at the locked revision")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="daylight-emo-") as tmp:
        stage = (args.stage or Path(tmp)).resolve()
        prepare(stage, args.wamr)
        subprocess.run(["pio", "run", "-d", str(stage)], check=True)
        build = stage / ".pio/build/emodot"
        out = ROOT / "dist/emodot"
        out.mkdir(parents=True, exist_ok=True)
        if "0x620000 " not in (build/"app-flash_args").read_text():
            raise ValueError("ESP-IDF did not select the EMO-Dot partition layout")
        app = (build / "firmware.bin").read_bytes()
        if app[80:112].split(b"\0")[0] != b"daylight_emodot" or len(app) > 0x300000:
            raise ValueError("Unexpected EMO-Dot app image")
        files = {"daylight-emodot.bin": app, "partitions.bin": (build / "partitions.bin").read_bytes()}
        for name, data in files.items():
            (out / name).write_bytes(data)
        sums = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in files.items())
        (out / "SHA256SUMS").write_text(sums)
        print(sums, end="")


if __name__ == "__main__":
    main()
