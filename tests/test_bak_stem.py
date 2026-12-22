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
    """u.c and u.h, and u.c.ai-bak is the copy of the user's text the assistant
    kept: F2 on u.c keeps its old text in u_c.bak and leaves u.c.ai-bak as it is."""
    (tmp_path / "u.c").write_text("old c\n")
    (tmp_path / "u.h").write_text("old h\n")
    (tmp_path / "u.c.ai-bak").write_text("the user's edit the assistant kept\n")
    with WpeSession(str(tmp_path), "old c\n", filename="u.c", wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "u.c"))
    assert _read(tmp_path / "u.c.ai-bak") == "the user's edit the assistant kept\n"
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


TWO_NAMES = [("Makefile", "Makefile.in"), ("README", "README.md"), (".profile", ".profile.old"),
             ("a.c", "a.c.orig"), ("config.h", "config.h.in"), ("t.tar.gz", "t.tar.zip")]


# @scenario SC-editor-end-52
@pytest.mark.parametrize("first,second", TWO_NAMES, ids=["-".join(p) for p in TWO_NAMES])
def test_two_saves_never_share_a_copy_whatever_the_names(tmp_path, first, second):
    """Two files, each saved once: the old text of each is in a .bak of its own.
    Makefile and Makefile.in, README and README.md, .profile and .profile.old
    both made Makefile.bak style names that were the same."""
    old_first, old_second = "old first\n", "old second\n"
    (tmp_path / first).write_text(old_first)
    (tmp_path / second).write_text(old_second)
    with WpeSession(str(tmp_path), old_first, filename=first, args=(second,), wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / first))
        w.key("\0331", delay=0.5)
        w.key("Y", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / second))
    copies = sorted(_read(tmp_path / n) for n in os.listdir(str(tmp_path)) if n.endswith(".bak"))
    assert copies == sorted([old_first, old_second]), (copies, sorted(os.listdir(str(tmp_path))))


# @scenario SC-editor-end-54
def test_a_suffix_that_is_the_assistants_ending_makes_no_save_copy(tmp_path):
    """SIMPLE_BACKUP_SUFFIX=.ai-bak would make a Save's copy a name the assistant
    keeps your text in.  F2 writes the file, makes no t.c.ai-bak, and says why."""
    (tmp_path / "t.c").write_text("old\n")
    with WpeSession(str(tmp_path), "old\n", filename="t.c", wait=1.5, cols=120,
                    env_extra={"SIMPLE_BACKUP_SUFFIX": ".ai-bak"}) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "t.c"))
        shown = "\n".join(w.display())
    assert _read(tmp_path / "t.c").startswith("X"), _read(tmp_path / "t.c")
    assert not (tmp_path / "t.c.ai-bak").exists(), sorted(os.listdir(str(tmp_path)))
    assert "SIMPLE_BACKUP_SUFFIX is .ai-bak" in shown, shown


# @scenario SC-editor-end-49
def test_a_file_alone_in_its_stem_keeps_the_usual_bak(tmp_path):
    """t.c alone: F2 leaves t.bak, as before."""
    (tmp_path / "t.c").write_text("old\n")
    with WpeSession(str(tmp_path), "old\n", filename="t.c", wait=1.5, cols=100) as w:
        w.key("X", delay=0.4)
        w.saved_text(F2, lands=True, delay=1.0, path=str(tmp_path / "t.c"))
    assert _read(tmp_path / "t.bak") == "old\n", sorted(os.listdir(str(tmp_path)))
