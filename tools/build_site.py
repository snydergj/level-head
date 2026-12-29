"""Builds the web flasher into site/. Run after `pio run`.
Usage: python tools/build_site.py <boot_app0.bin> <esp-web-tools dist/web folder>"""
import json, shutil, sys
from pathlib import Path

root = Path(__file__).resolve().parent.parent
boot_app0, tools = map(Path, sys.argv[1:3])
version = (root / "VERSION").read_text().strip()
site, fw, built = root / "site", root / "site/firmware", root / ".pio/build/level-head"
shutil.rmtree(site, ignore_errors=True)
fw.mkdir(parents=True)
shutil.copytree(tools, site / "esp-web-tools")
for f in ("barlow-500.woff2", "barlow-600.woff2"):
    shutil.copy(root / "web" / f, site)
(site / "index.html").write_text((root / "flasher/index.html").read_text("utf-8").replace("{{VERSION}}", version), "utf-8")

app = f"level-head-{version}.bin"
shutil.copy(built / "firmware.bin", fw / app)
for f in ("bootloader.bin", "partitions.bin"):
    shutil.copy(built / f, fw)
shutil.copy(boot_app0, fw / "boot_app0.bin")
# Separate pieces, not one merged file: a merged file would also overwrite saved settings.
parts = [("bootloader.bin", 0x0), ("partitions.bin", 0x8000), ("boot_app0.bin", 0xE000), (app, 0x10000)]
(site / "manifest.json").write_text(json.dumps({
    "name": "Level Head", "version": version, "new_install_prompt_erase": True,
    "builds": [{"chipFamily": "ESP32-S3", "parts": [{"path": f"firmware/{p}", "offset": o} for p, o in parts]}],
}, indent=1))
(fw / "latest.json").write_text(json.dumps({"version": version, "file": app}))
print("site/ ready, version", version)
