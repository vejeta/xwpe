"""A hosted engine's start is checked inside the view and then runs as itself.

The editor judges the folders a hosted engine is shown; bubblewrap mounts them a moment later.  The
helper stands first inside the view (--exec), compares every place with what the editor judged, and
becomes the engine: a place that was swapped ends the start with the place named, and the engine never
runs.  These rows run the helper alone, on a real folder tree, so what they see is the helper's own
answer: the engine keeps its standard input, its descriptors and its exit status, a place that is a
file is compared too, a link at a place is refused, more places than the helper's soft limit on open
descriptors are all compared, and a folder that changed legitimately between two starts is not refused.
"""
import os
import subprocess
import sys

import pytest
from build_config import requires

pytestmark = [requires("enable-ai")]

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
HELPER = os.environ.get("XWPE_CONTAIN_BIN") or os.path.join(ROOT, "xwpe-contain")
REFUSED = 126
SAID = "a place was replaced after it was planned"
MANY = 300


def _entry(path):
    """The word the editor writes for a place it judged: device, inode, path."""
    st = os.stat(path, follow_symlinks=False)
    return "%d:%d:%s" % (st.st_dev, st.st_ino, path)


def _run(places, program, stdin=b"", extra=None):
    """Run the helper in --exec mode over @places; return the finished process."""
    if not os.path.exists(HELPER):
        pytest.skip("xwpe-contain is not built")
    argv = [HELPER, "--stage2", "--exec"]
    for place in places:
        argv += ["--same", place]
    argv += ["--"] + program
    return subprocess.run(argv, input=stdin, capture_output=True, timeout=60, env=extra)


def test_the_engine_starts_with_its_own_input_descriptors_and_exit_status(tmp_path):
    folder = tmp_path / "ws"
    folder.mkdir()
    marker = tmp_path / "ran"
    script = "cat; ls /proc/self/fd; touch %s; exit 7" % marker
    got = _run([_entry(str(folder))], ["/bin/sh", "-c", script], stdin=b"FROM-THE-EDITOR\n")
    assert got.returncode == 7, got
    assert b"FROM-THE-EDITOR" in got.stdout, "the engine lost its standard input: %r" % got.stdout
    listing = got.stdout.split(b"FROM-THE-EDITOR\n", 1)[1].split()
    assert max(int(n) for n in listing) <= 3, "a descriptor of the helper reached the engine: %r" % listing
    assert marker.exists()


def test_a_folder_swapped_for_another_one_ends_the_start_and_the_engine_never_runs(tmp_path):
    folder = tmp_path / "ws"
    folder.mkdir()
    judged = _entry(str(folder))
    os.rename(folder, tmp_path / "ws.aside")
    folder.mkdir()
    marker = tmp_path / "ran"
    got = _run([judged], ["/bin/sh", "-c", "touch %s" % marker])
    assert got.returncode == REFUSED, got
    assert SAID.encode() in got.stderr and str(folder).encode() in got.stderr, got.stderr
    assert not marker.exists(), "the engine ran after a place was replaced"


def test_a_link_at_the_place_is_refused(tmp_path):
    folder = tmp_path / "ws"
    other = tmp_path / "home"
    folder.mkdir()
    other.mkdir()
    judged = _entry(str(folder))
    os.rename(folder, tmp_path / "ws.aside")
    os.symlink(other, folder)
    marker = tmp_path / "ran"
    got = _run([judged], ["/bin/sh", "-c", "touch %s" % marker])
    assert got.returncode == REFUSED, got
    assert not marker.exists()


def test_a_place_that_is_a_file_is_compared_too(tmp_path):
    victim = tmp_path / "agent.sock"
    victim.write_text("one")
    judged = _entry(str(victim))
    ok = _run([judged], ["/bin/true"])
    assert ok.returncode == 0, ok
    victim.unlink()
    victim.write_text("two")
    marker = tmp_path / "ran"
    got = _run([judged], ["/bin/sh", "-c", "touch %s" % marker])
    assert got.returncode == REFUSED and not marker.exists(), got


def test_two_entries_of_one_folder_and_a_changed_folder_between_two_starts(tmp_path):
    folder = tmp_path / "ws"
    folder.mkdir()
    twice = [_entry(str(folder)), _entry(str(folder))]
    assert _run(twice, ["/bin/true"]).returncode == 0
    (folder / "file").write_text("content changed between two starts")
    os.chmod(folder, 0o700)
    assert _run(twice, ["/bin/true"]).returncode == 0, "a folder whose content changed was refused"


def test_more_places_than_the_soft_limit_are_all_compared_and_the_last_one_counts(tmp_path):
    folders = []
    for i in range(MANY):
        folder = tmp_path / ("p%d" % i)
        folder.mkdir()
        folders.append(folder)
    entries = [_entry(str(f)) for f in folders]
    soft = ["/bin/sh", "-c", "ulimit -S -n 64; exec %s --stage2 --exec %s -- /bin/true" %
            (HELPER, " ".join("--same %s" % e for e in entries))]
    assert subprocess.run(soft, capture_output=True, timeout=60).returncode == 0
    os.rename(folders[-1], tmp_path / "last.aside")
    folders[-1].mkdir()
    got = subprocess.run(soft, capture_output=True, timeout=60)
    assert got.returncode == REFUSED, got
    assert str(folders[-1]).encode() in got.stderr


def test_a_program_that_cannot_be_executed_is_said_and_ends_127(tmp_path):
    got = _run([_entry(str(tmp_path))], [str(tmp_path / "missing")])
    assert got.returncode == 127, got
    assert b"cannot run" in got.stderr
