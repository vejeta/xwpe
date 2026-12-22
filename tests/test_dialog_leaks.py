"""A dialog closed with Esc, a File Manager visit and a quit cost no memory.

A text field left with Esc kept its working copy (e_schreib_leiste_lines
returned without freeing it), and every opening of the File Manager kept the
two buffers WpeCreateWorkingDirTree split the current folder in, because its
loop always left through an early return that skipped the frees.  Both showed
in the sanitizer's leak report at a normal quit.  The folder the split was
taken from (WpeGetCurrentDir) was the third name in that same report, so a
row now starts the editor, quits at once, and watches that name.

A change of folder is the File Manager's own allocating path: it reads the
new folder, frees the one it left and builds the folder's tree again.  Its
row asks for the whole leak report instead of one name, because a block any
of the three loses looks the same once the editor has quit.

The rows run under the sanitizer build with leak detection on:
WPE_BIN=$PWD/wpe-asan (the binary must carry a wpe-prefixed name).  Under a
plain build they skip by name.  Each row also asserts that the editor came
back to its text.
"""
import glob
import os

import pytest

from wpe_driver import WPE_BIN, WpeSession

SEED = "int main(void){return 0;}\n"
SEED_ON_SCREEN = "int main"
ALT_X = "\033x"
ESC = "\033"
F3 = "\033OR"
ALT_N = "\033n"
TAB = "\t"
CR = "\r"
FM_TITLE = "File-Manager"
# A folder of the row's own, so the File Manager has one to enter.
FOLDER = "sub"
FOLDER_FILE = "b.c"
# Tab stops from the File Manager's first panel to its DirTree.
TABS_TO_DIR_TREE = 3
# Seconds the File Manager gets to paint, and one key to be taken.
FM_PAINT_S = 1.5
KEY_S = 0.6
# The functions that own the memory these rows watch.
FIELD_OWNER = "e_schreib_leiste_lines"
FOLDER_TREE_OWNER = "WpeCreateWorkingDirTree"
START_FOLDER_OWNER = "WpeGetCurrentDir"
# Frames that only allocate for their caller.
ALLOCATORS = ("malloc", "realloc", "calloc", "strdup", "WpeStrdup",
              "WpeMalloc", "WpeRealloc")
SANITIZER_BUILD = "asan" in os.path.basename(WPE_BIN)

pytestmark = pytest.mark.skipif(
    not SANITIZER_BUILD,
    reason="needs the sanitizer build: WPE_BIN must name wpe-asan")


def _leak_env(tmp_path):
    """The environment that makes the sanitizer report leaks beside the test."""
    log = os.path.join(str(tmp_path), "asan")
    return {"ASAN_OPTIONS": "detect_leaks=1:abort_on_error=0:log_path=" + log}


def _sanitizer_report(tmp_path):
    """The text of every sanitizer log the editor wrote in tmp_path."""
    text = ""
    for name in glob.glob(os.path.join(str(tmp_path), "asan*")):
        with open(name) as fh:
            text += fh.read()
    return text


def _leak_blocks(report):
    """The leak reports of the sanitizer text, each as its list of frames'
    function names, innermost first."""
    blocks, frames = [], None
    for row in report.splitlines():
        if "leak of" in row:
            frames = []
            blocks.append(frames)
        elif frames is not None and row.strip().startswith("#"):
            parts = row.split()
            in_library = (len(parts) < 4 or parts[2] != "in"
                          or parts[-1].startswith("("))
            frames.append(("" if in_library else parts[3]))
        elif frames is not None and not row.strip():
            frames = None
    return blocks


def _allocator_of(frames):
    """The first frame of a leak that is not an allocator or a library."""
    for name in frames:
        if name and name not in ALLOCATORS:
            return name
    return ""


def _leaks_made_by(report, owner):
    """The leaks whose memory @owner allocated."""
    return [b for b in _leak_blocks(report) if _allocator_of(b) == owner]


def _visit_and_quit(tmp_path, keys):
    """Start on t.c, send @keys, check the text is in front again, quit with
    Alt-X; return the sanitizer text."""
    with WpeSession(str(tmp_path), SEED, env_extra=_leak_env(tmp_path)) as w:
        for key in keys:
            w.key(key, delay=KEY_S)
        assert any(SEED_ON_SCREEN in row for row in w.display()), \
            "the text did not come back after the keys:\n" + "\n".join(w.display())
        w.key(ALT_X)
    return _sanitizer_report(tmp_path)


# @scenario SC-buffer-11
def test_a_dialog_field_left_with_esc_frees_its_copy(tmp_path):
    """F3 opens the File Manager, Alt-N goes to its name field, Esc leaves
    the field and Esc closes the box: the field's copy is freed."""
    report = _visit_and_quit(tmp_path, [F3, ALT_N, ESC, ESC])
    leaks = _leaks_made_by(report, FIELD_OWNER)
    assert not leaks, "a field left with Esc keeps its copy:\n" + report


# @scenario SC-buffer-11
def test_a_file_manager_visit_frees_the_folder_split(tmp_path):
    """Opening and closing the File Manager frees the two buffers the current
    folder was split in."""
    report = _visit_and_quit(tmp_path, [F3, ESC])
    leaks = _leaks_made_by(report, FOLDER_TREE_OWNER)
    assert not leaks, "a File Manager visit keeps the folder split:\n" + report


# @scenario SC-buffer-12
def test_a_plain_quit_frees_the_folder_read_at_the_start(tmp_path):
    """A start and a quit with Alt-X, with nothing opened in between.  The
    folder the editor keeps for itself is reachable until the process ends, so
    what this row catches is a folder read that nobody kept: a block
    WpeGetCurrentDir allocated and left behind."""
    report = _visit_and_quit(tmp_path, [])
    leaks = _leaks_made_by(report, START_FOLDER_OWNER)
    assert not leaks, "a plain quit keeps the start folder:\n" + report


# @scenario SC-buffer-13
def test_a_folder_change_in_the_file_manager_frees_the_folder_it_left(tmp_path):
    """F3, three Tabs to the DirTree and Enter on a folder take the File
    Manager into that folder, and Esc closes the box again.  A change of
    folder reads the new one, frees the one the editor was in and builds the
    folder's tree again, so the whole visit must leave no leak at all."""
    (tmp_path / FOLDER).mkdir()
    (tmp_path / FOLDER / FOLDER_FILE).write_text("int b;\n")
    with WpeSession(str(tmp_path), SEED, env_extra=_leak_env(tmp_path)) as w:
        w.key(F3, delay=FM_PAINT_S)
        for _ in range(TABS_TO_DIR_TREE):
            w.key(TAB, delay=KEY_S)
        w.key(FOLDER, delay=KEY_S)
        w.key(CR, delay=FM_PAINT_S)
        rows = w.display()
        assert any(FOLDER_FILE in row for row in rows), \
            "the File Manager never entered the folder:\n" + "\n".join(rows)
        w.key(ESC, delay=KEY_S)
        if any(FM_TITLE in row for row in w.display()):
            w.key(ESC, delay=KEY_S)
        rows = w.display()
        assert any(SEED_ON_SCREEN in row for row in rows), \
            "the text did not come back after the visit:\n" + "\n".join(rows)
        w.key(ALT_X)
    report = _sanitizer_report(tmp_path)
    leaks = _leak_blocks(report)
    assert not leaks, "a folder change in the File Manager leaves a leak:\n" \
        + report
