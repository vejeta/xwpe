"""A Save As window left by its close box, with Save Options in the way, or asked to quit, leaves the editor's options be.

tests/test_fm_options_kept.py walks five ways out of File > Save As.  Three were not walked:
- the close box of the window (a click on its cross);
- Save Options from the menu while the window is up, then Esc twice;
- a request to quit while the window is up: the quit box must still name the wastebasket (the option that asks
  to empty it is the editor's, not the save mode's).
Each is held by effect: a plain File Manager's Alt-R afterwards puts the file into the wastebasket; the quit box
names the wastebasket.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_fm_save_as_ways_out.py
"""
import os

from test_file_manager_copy import DEFAULT, _seed
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

SEED = "int main(void){return 0;}\n"
VICTIM = "victim.txt"
CROSS = "✕"
ESC = "\033"
F10 = "\033[21~"                   # the menu bar
CLICK_LEFT = "\033[<0;%d;%dM"
RELEASE = "\033[<0;%d;%dm"
# Save Options asks in a field; an option file whose path is longer than the field is shown whole, to say Yes to.
SAVE_OPTIONS_ASKS = ("Save Option File", "Save the options to")


def _screen(s):
    return "\n".join(s.display())


def _save_as(s):
    s.menu(ALT.FILE, "a")
    assert wait_screen(s, "Directory:", tmo=10), _screen(s)


def _plain_file_manager_removes(s, tmp_path):
    s.menu(ALT.FILE, "m", delay=1.2)
    s.key("\033f", delay=0.8)                  # Alt-F: the Files list
    s.key("\033[B", delay=0.4)                 # t.c, then victim.txt
    s.key("\033r", delay=0.5)                  # Alt-R: Remove
    basket = tmp_path / ".wastebasket"
    assert wait_until(s, lambda: basket.is_dir() and VICTIM in os.listdir(basket), 10, what="the file in the wastebasket"), \
        "the file is not in the wastebasket (%s): %s" % (os.listdir(basket) if basket.is_dir() else None, _screen(s))
    assert not (tmp_path / VICTIM).exists()


def _session(tmp_path):
    (tmp_path / VICTIM).write_text("keep me\n")
    return WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=24, env_extra={"HOME": str(tmp_path)})


# @scenario SC-unsaved-text-78
def test_a_file_removed_after_the_save_as_window_was_closed_by_its_cross_goes_to_the_wastebasket(tmp_path):
    with _session(tmp_path) as s:
        _save_as(s)
        row = next(i for i, line in enumerate(s.display()) if CROSS in line and "File-Manager" in line)
        col = s.display()[row].index(CROSS)
        s.key(CLICK_LEFT % (col + 1, row + 1), delay=0.2)
        s.key(RELEASE % (col + 1, row + 1), delay=0.8)
        assert wait_until(s, lambda: "Directory:" not in _screen(s), 10, what="the window to close"), _screen(s)
        _plain_file_manager_removes(s, tmp_path)


# @scenario SC-unsaved-text-78
def test_a_file_removed_after_save_options_with_the_save_as_window_up_goes_to_the_wastebasket(tmp_path):
    with _session(tmp_path) as s:
        _save_as(s)
        # Alt-O does not open the menu from the window (it types into the name); F10 and a click on Options do.
        s.key(F10, delay=1.0)
        col = s.display()[0].index("Options")
        s.key(CLICK_LEFT % (col + 3, 1), delay=0.2)
        s.key(RELEASE % (col + 3, 1), delay=0.8)
        s.key("\033[B", delay=0.4)                 # from Adjust Colors to Save Options
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: any(words in _screen(s) for words in SAVE_OPTIONS_ASKS), 10,
                          what="the question of Save Options"), "Save Options did not ask:\n" + _screen(s)
        s.key(ESC, delay=0.8)                      # leaves the question
        s.key(ESC, delay=0.8)                      # leaves the window
        assert wait_until(s, lambda: "Directory:" not in _screen(s), 10, what="the window to close"), _screen(s)
        _plain_file_manager_removes(s, tmp_path)


# @scenario SC-unsaved-text-78
def test_the_quit_box_names_the_wastebasket_while_the_save_as_window_is_up(tmp_path):
    _seed(str(tmp_path), DEFAULT, {})
    basket = tmp_path / ".wastebasket"
    basket.mkdir()
    (basket / "old.txt").write_text("thrown away\n")
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=24, env_extra={"HOME": str(tmp_path)}) as s:
        _save_as(s)
        s.key("\033x", delay=0.8)                  # Alt-X: a request to quit
        assert wait_screen(s, "wastebasket", tmo=10), "the quit box does not name the wastebasket:\n" + _screen(s)
