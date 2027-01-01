#!/usr/bin/env python3
"""Build the plugin, stage an install folder, and package it into a zip."""
from pathlib import Path
import shutil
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

    stage = ROOT / "dist" / "paws.playerprofile-install"
    if stage.exists():
        shutil.rmtree(stage)
    for target, source in files.items():
        destination = stage / target
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
        assert destination.read_bytes() == source.read_bytes()

    output = ROOT / "dist" / "paws.playerprofile-install.zip"
    output.parent.mkdir(exist_ok=True)
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as archive:
        for path in sorted(stage.rglob("*")):
            if path.is_file():
                archive.write(path, path.relative_to(stage).as_posix())

    with ZipFile(output) as archive:
        assert archive.testzip() is None
        assert set(archive.namelist()) == set(files)
        for target in files:
            assert archive.read(target) == (stage / target).read_bytes()

    print(f"Staged install folder: {stage}")
    print(f"Packaged and verified: {output}")


if __name__ == "__main__":
    main()
