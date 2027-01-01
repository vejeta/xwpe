"""Borland "User Screen" (Alt-F5) regression tests for wpe (terminal mode).

Alt-F5 leaves the editor and replays the running program's OWN full screen --
the raw bytes it wrote to its terminal -- then waits for a keypress before
returning to the editor (e_t_user_screen, we_term.c).  Unlike the line-oriented
Messages panel this can show a program that PAINTS (cursor positioning, ANSI
colour); here we assert the simpler, deterministic case: after a Ctrl-F9 Run the
User Screen shows the program's COMPUTED output and a return prompt, and a key
returns to the editor.

This is part of the #158 console-input coverage (Ctrl-F9 Run and the Alt-F5
shortcut).  Esc-U / Alt-U (the Run accelerator) and Ctrl-F9 are covered by
tests/test_menu_run.py; this file locks in the Alt-F5 User Screen.

Run: tests/.venv/bin/python -m pytest -v tests/test_user_screen.py
Requires: gcc.
"""
import os
import pty

import pyte

import gui_owner
from test_utf8_border import SafeScreen

WPE_BIN = os.environ.get('WPE_BIN') or os.path.join(os.path.dirname(__file__), '..', 'wpe')

CTRL_F9 = '\033[20;5~'    # kf33 -> Run
ALT_F5 = '\033\033[15~'  # Esc + F5 -> Alt-F5 (User Screen) via the Esc meta prefix

# 6*7 = 42 is computed at runtime, so "USERSCR42" exists only in the program's
# OUTPUT -- never in the source the editor shows -- proving the program ran and
# the User Screen replayed its real output.
PROG = ('#include <stdio.h>\n'
        'int main(void){ printf("USERSCR%d\\n", 6 * 7); return 0; }\n')
RAN = "USERSCR42"
PROMPT = "press any key to return"
RUN_ENDED = "Return-Code: 0"
RUN_END_S = 40


def _run_keys(workdir, keys, settle=0.6):
    """Seed t.c with PROG, run wpe, send keys, return (screen_text, alive)."""
    with open(os.path.join(workdir, 't.c'), 'w') as fh:
        fh.write(PROG)
    screen = SafeScreen(80, 30)
    stream = pyte.Stream(screen)
    master_fd, slave_fd = pty.openpty()
    owned = gui_owner.Terminal.start(
        gui_owner.current(), WPE_BIN, ['t.c'], workdir, workdir,
        master_fd, slave_fd, (80, 30),
        on_output=gui_owner.screen_feeder(stream),
        read_in_waits=True)
    proc = owned.proc
    os.close(slave_fd)

    def drain(timeout):
        gui_owner.read_for(timeout, "the editor's answer")

    try:
        drain(1.3)
        for key in keys:
            os.write(master_fd, key.encode())
            drain(0.8)
            if key == CTRL_F9:
                # A key sent while the program runs is the program's.
                gui_owner.wait_for(lambda: RUN_ENDED in "\n".join(screen.display), "the end of the run",
                                   RUN_END_S, state_fn=lambda: "\n".join(screen.display))
        drain(settle)
        text = "\n".join(screen.display)
        alive = proc.poll() is None
    finally:
        owned.end_for_row()
        os.close(master_fd)
    return text, alive


# @scenario SC-compile-03
def test_alt_f5_shows_program_user_screen(tmp_path):
    """Ctrl-F9 Run then Alt-F5 replays the program's computed output full-screen
    with a return prompt."""
    text, alive = _run_keys(str(tmp_path), [CTRL_F9, ALT_F5])
    assert alive, "wpe died on Alt-F5 (User Screen):\n%s" % text
    assert RAN in text, \
        "Alt-F5 should replay the program's computed output, got:\n%s" % text
    assert PROMPT in text.lower(), \
        "Alt-F5 User Screen should show a 'press any key to return' prompt:\n%s" % text


# @scenario SC-compile-03
def test_alt_f5_key_returns_to_editor(tmp_path):
    """A keypress on the User Screen returns to the editor (prompt gone, the
    menu bar / source is back)."""
    text, alive = _run_keys(str(tmp_path), [CTRL_F9, ALT_F5, '\n'])
    assert alive, "wpe died returning from the User Screen:\n%s" % text
    assert PROMPT not in text.lower(), \
        "after a key the User Screen prompt should be gone, got:\n%s" % text
    assert ("File" in text and "Edit" in text) or "main" in text, \
        "a key should return to the editor (menu bar / source), got:\n%s" % text
