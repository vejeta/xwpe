"""A file system gives an inode number back after its object is gone.

The rows that prove the editor does not take a new object for the one it saw
need that to happen, so they make the number come back on purpose and they
run on a disk file system: tmpfs never gives a number back, and a row that
met it would pass without testing anything.  The helpers:

- fs_type(folder): the name of the file system a folder is on, for the row's
  message, so a skipped or passed row says where it ran;
- fs_gives_numbers_back(folder): a one-shot probe, in a scratch file of its
  own, that tells "this file system never gives a number back" (a skip with
  that reason) from "the number was not reached" (a failure);
- make_file_with_number(folder, name, want, ...): remove and make again,
  keeping every object that landed below the wanted number under a filler
  name, until the new file has the wanted number or one lands above it, the
  whole reach redone up to ATTEMPTS times and the row skipped by name when
  every attempt lost the number to somebody else;
- make_folder_with_number(folder, want, ...): one reach for a folder, with no
  redo and no skip: the row that calls it needs the miss, because a folder
  something still holds open never gives its number back.
"""
import os
import subprocess
import sys
import tempfile

import pytest

PROBE_ROUNDS = 8            # how many times the probe removes and makes a file again
FILLER_TRIES = 64           # the most objects a reach for one number makes
ATTEMPTS = 16               # whole reaches redone when another process takes the number


def fs_type(folder):
    """The file system type of `folder`, as `stat -f` names it ("ext2/ext3"
    for ext4: the same magic number).  Only the GNU stat names it, so the
    BSDs and macOS say "unknown" without running a command that fails there."""
    if not sys.platform.startswith("linux"):
        return "unknown"
    out = subprocess.run(["stat", "-f", "-c", "%T", str(folder)], stdout=subprocess.PIPE,  # gnu-ok: reached on Linux only
                         universal_newlines=True, timeout=30)
    return out.stdout.strip() or "unknown"


def fs_gives_numbers_back(folder):
    """True when a file removed and made again in `folder` ever has the old
    number.  The probe makes its own scratch folder under `folder` and removes
    it by that exact path."""
    scratch = tempfile.mkdtemp(prefix="reuse-probe.", dir=str(folder))
    try:
        probe = os.path.join(scratch, "p")
        for _ in range(PROBE_ROUNDS):
            with open(probe, "w") as f:
                f.write("x")
            ino = os.stat(probe).st_ino
            os.unlink(probe)
            with open(probe, "w") as f:
                f.write("y")
            if os.stat(probe).st_ino == ino:
                return True
            os.unlink(probe)
        return False
    finally:
        for name in os.listdir(scratch):
            os.unlink(os.path.join(scratch, name))
        os.rmdir(scratch)


def reached_or_say(folder, got, want):
    """Pass when `got` is the wanted number.  Otherwise a skip that names the
    cause when the file system never gives a number back, and a failure when
    it does and the number was not reached."""
    if got == want:
        return
    if not fs_gives_numbers_back(folder):
        pytest.skip("this file system (%s) does not give an inode number back" % fs_type(folder))
    pytest.fail("the number %d was not reached on %s (got %d)" % (want, fs_type(folder), got))


def make_folder_with_number(path, want):
    """Make the folder `path` so that it has inode number `want`, as
    make_file_with_number does for a file.  The folder is made even when the
    number is not reached (the last one made, above the wanted number, is
    left in place).  Returns the fillers' paths and whether it was reached.

    A folder that something still holds open (a descriptor, a working folder)
    never gives its number back, so a row that holds one cannot reach it, and
    says so by the False it gets."""
    fillers = []
    path = str(path)
    for n in range(FILLER_TRIES):
        os.mkdir(path)
        ino = os.stat(path).st_ino
        if ino == want or ino > want:
            return fillers, ino == want
        filler = "%s.filler%d" % (path, n)
        os.rename(path, filler)
        fillers.append(filler)
    os.mkdir(path)
    return fillers, False


def row_name(fallback):
    """The row that is running, as pytest names it, for the message of a skip.

    A skip that names the row is what a log carries when a premise could not be
    made, so the reader sees which row proved nothing.  pytest puts the running
    row in PYTEST_CURRENT_TEST; outside a row the fallback names the object
    instead."""
    current = os.environ.get("PYTEST_CURRENT_TEST", "")
    return current.split(" ")[0] if current else fallback


def _filler_of(path, n):
    """The name a keeper of a lower number is put under, as the C helper
    seen_rows_filler_name names it."""
    return "%s.filler%d" % (path, n)


def _remove_quietly(path):
    """Remove one file by its exact path, quietly, as seen_rows_remove_entry does."""
    try:
        os.unlink(path)
    except OSError:
        pass


def _reach_the_number_once(path, want, text):
    """One reach for the number `want` at `path`: make the file, keep every
    object that lands below the number under a filler name and make the next
    one, until one holds the number or one lands above it (FILLER_TRIES makes
    at most).  Returns the fillers' paths and whether the number was reached."""
    fillers = []
    for n in range(FILLER_TRIES):
        with open(path, "w") as f:
            f.write(text)
        ino = os.stat(path).st_ino
        if ino == want:
            return fillers, True
        if ino > want:
            os.unlink(path)
            return fillers, False
        filler = _filler_of(path, n)
        os.rename(path, filler)
        fillers.append(filler)
    return fillers, False


def _remove_the_attempt(path, fillers):
    """Remove what a reach that missed left behind, by its exact paths, so the
    next attempt finds the folder as this one found it."""
    for filler in fillers:
        _remove_quietly(filler)
    _remove_quietly(path)


def skip_premise_not_made(folder, name, want):
    """The bound of make_file_with_number is reached: skip the row by name.

    A file system that never gives a number back cannot serve the row at all,
    and says so with its type.  One that does give numbers back lost this one
    to another process, so the row proved nothing: that is a skip and not a
    pass, and not a failure of the editor either, which is why the message
    names the premise and the attempts."""
    row = row_name(name)
    if not fs_gives_numbers_back(folder):
        pytest.skip("%s: the premise could not be made: this file system (%s) "
                    "does not give an inode number back" % (row, fs_type(folder)))
    pytest.skip("%s: the premise could not be made: the number %d did not come "
                "back in %d attempts on %s" % (row, want, ATTEMPTS, fs_type(folder)))


def make_file_with_number(folder, name, want, text="x"):
    """Make `folder/name` so that it has inode number `want`, the whole reach
    redone up to ATTEMPTS times, as the C helper seen_rows_reuse_the_number
    redoes the whole case (its bound, SEEN_ROWS_ATTEMPTS, is this one's).

    Another process can take the freed number between the removal and the make
    (a parallel run, a build), so one lost race must not fail the row: the
    reach is redone, with a fresh look at the numbers the file system is
    handing out.  When every attempt lost, the row skips by name and says the
    premise could not be made; it never passes for a reach that did not happen.

    Returns the fillers' paths (the caller removes them) and whether the number
    was reached, which holds for every answer this helper gives: a reach that
    missed every attempt skips instead of coming back with False."""
    path = os.path.join(str(folder), name)
    for _attempt in range(ATTEMPTS):
        fillers, reached = _reach_the_number_once(path, want, text)
        if reached:
            return fillers, True
        _remove_the_attempt(path, fillers)
    skip_premise_not_made(folder, name, want)
