"""The user's controls over the containment: the Options > AI radio and its
probe line, the Containment info row of the Alt-A menu, and the pane header's
words.

Options > AI has a Containment radio (Strict, Standard, Off) with one line
under it that says what this machine can hold.  The radio shows the mode in
force and Ok keeps only a mode the user changed, so a session started with
XWPE_AI_CONTAIN never turns the environment into configuration.  Alt-A I
prints the full report into the pane.  The header ends with a word: a sandbox
whose helper is missing is "contained (partial)", and UNCONTAINED (the system
holds nothing, or the mode is Off) is written in the error colour.

Every assertion reads the config file on disk, the marks the dialog draws, the
pane's words or the editor's own trace, never the sources and never which
widget has the focus.
"""
import os

import pytest
import test_ai_options_persist as persist
from contain_support import agent_env, read_text, run_commands, wait_until_done, SEED
from host_tools import needs
from build_config import requires
from wpe_driver import WpeSession, ALT, pane_text_with_history, wait_sandbox_line

# The system's own name, as the editor words it in the report line: the
# kernel's (Linux, Darwin, FreeBSD).
SYSTEM_NAME = os.uname().sysname

pytestmark = requires("enable-ai")

KEY = "AIContain"
NO_SANDBOX = {"XWPE_AI_CONTAIN_FORCE": "none"}
RADIO_LABELS = ("Strict", "Standard", "Off")
TAB_LIMIT = 14                    # more Tab presses than the dialog has stops
FOCUS_BG = "magenta"              # the background the dialog gives the widget that has the focus
DIALOG_FIRST_ROW, DIALOG_LAST_ROW = 2, 24
HEADER_START = "[AI: mock"
TASK_START = "[agent] task:"       # the line under the header, in the plain colour


def _session(tmp_path, home, **env):
    base = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
    base.update(env)
    return persist.session(tmp_path, home, **base)


def _focus_label(s):
    """The words the dialog's focus sits on (its cells have the focus
    background), "" when none can be read.  Only used to walk the keyboard to
    the radio; what a row asserts is the mark and the file."""
    for y in range(DIALOG_FIRST_ROW, DIALOG_LAST_ROW):
        row = s.screen.buffer[y]
        cols = [x for x in range(len(row)) if row[x].bg == FOCUS_BG and row[x].data != " "]
        if cols:
            return "".join(row[x].data for x in range(cols[0], cols[-1] + 1))
    return ""


def _choose_radio(s, label):
    """Walk the keyboard to the Containment group with Tab, to `label` with
    Right (the three choices lie in one row, as the Agent engine's do), and
    select it with Space; the mark is the proof."""
    for _ in range(TAB_LIMIT):
        if _focus_label(s) in RADIO_LABELS:
            break
        s.key("\t", delay=0.3)
    for _ in range(len(RADIO_LABELS)):
        if _focus_label(s) == label:
            break
        s.key("\033[C", delay=0.3)
    s.key(" ", delay=0.3)
    assert persist.radio_marked(s.display(), label), \
        "the keyboard did not reach %r:\n%s" % (label, "\n".join(s.display()))


# @scenario SC-ai-contain-p9-radio
def test_the_radio_offers_three_modes_and_standard_is_the_default(tmp_path):
    home = str(tmp_path / "home")
    with _session(tmp_path, home) as s:
        disp = persist.open_dialog(s)
        row = persist.row_with(disp, "Containment:")
        assert "Strict" in row and "Standard" in row and "Off" in row, "\n".join(disp)
        assert persist.radio_marked(disp, "Standard"), "\n".join(disp)
        assert not persist.radio_marked(disp, "Strict") and not persist.radio_marked(disp, "Off")
        persist.press_cancel(s)


# @scenario SC-ai-contain-p9-file
@pytest.mark.parametrize("mode,label", [("strict", "Strict"), ("off", "Off")])
def test_a_saved_mode_marks_its_radio_and_ok_on_it_keeps_it(tmp_path, mode, label):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["%s : %s" % (KEY, mode)])
    with _session(tmp_path, home) as s:
        disp = persist.open_dialog(s)
        assert persist.radio_marked(disp, label), "\n".join(disp)
        persist.press_ok(s)
    assert persist.xwperc_value(persist.read_xwperc(home), KEY) == mode


# @scenario SC-ai-contain-p9-keyboard
def test_the_keyboard_selects_a_mode_and_ok_writes_it(tmp_path):
    home = str(tmp_path / "home")
    with _session(tmp_path, home) as s:
        persist.open_dialog(s)
        _choose_radio(s, "Off")
        persist.press_ok(s)
    assert persist.xwperc_value(persist.read_xwperc(home), KEY) == "off"
    with _session(tmp_path, home) as s:
        persist.open_dialog(s)
        _choose_radio(s, "Standard")
        persist.press_ok(s)
    assert persist.xwperc_value(persist.read_xwperc(home), KEY) is None, \
        "the default mode was written as if it were a choice"


# @scenario SC-ai-contain-p9-cancel
def test_cancel_leaves_the_mode_and_the_file_alone(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["%s : strict" % KEY])
    before = persist.read_xwperc_bytes(home)
    with _session(tmp_path, home) as s:
        persist.open_dialog(s)
        _choose_radio(s, "Off")
        persist.press_cancel(s)
    assert persist.read_xwperc_bytes(home) == before


# @scenario SC-ai-contain-p9-env
def test_the_environment_mode_is_shown_and_never_becomes_configuration(tmp_path):
    home = str(tmp_path / "home")
    with _session(tmp_path, home, XWPE_AI_CONTAIN="strict") as s:
        disp = persist.open_dialog(s)
        assert persist.radio_marked(disp, "Strict"), "\n".join(disp)
        assert "Containment (env):" in "\n".join(disp), "\n".join(disp)
        persist.press_ok(s)
    assert persist.xwperc_value(persist.read_xwperc(home), KEY) is None, \
        "Ok on an untouched radio turned the environment's mode into configuration"


# @scenario SC-ai-contain-p9-probe-none
def test_the_line_under_the_radio_says_a_system_that_holds_nothing(tmp_path):
    home = str(tmp_path / "home")
    with _session(tmp_path, home, **NO_SANDBOX) as s:
        disp = persist.open_dialog(s)
        row = persist.row_with(disp, "this system:")
        assert "this system: none (%s): environment and limits only" % SYSTEM_NAME in row, "\n".join(disp)
        persist.press_cancel(s)


# @scenario SC-ai-contain-p9-probe-held
@needs("fact:namespaces")
def test_the_line_under_the_radio_names_what_this_system_holds(tmp_path):
    home = str(tmp_path / "home")
    with _session(tmp_path, home) as s:
        disp = persist.open_dialog(s)
        row = persist.row_with(disp, "this system:")
        assert "this system: namespaces" in row, "\n".join(disp)
        assert "environment and limits only" not in row, row
        persist.press_cancel(s)


# @scenario SC-ai-contain-p9-probe-pasta
@needs("fact:namespaces")
def test_a_system_without_the_network_wrapper_says_no_pasta(tmp_path):
    home = str(tmp_path / "home")
    with _session(tmp_path, home, XWPE_AI_CONTAIN_FORCE="no-pasta") as s:
        disp = persist.open_dialog(s)
        row = persist.row_with(disp, "system: namespaces")      # the short form, so that the reason fits
        assert "pasta" not in row, "\n".join(disp)
        assert "passt fails here" in row, "the seam stands for a pasta that is there:\n" + "\n".join(disp)
        persist.press_cancel(s)


def _open_info(s):
    s.key(ALT.AI, delay=0.8)
    menu = "\n".join(s.display())
    s.key("i", delay=0.8)
    wait_sandbox_line(s)                  # the report is printed when the editor's probe ends
    return menu


# @scenario SC-ai-contain-p9-info
def test_the_menu_row_prints_the_report_into_the_pane(tmp_path):
    env = agent_env(tmp_path, "DONE ok", **NO_SANDBOX)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        menu = _open_info(s)
        text = "\n".join(pane_text_with_history(s, [
            "[AI] containment: standard (Options > AI, AIContain)",
            "[AI] this system: none (%s): environment and limits only" % SYSTEM_NAME,
            "[AI] commands: fs=none net=uncontrolled",
            "[AI] test seam: XWPE_AI_CONTAIN_FORCE=none"]))
    assert "Containment info" in menu and "Alt-A I" in menu, menu
    assert "[AI] containment: standard (Options > AI, AIContain)" in text, text
    assert "[AI] this system: none (%s): environment and limits only" % SYSTEM_NAME in text, text
    assert "[AI] commands: fs=none net=uncontrolled" in text, text
    assert "[AI] test seam: XWPE_AI_CONTAIN_FORCE=none" in text, text
    assert "agent containment info lines=" in read_text(tmp_path / "ai.trace")


NO_LOCK_CALLS = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap", "XWPE_TEST_FAULT": "contain-no-lock-calls:1"}


def test_a_helper_that_can_restrict_nothing_keeps_no_command_from_running(tmp_path):
    """macOS and the BSDs: the helper is there to end a command with the editor and has no calls to hold it with.
    The command runs, as it does there with no helper, and is not refused as one the helper failed to hold."""
    outs, trace, finished = run_commands(tmp_path, ["echo it-$((40 + 2))-ran"], env_extra=NO_LOCK_CALLS)
    assert finished and "it-42-ran" in outs[0], (outs, trace[-1500:])
    assert "contain keeper: no helper" not in read_text(tmp_path / "ui.trace")


def test_a_helper_that_can_restrict_nothing_is_not_called_a_sandbox(tmp_path):
    with WpeSession(str(tmp_path), SEED, env_extra=agent_env(tmp_path, "DONE ok", **NO_LOCK_CALLS)) as s:
        _open_info(s)
        none = "[AI] this system: none (%s): environment and limits only" % SYSTEM_NAME
        text = "\n".join(pane_text_with_history(s, [none, "[AI] commands: fs=none net=uncontrolled"]))
    assert none in text and "[AI] commands: fs=none net=uncontrolled" in text, text


# @scenario SC-ai-contain-p9-info-mode
def test_the_info_row_says_where_the_mode_came_from(tmp_path):
    env = agent_env(tmp_path, "DONE ok", XWPE_AI_CONTAIN="strict", **NO_SANDBOX)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_info(s)
        text = "\n".join(pane_text_with_history(s, ["[AI] containment: strict (set by XWPE_AI_CONTAIN)"]))
    assert "[AI] containment: strict (set by XWPE_AI_CONTAIN)" in text, text


def _header_row(s):
    return next((y for y, ln in enumerate(s.display()) if HEADER_START in ln), None)


def _run_once(tmp_path, env_extra):
    """One agent run to its end; the header's row style and its words, and the trace."""
    env = agent_env(tmp_path, "DONE ok", **env_extra)
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("go"); s.key("\r", delay=0.4)
        wait_until_done(s, trace)
        s._drain(1.0)
        text = "\n".join(pane_text_with_history(s, [HEADER_START, TASK_START]))
        y = _header_row(s)
        task_y = next((i for i, ln in enumerate(s.display()) if TASK_START in ln), None)
        style = None
        if y is not None and task_y is not None:
            cell = s.screen.buffer[y][s.display()[y].index(HEADER_START)]
            ref = s.screen.buffer[task_y][s.display()[task_y].index(TASK_START)]
            style = (cell.fg, cell.bg, ref.fg, ref.bg)
    return text, style, read_text(trace)


# @scenario SC-ai-contain-p9-header-partial
@needs("fact:namespaces")
def test_a_sandbox_without_its_helper_says_partial_not_contained(tmp_path):
    text, _, trace = _run_once(tmp_path, {"XWPE_AI_CONTAIN_FORCE": "naive-pid1"})
    assert "| contained (no helper)]" in text, text
    assert "agent containment=contained (no helper)" in trace, trace


# @scenario SC-ai-contain-p9-header-off
def test_the_mode_off_says_uncontained_in_the_error_colour(tmp_path):
    text, style, trace = _run_once(tmp_path, {"XWPE_AI_CONTAIN": "off"})
    assert "| UNCONTAINED]" in text, text
    assert "agent containment=UNCONTAINED" in trace, trace
    assert style is not None, "the header or the task line was not on screen"
    fg, bg, ref_fg, ref_bg = style
    assert (fg, bg) != (ref_fg, ref_bg), \
        "the UNCONTAINED header has the colour of the hint lines: %r" % (style,)


# @scenario SC-ai-contain-p9-header-held
@needs("fact:namespaces")
def test_a_held_header_keeps_the_plain_colour(tmp_path):
    text, style, _ = _run_once(tmp_path, {})
    assert "| contained]" in text, text
    assert style is not None
    fg, bg, ref_fg, ref_bg = style
    assert (fg, bg) == (ref_fg, ref_bg), "a held header changed colour: %r" % (style,)
