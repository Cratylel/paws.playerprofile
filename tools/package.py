#!/usr/bin/env python3
"""Build the plugin and package it for extraction into R2Northstar/."""
from pathlib import Path
import subprocess
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]


def main():
    subprocess.run(["bash", str(ROOT / "build.sh")], check=True)
    dll = ROOT / "build" / "PawsPlayerProfile.dll"
    files = {
        "mods/paws.playerprofile/mod.json": ROOT / "mod" / "mod.json",
        "mods/paws.playerprofile/mod/scripts/vscripts/paws_playerprofile_settings.nut":
            ROOT / "mod" / "mod" / "scripts" / "vscripts" / "paws_playerprofile_settings.nut",
        "plugins/PawsPlayerProfile.dll": dll,
    }
    output = ROOT / "dist" / "paws.playerprofile-install.zip"
    output.parent.mkdir(exist_ok=True)
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as archive:
        for target, source in files.items():
            archive.write(source, target)
    with ZipFile(output) as archive:
        assert archive.testzip() is None
        assert set(archive.namelist()) == set(files)
        for target, source in files.items():
            assert archive.read(target) == source.read_bytes()
    print(f"Packaged and verified: {output}")


if __name__ == "__main__":
    main()
