#!/usr/bin/env python3
"""Package binary-only release files (no source) for the public firmware repo.

    ~/.platformio/penv/bin/python scripts/package_release.py [env ...]

Builds each env (default esp32s3) and writes to ~/.pio-ws/deye-gateway/dist/<version>/:
  <type>-<version>-factory.bin   full image at 0x0, first flash by cable / web flasher
  <type>-<version>-ota.bin       app only, upload to TRIX /admin/firmwares/new
  <type>-manifest.json           ESP Web Tools manifest for the browser flasher
  SHA256SUMS, BUILD_INFO.txt

Refuses a dirty git tree, so every published binary maps to one commit
(--allow-dirty for a local test package only).
"""
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WS = Path.home() / ".pio-ws" / "deye-gateway"
PIO = Path.home() / ".platformio" / "penv" / "bin" / "pio"
PKG = Path.home() / ".platformio" / "packages"
ESPTOOL = PKG / "tool-esptoolpy" / "esptool.py"
BOOT_APP0 = PKG / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin"

# Offsets are fixed by the Arduino build (see partitions/ota_8mb.csv).
CHIPS = {
    "esp32s3": ("esp32s3", "ESP32-S3", 0x0, "8MB"),
    "esp32": ("esp32", "ESP32", 0x1000, "4MB"),
    "heltec_v2": ("esp32", "ESP32", 0x1000, "8MB"),
}


def run(*cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True, cwd=ROOT, **kw)


def ini_value(env, key):
    text = (ROOT / "platformio.ini").read_text()
    section = re.search(rf"^\[env:{env}\](.*?)(?=^\[|\Z)", text, re.S | re.M).group(1)
    common = re.search(r"^\[env\](.*?)(?=^\[|\Z)", text, re.S | re.M).group(1)
    for body in (section, common):
        m = re.search(rf'-D{key}=\\"([^"\\]+)\\"', body)
        if m:
            return m.group(1)
    sys.exit(f"{key} not found for env {env}")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    envs = args or ["esp32s3"]
    dirty = run("git", "status", "--porcelain", capture_output=True, text=True).stdout.strip()
    if dirty and "--allow-dirty" not in sys.argv:
        sys.exit("git tree has uncommitted changes, commit first (or --allow-dirty for a test package)")
    commit = run("git", "rev-parse", "--short", "HEAD", capture_output=True, text=True).stdout.strip()
    if dirty:
        commit += "-dirty"

    version = ini_value(envs[0], "FW_VERSION")
    out = WS / "dist" / version
    out.mkdir(parents=True, exist_ok=True)
    info = [f"version {version}", f"commit {commit}"]

    for env in envs:
        chip, family, boot_at, flash_size = CHIPS[env]
        fw_type = ini_value(env, "FW_TYPE")
        run(PIO, "run", "-e", env)
        build = WS / "build" / env
        factory = out / f"{fw_type}-{version}-factory.bin"
        ota = out / f"{fw_type}-{version}-ota.bin"
        run(sys.executable, ESPTOOL, "--chip", chip, "merge_bin", "-o", factory,
            "--flash_mode", "keep", "--flash_freq", "keep", "--flash_size", flash_size,
            hex(boot_at), build / "bootloader.bin", "0x8000", build / "partitions.bin",
            "0xe000", BOOT_APP0, "0x10000", build / "firmware.bin")
        ota.write_bytes((build / "firmware.bin").read_bytes())
        manifest = {
            "name": f"TRIX Node Inverter ({fw_type})",
            "version": version,
            "new_install_prompt_erase": True,
            "builds": [{"chipFamily": family, "parts": [{"path": factory.name, "offset": 0}]}],
        }
        (out / f"{fw_type}-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
        info.append(f"{env}: type {fw_type}, chip {family}, flash {flash_size}")

    sums = [f"{sha256(f)}  {f.name}" for f in sorted(out.glob("*.bin"))]
    (out / "SHA256SUMS").write_text("\n".join(sums) + "\n")
    (out / "BUILD_INFO.txt").write_text("\n".join(info) + "\n")
    print(f"\nrelease files in {out}")
    for f in sorted(out.iterdir()):
        print(f"  {f.name}  {f.stat().st_size} bytes")


if __name__ == "__main__":
    main()
