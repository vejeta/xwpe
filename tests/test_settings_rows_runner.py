"""The settings rows that need a small disk, a program that stops a write, or other users run.

tests/test_settings_save.py, test_settings_files.py, test_settings_project.py and test_settings_folder.py hold
what the settings a folder or the user keeps may and may not do.  Most of their rows need an environment a plain
run does not have (a disk of 768 KiB, a write that stops half way, homes that belong to other users and groups),
which tests/run-settings-rows.sh builds in a user namespace.  Without it they are skipped; a suite that never ran
that script held nothing of them.

Each file's rows are cut into SHARES shares and one row here runs one share through the script, in a namespace
and on a disk of its own, so the workers of a run share the rows (they fill the disk on purpose, so rows of one
disk never run side by side).  A failed or errored row fails here, and a share that ran no row fails too.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_settings_rows_runner.py
"""
import os
import re
import sys

import pytest

import gui_owner
from build_config import requires
from host_tools import needs

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
RUNNER = os.path.join(HERE, "run-settings-rows.sh")
FILES = ("test_settings_save.py", "test_settings_files.py", "test_settings_project.py", "test_settings_folder.py")
SHARES = 6
RUN_SECONDS = 400
COLLECT_SECONDS = 120
COUNTS = re.compile(r"(\d+) (passed|failed|errors?|skipped)")

pytestmark = [requires("enable-ai"), needs("fact:plain-userns")]


def _text(data):
    """What a tool printed, as text."""
    return data.decode("utf-8", "replace") if isinstance(data, bytes) else (data or "")


def _node_ids(name):
    """The ids of the rows of one settings file, as pytest collects them."""
    done = gui_owner.run_nested([sys.executable, "-m", "pytest", "--collect-only", "-q", "-p", "no:cacheprovider",
                                 os.path.join("tests", name)], COLLECT_SECONDS, cwd=TOP)
    return [l.strip() for l in _text(done.stdout).splitlines() if "::" in l]


@pytest.mark.wpe_row_budget(RUN_SECONDS + COLLECT_SECONDS)
@pytest.mark.parametrize("share", range(SHARES))
@pytest.mark.parametrize("name", FILES)
def test_a_share_of_the_rows_of_a_settings_file_runs_in_its_environment(tmp_path, name, share):
    ids = _node_ids(name)[share::SHARES]
    assert ids, "the share %d of %s holds no row" % (share, name)
    listing = tmp_path / "nodes.txt"
    listing.write_text("\n".join(ids) + "\n")
    done = gui_owner.run_nested(["sh", RUNNER], RUN_SECONDS, cwd=TOP,
                                extra_env={"VSET_ARGS": str(listing), "PYTHON": sys.executable,
                                           "TMPDIR": str(tmp_path)})
    out, err = _text(done.stdout), _text(done.stderr)
    last = [l for l in out.splitlines() if COUNTS.search(l)]
    counts = {}
    for number, word in COUNTS.findall(last[-1] if last else ""):
        counts[word.rstrip("s")] = int(number)
    said = "\n".join((out + err).splitlines()[-30:])
    assert done.returncode == 0, "the share %d of %s did not all pass:\n%s" % (share, name, said)
    assert counts.get("passed", 0) > 0, "the share %d of %s ran no row:\n%s" % (share, name, said)
