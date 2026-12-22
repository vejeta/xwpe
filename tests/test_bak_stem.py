"""A.c and a.h keep their old text under names of their own.

A Save keeps the old text of a file as NAME.bak with the last ending replaced
(t.c becomes t.bak).  When another file of the folder has the same name up to
the last dot (a.c and a.h), both would write a.bak and each save would replace
the other's copy, so the copy was a safety net for neither.  Such a file keeps
its old text as a_c.bak: the stem, an underscore and the ending (the whole
name with .bak, a.c.bak, is the assistant's alone).  When another file claims
that name the next form is used.  A file whose stem is alone keeps t.bak.

Run: tests/.venv/bin/python -m pytest -q tests/test_bak_stem.py
"""
import os

import pytest

pytest.importorskip("pyte")

from wpe_driver import WpeSession  # noqa: E402

F2 = "\033OQ"


def _read(path):
    with open(str(path)) as fh:
        return fh.read()


# @scenario SC-editor-end-48
def test_a_file_sharing_its_stem_keeps_its_old_text_joined_with_an_underscore(tmp_path):
    """a.c and a.h side by side: F2 on a.c leaves a_c.bak (the old a.c) and no
    a.bak that a save of a.h could replace."""
    (tmp_path / "a.c").write_text("old c\n")
    (tmp_path / "a.h").write_text("old h\n")
    with WpeSession(str(tmp_path), "old c\n", filename="a.c", wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "a.c"))
    assert _read(tmp_path / "a_c.bak") == "old c\n", sorted(os.listdir(str(tmp_path)))
    assert not (tmp_path / "a.bak").exists(), sorted(os.listdir(str(tmp_path)))


# @scenario SC-editor-end-50
def test_a_save_never_replaces_the_assistants_copy(tmp_path):
    """u.c and u.h, and u.c.bak is the copy of the user's text the assistant
    kept: F2 on u.c keeps its old text in u_c.bak and leaves u.c.bak as it is."""
    (tmp_path / "u.c").write_text("old c\n")
    (tmp_path / "u.h").write_text("old h\n")
    (tmp_path / "u.c.bak").write_text("the user's edit the assistant kept\n")
    with WpeSession(str(tmp_path), "old c\n", filename="u.c", wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "u.c"))
    assert _read(tmp_path / "u.c.bak") == "the user's edit the assistant kept\n"
    assert _read(tmp_path / "u_c.bak") == "old c\n", sorted(os.listdir(str(tmp_path)))


# @scenario SC-editor-end-51
def test_a_name_that_is_another_files_copy_is_not_taken(tmp_path):
    """a.c, a.h and a file really called a_c.x: a.c does not put its old text
    in a_c.bak, which is a_c.x's, but in the next form, a_c_.bak."""
    (tmp_path / "a.c").write_text("old c\n")
    (tmp_path / "a.h").write_text("old h\n")
    (tmp_path / "a_c.x").write_text("x\n")
    (tmp_path / "a_c.bak").write_text("a_c.x's copy\n")
    with WpeSession(str(tmp_path), "old c\n", filename="a.c", wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "a.c"))
    assert _read(tmp_path / "a_c.bak") == "a_c.x's copy\n"
    assert _read(tmp_path / "a_c_.bak") == "old c\n", sorted(os.listdir(str(tmp_path)))


# @scenario SC-editor-end-49
def test_a_file_alone_in_its_stem_keeps_the_usual_bak(tmp_path):
    """t.c alone: F2 leaves t.bak, as before."""
    (tmp_path / "t.c").write_text("old\n")
    with WpeSession(str(tmp_path), "old\n", filename="t.c", wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "t.c"))
    assert _read(tmp_path / "t.bak") == "old\n", sorted(os.listdir(str(tmp_path)))
