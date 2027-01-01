"""Compares the UI Automation trees of Task Mambler's pages with the recorded ones in
tests/uia.

Every page and the compact view run the executable on the sample source with updates
paused, so names that carry values stay those of the first snapshot. uia_tree_dump starts
the run on a desktop of its own and writes the tree of the main window, then the element
that has the keyboard focus after each key of a fixed Tab, Shift+Tab and Ctrl+Tab sequence.
A difference to the recorded text fails the test, and the current text is written next to
the recorded one as <name>.current.txt. With --update the script records the current texts
instead.
"""

import argparse
import difflib
import json
import subprocess
import sys
import tempfile
from datetime import datetime, timedelta, timezone
from pathlib import Path

PAGES = ["processes", "performance", "appHistory", "startup", "users", "details", "services"]
# Time for the window to show its first snapshot, then for the dump and the keys. The run
# closes itself.
SETTLE_SECONDS = 3
RUN_SECONDS = 15
MAXIMUM_CHILDREN = 8


# The stored begin of the usage history, so the App history page shows the same date every day.
HISTORY_BEGIN = (datetime(2026, 11, 1, 12, tzinfo=timezone.utc) - datetime(1601, 1, 1, tzinfo=timezone.utc)) // timedelta(microseconds=1) * 10

def run_page(executable, dump, settings_path):
    command = subprocess.list2cmdline([str(executable), "--sample", "--settings", str(settings_path),
                                       "--measure-seconds", str(RUN_SECONDS)])
    result = subprocess.run([str(dump), str(MAXIMUM_CHILDREN), str(SETTLE_SECONDS * 1000), command],
                            capture_output=True, encoding="utf-8", timeout=RUN_SECONDS + 60)
    if result.returncode != 0 or result.stderr:
        raise RuntimeError(f"uia_tree_dump ended with {result.returncode}: {result.stderr.strip()}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--dump", type=Path, required=True, help="uia_tree_dump.exe")
    parser.add_argument("--trees", type=Path, required=True, help="folder of the recorded trees")
    parser.add_argument("--update", action="store_true", help="record the current trees")
    arguments = parser.parse_args()

    failures = 0
    with tempfile.TemporaryDirectory() as folder:
        defaults_path = Path(folder) / "defaults.json"
        subprocess.run([str(arguments.executable), "--sample", "--settings", str(defaults_path),
                        "--measure-seconds", "1"], capture_output=True, check=True, timeout=60)
        defaults = json.loads(defaults_path.read_text(encoding="utf-8"))
        scenarios = [(page, page, False) for page in PAGES] + [("compact", "processes", True)]
        for name, page, compact in scenarios:
            settings = json.loads(json.dumps(defaults))
            settings["lastPage"] = page
            settings["defaultPage"] = None
            settings["updateSpeed"] = "paused"
            settings["compactView"] = compact
            settings["fullWindow"] = None
            settings["appHistoryBegin"] = HISTORY_BEGIN
            settings_path = Path(folder) / f"{name}.json"
            settings_path.write_text(json.dumps(settings, indent=2), encoding="utf-8")
            tree = run_page(arguments.executable, arguments.dump, settings_path)
            recorded_path = arguments.trees / f"{name}.txt"
            if arguments.update:
                recorded_path.write_text(tree, encoding="utf-8", newline="\n")
                print(f"recorded {name}", flush=True)
                continue
            recorded = recorded_path.read_text(encoding="utf-8")
            if tree == recorded:
                print(f"ok   {name}", flush=True)
                continue
            failures += 1
            current_path = arguments.trees / f"{name}.current.txt"
            current_path.write_text(tree, encoding="utf-8", newline="\n")
            print(f"FAIL {name}, see {current_path}", flush=True)
            diff = difflib.unified_diff(recorded.splitlines(), tree.splitlines(), "recorded", "current", lineterm="")
            for line in list(diff)[:40]:
                print(f"     {line}", flush=True)
    return failures


if __name__ == "__main__":
    sys.exit(main())
