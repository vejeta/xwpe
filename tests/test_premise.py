"""The premise owner: a row asks the editor where its run folder is, and skips
with the editor's own line when the premise the editor decides does not hold
(tests/premise.py, gui_owner.editor_run_folder)."""
import errno
import os

import pytest

import gui_owner
import mode_premise
import premise

REFUSED = "run folder: TMPDIR refused (a folder on the way is not ours), using /tmp"
MADE = "run folder /tmp/xwpe-abc"
WAIT_S = 1


def _trace(tmp_path, *lines):
    path = tmp_path / "ui.trace"
    path.write_text("".join(line + "\n" for line in lines))
    return path


# @scenario SC-harness-premise-1
def test_the_run_folder_is_the_one_line_after_any_refusal(tmp_path):
    path = _trace(tmp_path, "boot", REFUSED, MADE, "later")
    assert gui_owner.editor_run_folder(path, WAIT_S) == "/tmp/xwpe-abc"
    assert gui_owner.run_folder_refusal(path) == REFUSED


# @scenario SC-harness-premise-1
def test_the_editor_that_says_nothing_of_its_run_folder_is_waited_for_and_named(tmp_path):
    path = _trace(tmp_path, "boot")
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        gui_owner.editor_run_folder(path, WAIT_S)
    assert "run folder" in str(raised.value)


# @scenario SC-harness-premise-1
def test_a_trace_not_written_yet_has_no_run_folder_and_no_refusal(tmp_path):
    path = tmp_path / "ui.trace"
    assert gui_owner.run_folder_said(path) is None
    assert gui_owner.run_folder_refusal(path) == ""


NOT_UTF8 = b"caf\xe9"


def _refuse_names_with(monkeypatch, code):
    """Make every open of a name that is not UTF-8 fail with the error @code."""
    real_open = os.open

    def refusing(path, *args, **kwargs):
        if NOT_UTF8 in os.fsencode(path):
            raise OSError(code, os.strerror(code), path)
        return real_open(path, *args, **kwargs)
    monkeypatch.setattr(mode_premise.os, "open", refusing)


# @scenario SC-harness-premise-2
def test_a_name_the_file_system_refuses_skips_and_another_error_does_not(tmp_path, monkeypatch):
    """APFS answers EILSEQ to a name that is not UTF-8.  A full disk is no
    premise: it stays the row's error."""
    mode_premise.names_may_be_any_bytes(str(tmp_path), b"plain.txt")
    assert os.listdir(tmp_path) == [], "the probe was left behind"
    _refuse_names_with(monkeypatch, errno.EILSEQ)
    assert mode_premise.name_is_taken(str(tmp_path), b"plain.txt")
    with pytest.raises(pytest.skip.Exception) as raised:
        mode_premise.names_may_be_any_bytes(str(tmp_path), NOT_UTF8)
    assert "not UTF-8" in str(raised.value)
    monkeypatch.undo()
    _refuse_names_with(monkeypatch, errno.ENOSPC)
    with pytest.raises(OSError):
        mode_premise.name_is_taken(str(tmp_path), NOT_UTF8)


# @scenario SC-harness-premise-2
def test_a_premise_that_holds_skips_nothing_and_one_that_does_not_skips_with_the_editors_line():
    premise.skip_unless(True, REFUSED)
    with pytest.raises(pytest.skip.Exception) as raised:
        premise.skip_unless(False, REFUSED)
    assert REFUSED in str(raised.value)
