#!/usr/bin/env python3
"""Generate the helper mod that registers many archived convars for testing.

Writes tests/TestArchiveConvars/mod.json with 1200 ARCHIVE_PLAYERPROFILE
convars and 1200 ARCHIVE convars. Each saved line is about 14 bytes, so both
profile.cfg and settings.cfg grow past the engine's 16383-byte load limit.
"""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser()
parser.add_argument("--count", type=int, default=1200)
parser.add_argument("--out", default=str(ROOT / "tests" / "TestArchiveConvars" / "mod.json"))
args = parser.parse_args()
OUT = Path(args.out)
COUNT = args.count

convars = []
for i in range(COUNT):
    convars.append({"Name": f"zzpp_{i:04d}", "DefaultValue": "0", "Flags": "ARCHIVE_PLAYERPROFILE"})
for i in range(COUNT):
    convars.append({"Name": f"zzar_{i:04d}", "DefaultValue": "0", "Flags": "ARCHIVE"})

mod = {
    "Name": "TestArchiveConvars",
    "Description": "Registers many ARCHIVE_PLAYERPROFILE and ARCHIVE convars to test the 16 KB config load limit.",
    "Version": "1.0.0",
    "LoadPriority": 100,
    "RequiredOnClient": False,
    "ConVars": convars,
}
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_text(json.dumps(mod, indent=1) + "\n")
print(f"wrote {OUT} ({len(convars)} convars, {OUT.stat().st_size} bytes)")
