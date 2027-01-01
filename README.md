# paws.playerprofile

A client mod + native plugin for Titanfall 2 (Ion/Northstar plugin ABI) that
raises the engine's 16 KB load limit for archived config files.

## The bug

Titanfall 2 saves `FCVAR_ARCHIVE` convars to
`Documents\Respawn\Titanfall2\local\settings.cfg` and
`FCVAR_ARCHIVE_PLAYERPROFILE` convars to
`Documents\Respawn\Titanfall2\profile\profile.cfg`.

The engine loads both files with the same function, `engine.dll+0x154430`
(v2.0.11.0):

- it builds the path with `engine.dll+0x152520` (kind 0 = `settings.cfg`,
  kind 1 = `profile.cfg`);
- it refuses to read the file when its size is `>= 0x3fff` (16383 bytes);
- otherwise it reads the file into a 16 KB stack buffer and executes it with
  `engine.dll+0x121080`.

So a config file of 16383 bytes or more is silently ignored: every archived
convar keeps its default and is written back as default on the next save.
The save path already uses a growing `CUtlBuffer` and has no such limit.

## The fix

The plugin hooks `engine.dll+0x154430` with MinHook. For `settings.cfg` and
the per-profile config it:

- builds the path with the engine's own path helper;
- reads the whole file into a heap buffer;
- caps the file at `paws_playerprofile_max_mb` MiB (default **128**, range
  1..4096), cutting a truncated file back to its last complete line;
- passes the buffer to the engine's own config executor
  (`engine.dll+0x121080`).

All other kinds fall through to the original function. The hook verifies the
engine build's function signatures before installing and logs each load to
`paws_playerprofile.log` (and the launcher log when available).

### Per-profile `ARCHIVE_PLAYERPROFILE` configs

For Ion/Northstar installs, `ARCHIVE_PLAYERPROFILE` no longer uses
`profile.cfg`. Instead, both loading and saving are redirected to
`profile.<profile-name>.cfg` in the same `profile/` directory:

- The profile name is read from `-profile=` on the command line (quoted or
  unquoted), defaulting to `R2Northstar` like Northstar itself. If the argument
  is an absolute/relative profile directory, its final component is used.
- The filename is normalized to lowercase (e.g. `R2NorthstarPlain` →
  `profile.r2northstarplain.cfg`). Northstar profiles are case-insensitive on
  Windows/Wine, so this keeps `-profile=R2NorthstarPlain` and
  `-profile=r2northstarplain` on the same config file.
- Invalid filename characters are replaced with `_`.
- `profile.cfg` is neither read nor written. A new profile starts from
  defaults and saves its own file; to migrate an existing `profile.cfg`, copy it
  manually to `profile.<profile-name>.cfg`.
- `ARCHIVE` (`settings.cfg`) remains shared across profiles.

This is implemented by hooking the engine's config path builder
(`engine.dll+0x152520`) for kind 1, which is used by both the load and save
functions.

## Install

`tools/package.py` stages a ready-to-copy folder at
`dist/paws.playerprofile-install/` and also packs the same contents into
`dist/paws.playerprofile-install.zip` for sharing. Copy the folder's contents
(or extract the zip) into the game's `R2Northstar/` directory:

```text
R2Northstar/
  mods/paws.playerprofile/
    mod.json
    mod/scripts/vscripts/paws_playerprofile_settings.nut
  plugins/PawsPlayerProfile.dll
```

Restart the game with a Northstar/Ion-compatible loader. To uninstall, remove
`mods/paws.playerprofile/` and `plugins/PawsPlayerProfile.dll`.

## Settings

`mod.json` declares two convars, also exposed through Ion Mod Settings:

| Convar | Default | Meaning |
|---|---|---|
| `paws_playerprofile_max_mb` | `128` | Maximum config file size in MiB (1..4096). |
| `paws_playerprofile_log` | `1` | Log loaded config sizes to the console/launcher log. |

The plugin always writes load/error lines to `paws_playerprofile.log` beside
the game executable. The cap is read from the convar at each config load.

## Build

Requires a C++17 MinGW-w64 compiler and Python 3:

```bash
./build.sh          # builds build/PawsPlayerProfile.dll
python3 tools/package.py   # builds and creates dist/paws.playerprofile-install.zip
```

MinHook is vendored under `third_party/minhook` (BSD-2-Clause).

## Headless verification (tfheadless)

The helper mod `tests/TestArchiveConvars/` registers 1200
`ARCHIVE_PLAYERPROFILE` convars (`zzpp_0000`..`zzpp_1199`) and 1200 `ARCHIVE`
convars (`zzar_0000`..`zzar_1199`). Regenerate it with
`python3 tools/gen_test_mod.py` (`--count N` for larger runs).

Tested offline with `tfheadless-client` (no hub/account) in a fresh container,
driving the client through the headless bridge (`cvar get/set`, `quit`):

1. **Baseline, no plugin.** Set `zzpp_0000=424242` and `zzar_0000=737373`,
   quit, and confirmed `profile.cfg` = 20244 bytes and `settings.cfg` = 18031
   bytes (both above 16383) containing the values. Restarting without the
   plugin reset both convars to their defaults (`0`) because the files were
   ignored.
2. **With the plugin.** Restarted with the same large files; the plugin log
   reported loading 18031 and 20244 bytes, and the bridge returned
   `zzpp_0000=424242`, `zzar_0000=737373`. Changing a value at runtime and
   quitting saved it; restarting loaded the new value.
3. **Large files.** A 1,400,019-byte `profile.cfg` (100,000 repeated lines plus
   a marker at the end) loaded with the marker value intact. A 5000-convar
   test mod produced `profile.cfg` = 73448 bytes and `settings.cfg` = 71236
   bytes; both loaded after restart with the values preserved.
4. **Cap/truncation.** Setting `paws_playerprofile_max_mb=1` with a
   2,240,019-byte config logged `loaded 1048572 bytes (truncated at cap)` and
   omitted the marker after the cap, as expected.
5. **Per-profile configs.** With a legacy `profile.cfg` containing
   `zzpp_0000=999999` and `settings.cfg` containing `zzar_0000=888888`:
   - Starting with `-profile=R2Northstar` ignored `profile.cfg` (value was
     default `0`), loaded `settings.cfg`, and on quit wrote
     `profile.r2northstar.cfg` (20244 bytes) with `zzpp_0000=111111`;
     `profile.cfg` stayed untouched with `999999`.
   - Starting with `-profile=R2NorthstarPlain` separately bootstrapped
     `profile.r2northstarplain.cfg` (missing file → default `0`), read the
     shared `settings.cfg` (`zzar_0000=222222`), and saved `zzpp_0000=333333`
     to its own file.
   - Restarting each profile loaded its own file (`111111` vs `333333`) and
     the shared `settings.cfg` (`222222`). Starting with lowercase
     `-profile=r2northstar` mapped to the same `profile.r2northstar.cfg` and
     loaded `111111`.
6. The mod's UI callback `PawsPlayerProfile_SettingsInit` ran without script
   errors, and the plugin's engine signatures matched the patched tfheadless
   `engine.dll` (v2.0.11.0).
