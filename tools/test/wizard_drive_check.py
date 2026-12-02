"""Checks that the converter window (tools/release/wizard.py) starts when a drive it looks at cannot be read: a card
reader with an unformatted card, a blank disc, a broken volume. Windows answers those with OSError 22 (WinError 1005,
"the volume does not contain a recognized file system"), which pathlib does not swallow. No game data is needed.

    python tools/test/wizard_drive_check.py

Prints one line per check and "RESULT: PASS" or "RESULT: FAIL (n failed)"; exit status 1 on a failure.
"""
import os
import sys
import tempfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "release"))
import wizard  # noqa: E402

failures = []


def check(ok, what):
    print(f"{'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        failures.append(what)


real_stat = os.stat


def unreadable_d(path, *args, **kwargs):
    """os.stat with drive D: answering as a volume with no file system."""
    if str(path).upper().startswith("D:"):
        e = OSError(22, "The volume does not contain a recognized file system")
        e.winerror = 1005
        raise e
    return real_stat(path, *args, **kwargs)


def run(what, fn):
    try:
        return fn(), None
    except OSError as e:
        check(False, f"{what} raised {e!r}")
        return None, e


with mock.patch("os.stat", unreadable_d), mock.patch("wizard.steam_libraries", lambda: [], create=True):
    found, err = run("find_morrowind", wizard.find_morrowind)
    if err is None:
        check(isinstance(found, list), "find_morrowind skips the unreadable drive")

    problem, err = run("morrowind_problem", lambda: wizard.morrowind_problem(r"D:\Games\Morrowind"))
    if err is None:
        check(problem is not None, "morrowind_problem calls a folder on the unreadable drive no install")

    saves, err = run("pc_save_files", lambda: wizard.pc_save_files(r"D:\Games\Morrowind"))
    if err is None:
        check(saves == [], "pc_save_files finds no saves on the unreadable drive")

    gb, err = run("free_disk_gb", lambda: wizard.free_disk_gb(r"D:\mw3ds-work"))
    if err is None:
        check(gb is None or gb >= 0, "free_disk_gb gives up quietly on the unreadable drive")

# A readable install is still found and accepted
with tempfile.TemporaryDirectory() as tmp:
    data = Path(tmp) / "Data Files"
    data.mkdir()
    (data / "Morrowind.esm").write_bytes(b"")
    (data / "Morrowind.bsa").write_bytes(b"")
    check(wizard.morrowind_problem(tmp) is None, "morrowind_problem accepts a readable install")
    check(wizard.morrowind_problem(Path(tmp) / "nothing") is not None, "morrowind_problem refuses an empty folder")

print(f"RESULT: {'PASS' if not failures else f'FAIL ({len(failures)} failed)'}")
sys.exit(1 if failures else 0)
