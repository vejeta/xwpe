"""What the terminal driver gives its editor, and what it does when it ends it.

WpeSession starts the editor through the process owner (tests/gui_owner.py),
which gives it an allow-listed environment, a pty of the session's size as its
controlling terminal and an end that always runs.  The rows here start a
stand-in for the editor (tests/test_gui_owner.py run as a program) and read
what it records, so they need no display and no built editor.
"""
import os
import re
import shlex
import sys

import pytest

import build_config
import gui_owner
import test_gui_owner as owner_rows
import wpe_driver
from test_debugger_integration import gdb_interface  # noqa: F401  (the fixture under test)
from test_debugger_integration import GDB_INTERFACE_ENV
from test_gui_owner import owner  # noqa: F401  (an owner of the row's own)

SESSION_COLS, SESSION_ROWS = 100, 40
WAIT_FOR_RECORD_S = owner_rows.READY_S


def _write_leaker_launcher(folder, comm):
    """An executable a session takes for the editor binary: it leaves a child
    behind that ignores SIGTERM, as an editor that left a debugger would."""
    path = os.path.join(str(folder), "leaker-editor")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("#!/bin/sh\nexec %s -E -s %s --leaker %s\n" % (
            shlex.quote(sys.executable), shlex.quote(owner_rows.THIS),
            shlex.quote(comm)))
    os.chmod(path, 0o755)
    return path


@pytest.fixture
def recording_editor(tmp_path, monkeypatch):
    """The session's editor binary replaced by the recording stand-in; the
    folder its records go to."""
    records = tmp_path / "records"
    monkeypatch.setattr(wpe_driver, "WPE_BIN",
                        owner_rows._write_launcher(tmp_path, records))
    work = tmp_path / "work"
    work.mkdir()
    return records, str(work)


def _session(work, **kwargs):
    """A session on the stand-in, which draws nothing, so no wait."""
    return wpe_driver.WpeSession(work, "int main(void){}\n", wait=0.2, **kwargs)


# @scenario SC-harness-owner-68
def test_a_session_editor_has_the_sessions_size_and_no_size_variables(
        recording_editor, monkeypatch):
    """The pty is the size the session asked for, and a LINES or COLUMNS in
    the row's environment (or the machine's) never reaches the editor."""
    records, work = recording_editor
    monkeypatch.setenv("LINES", "7")
    with _session(work, cols=SESSION_COLS, rows=SESSION_ROWS,
                  env_extra={"COLUMNS": "9"}):
        rec = owner_rows._wait_record(records)
    assert rec["size"] == "%dx%d" % (SESSION_COLS, SESSION_ROWS)
    assert not rec["names"] & {"LINES", "COLUMNS"}


# @scenario SC-harness-owner-69
def test_a_session_resize_reaches_the_editor_as_a_window_change(recording_editor):
    records, work = recording_editor
    with _session(work) as session:
        owner_rows._wait_record(records)
        session.resize(90, 25)
        gui_owner.wait_for(
            lambda: owner_rows._read_record(records)["winch"],
            "the editor to see the new size", WAIT_FOR_RECORD_S)


# @scenario SC-harness-owner-70
def test_a_session_takes_one_more_variable_only_when_it_names_it(
        recording_editor, monkeypatch):
    records, work = recording_editor
    monkeypatch.setenv("TPDE_KEY", "s3cret-value")
    monkeypatch.setenv("TPDE_OTHER", "not-asked-for")
    with _session(work, inherit=("TPDE_KEY",)):
        rec = owner_rows._wait_record(records)
    assert "TPDE_KEY" in rec["names"]
    assert "TPDE_OTHER" not in rec["names"]
    assert "s3cret" not in "".join(rec["values"].values())


# @scenario SC-harness-owner-71
def test_a_session_row_can_remove_the_key_style(recording_editor):
    """None in env_extra removes the variable the owner sets (the first-run
    question and the rows of another key style need the editor to have none)."""
    records, work = recording_editor
    with _session(work, env_extra={"XWPE_KEYS": None}):
        rec = owner_rows._wait_record(records)
    assert "XWPE_KEYS" not in rec["names"]


# @scenario SC-harness-owner-76
def test_a_trace_the_machine_asks_for_reaches_the_editor_and_the_rows_own_wins(
        recording_editor, monkeypatch):
    """A developer or CI step that sets XWPE_UI_TRACE for the whole run gets
    the editor's trace; a row that sets its own trace gets that one."""
    records, work = recording_editor
    monkeypatch.setenv("XWPE_UI_TRACE", "/machine/trace")
    with _session(work) as session:
        rec = owner_rows._wait_record(records)
        assert session.ui_trace == "/machine/trace"
    assert rec["names"] >= {"XWPE_UI_TRACE"}
    other = os.path.join(os.path.dirname(work), "work2")
    os.mkdir(other)
    with _session(other, env_extra={"XWPE_UI_TRACE": "/row/trace"}) as session:
        assert session.ui_trace == "/row/trace"


# @scenario SC-harness-owner-77
def test_a_session_with_the_real_login_gets_the_links_and_no_key(
        recording_editor, monkeypatch, tmp_path):
    """real_login links the login and nothing else: a key of the machine's
    reaches only a row that names it (the live ones).  Only names are read."""
    records, work = recording_editor
    fake_home = tmp_path / "home"
    fake_home.mkdir()
    (fake_home / ".claude").mkdir()
    monkeypatch.setenv("HOME", str(fake_home))
    monkeypatch.setenv("ANTHROPIC_API_KEY", "planted-fake-value")
    with _session(work, real_login=True):
        rec = owner_rows._wait_record(records)
    assert "ANTHROPIC_API_KEY" not in rec["names"]
    assert os.path.islink(os.path.join(work, ".claude"))


def _write_dump_launcher(folder, fifo):
    """An executable an EditSession takes for the editor: it speaks the dump
    protocol and, released through the named pipe, writes one more dump as
    it leaves."""
    path = os.path.join(str(folder), "dump-editor")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("#!/bin/sh\nexec %s -E -s %s --dump-editor %s\n" % (
            shlex.quote(sys.executable), shlex.quote(owner_rows.THIS),
            shlex.quote(str(fifo))))
    os.chmod(path, 0o755)
    return path


# @scenario SC-harness-owner-80
def test_a_dump_an_editor_writes_as_it_leaves_reaches_the_edit_session(tmp_path):
    """The last dump is written when the owner waits for the editor's end,
    after every read the owner makes before that wait
    (test_gui_owner.hold_the_last_write), so only the read after the end can
    take it."""
    from edit_model.oracle import EditSession
    fifo = tmp_path / "go"
    os.mkfifo(str(fifo))
    work = tmp_path / "work"
    work.mkdir()
    with EditSession(str(work), "a\n",
                     binary=_write_dump_launcher(tmp_path, fifo)) as s:
        assert not s.reader.dumps
        owner_rows.hold_the_last_write(s.owned, str(fifo))
    assert [d.seq for d in s.reader.dumps] == [1], \
        "the dump written on the way out was lost: %r" % s.reader.dumps


# The gear a tool pane's title carries: three bytes in UTF-8, the shape of the
# character a read cut on a loaded machine (the AI pane's and Messages' title
# rows), followed by the frame line drawn after it.
CUT_GLYPH = "⚙"
AFTER_GLYPH = "qk"
REPLACEMENT = "\ufffd"
READ_S = 10


def _read_through(s, size):
    """Wait until the session has read @size bytes of its terminal in all."""
    assert wpe_driver.wait_until(s, lambda: len(s.raw) >= size, READ_S,
                                 what="%d bytes read from the terminal" % size), \
        "the session read %d of %d bytes" % (len(s.raw), size)


def _cut_glyph_shown(display):
    """The screen's text, and whether it holds the glyph whole with the frame
    after it in place and no replacement mark."""
    text = "\n".join(display)
    return text, (CUT_GLYPH + AFTER_GLYPH in text and REPLACEMENT not in text)


# @scenario SC-harness-owner-111
def test_a_character_cut_between_two_reads_reaches_the_session_screen_whole(
        recording_editor):
    """The session's screen gets a character the terminal handed over in two
    reads as one character.  Decoded read by read, the cut halves became
    replacement marks: every cell after them on that write moved right, and
    as the editor redraws only what changed, a title row lost its corner and
    a pane was read through its neighbour's columns until something redrew
    it.  The first read here holds the first byte alone, as a loaded machine
    gives it."""
    records, work = recording_editor
    glyph = CUT_GLYPH.encode("utf-8")
    with _session(work) as s:
        owner_rows._wait_record(records)
        start = len(s.raw)
        os.write(s.slave_fd, glyph[:1])
        _read_through(s, start + 1)
        os.write(s.slave_fd, glyph[1:] + AFTER_GLYPH.encode("ascii"))
        _read_through(s, start + len(glyph) + len(AFTER_GLYPH))
        text, whole = _cut_glyph_shown(s.display(drain=0))
    assert whole, "the cut character did not reach the screen whole:\n" + text


# @scenario SC-harness-owner-112
def test_a_character_cut_between_two_reads_reaches_the_edit_session_screen_whole(tmp_path):
    """The edit-model session paints the reads the owner hands it on its own
    screen: a character cut between two reads is painted whole there too."""
    from edit_model.oracle import EditSession
    fifo = tmp_path / "go"
    os.mkfifo(str(fifo))
    work = tmp_path / "work"
    work.mkdir()
    glyph = CUT_GLYPH.encode("utf-8")
    with EditSession(str(work), "a\n",
                     binary=_write_dump_launcher(tmp_path, fifo)) as s:
        s._feed_screen(glyph[:1])
        s._feed_screen(glyph[1:] + AFTER_GLYPH.encode("ascii"))
        text, whole = _cut_glyph_shown(s.display())
        owner_rows.hold_the_last_write(s.owned, str(fifo))
    assert whole, "the cut character did not reach the screen whole:\n" + text


@pytest.mark.parametrize("gdb_interface", ["mi", "cli"], indirect=True)
# @scenario SC-harness-owner-72
def test_the_gdb_interface_a_row_asks_for_reaches_its_session_editor(
        gdb_interface, recording_editor):
    """The rows of test_debugger_integration.py say which gdb interface they
    drive in a fixture; an editor that is given nothing of the test
    process's environment must still get it, or every machine-interface row
    would quietly run the line interface."""
    records, work = recording_editor
    with _session(work):
        rec = owner_rows._wait_record(records)
    assert rec["values"].get(GDB_INTERFACE_ENV) == gdb_interface, \
        "the editor was not told the interface: %r" % rec["values"].get(GDB_INTERFACE_ENV)


def _wait_for_the_left_child(s):
    """Wait until the stand-in's child says it is running on the session's
    terminal.  Before that the stand-in has not left anything: a session
    closed earlier ends it with nothing behind, and the row would prove
    nothing about a leak."""
    said = owner_rows.GRANDCHILD_LINE.encode("ascii")
    assert wpe_driver.wait_until(s, lambda: said in bytes(s.raw), WAIT_FOR_RECORD_S,
                                 what="the stand-in's child to say it started"), \
        "the stand-in's child never said it started:\n%r" % bytes(s.raw)


# @scenario SC-harness-owner-73
def test_a_session_that_left_something_does_not_hide_the_rows_own_failure(
        tmp_path, monkeypatch, owner):
    """Closing a session whose editor left a process behind ends it and holds
    the leak for the row's end: the exit of a `with` block raises nothing
    that would replace the failure the row itself had."""
    monkeypatch.setattr(wpe_driver, "WPE_BIN",
                        _write_leaker_launcher(tmp_path, owner_rows.LEAK_COMM))
    work = tmp_path / "work"
    work.mkdir()
    previous = gui_owner._CURRENT
    gui_owner.install(owner)
    before = owner.ledger.pids()
    try:
        with pytest.raises(AssertionError, match="the row's own failure"):
            with _session(str(work)) as s:
                _wait_for_the_left_child(s)
                raise AssertionError("the row's own failure")
        with pytest.raises(gui_owner.LeakedProcesses) as raised:
            owner.end_since(before)
        if gui_owner.IS_LINUX:
            assert owner_rows.LEAK_COMM in str(raised.value)
        else:
            # A system with no prctl keeps the interpreter's name for the
            # stand-in: the report still names the leaked process by its pid.
            assert re.search(r"pid \d+ comm ", str(raised.value)), \
                str(raised.value)
    finally:
        gui_owner.install(previous)


# ---- the name the editor under test is started by ----

# @scenario SC-harness-owner-plain-editor
@pytest.mark.parametrize("environ,right", [
    ({"WPE_BIN": "/b/we"}, "/b/wpe"), ({"WPE_BIN": "we"}, "wpe"), ({"WPE_BIN": "/b/wpe", "XWPE_BIN": "/b/xwe"}, "/b/xwpe")],
    ids=["we", "no-folder", "xwe"])
def test_a_suite_given_the_plain_editor_is_told_the_right_name(environ, right):
    """As "we" the programming layer is off: rows fail for nothing, or pass and test nothing."""
    said = build_config.plain_editor_named(environ)
    assert said.endswith("use " + right) and "programming layer is off" in said and "\n" not in said, said


@pytest.mark.parametrize("environ", [
    {}, {"WPE_BIN": ""}, {"WPE_BIN": "/we/wpe"}, {"WPE_BIN": "/b/wpe-asan", "XWPE_BIN": "/b/xwpe"}, {"WE_BIN": "/b/we"}],
    ids=["none", "empty", "folder-we", "asan", "a-rows-own"])
def test_every_other_name_is_taken(environ):
    assert build_config.plain_editor_named(environ) is None


# ---- the bytes a terminal in the session's locale sends ----

# A locale no machine has: setlocale(LC_ALL, "") fails on it and the editor
# stays in the C locale.
MISSING_LOCALE = "xx_YY.iso885915"


def _system_env(env, bare_codec=None):
    """The environment @env with each locale spelled as this system spells it
    (macOS has de_DE.ISO8859-1 where glibc has de_DE), or a skip that names the
    language and the codeset this system has no locale for: the row would
    otherwise test the C locale."""
    try:
        return wpe_driver.system_locale_env(env, bare_codec,
                                            missing=(MISSING_LOCALE,))
    except wpe_driver.LocaleNotHere as gone:
        pytest.skip(str(gone))


# Each environment is the one the editor runs with, as the owner gives it.
@pytest.mark.parametrize("env,codec", [
    ({}, "utf-8"),
    ({"LC_ALL": "C"}, "utf-8"),
    ({"LC_ALL": "POSIX"}, "utf-8"),
    ({"LC_ALL": "C.UTF-8"}, "utf-8"),
    ({"LC_ALL": "en_US.UTF-8", "LANG": "en_US.UTF-8"}, "utf-8"),
    ({"LC_ALL": "en_US.iso885915", "LANG": "en_US.UTF-8"}, "iso8859-15"),
    ({"LC_ALL": "ru_RU.koi8r"}, "koi8-r"),
    ({"LC_ALL": "th_TH.tis620"}, "tis-620"),
    # A locale named without its codeset has the one the C library gives it.
    ({"LC_ALL": "de_DE"}, "iso8859-1"),
    ({"LC_ALL": "ru_RU"}, "iso8859-5"),
    ({"LC_ALL": "th_TH"}, "tis-620"),
    # The editor resolves LC_ALL, then LC_CTYPE, then LANG.
    ({"LC_ALL": "en_US.UTF-8", "LC_CTYPE": "en_US.iso885915"}, "utf-8"),
    ({"LC_CTYPE": "en_US.iso885915", "LANG": "en_US.UTF-8"}, "iso8859-15"),
    ({"LANG": "ru_RU.koi8r"}, "koi8-r"),
    ({"LC_CTYPE": "C", "LANG": "ru_RU.koi8r"}, "utf-8"),
    # A locale the machine lacks, in any category, leaves the editor in C.
    ({"LC_ALL": MISSING_LOCALE}, "utf-8"),
    ({"LC_CTYPE": "en_US.iso885915", "LANG": MISSING_LOCALE}, "utf-8"),
    ({"LC_CTYPE": "en_US.iso885915", "LC_MESSAGES": MISSING_LOCALE}, "utf-8"),
], ids=lambda value: str(value))
def test_the_driver_types_in_the_codeset_the_editor_resolves(env, codec):
    assert wpe_driver.typing_codec(_system_env(env, bare_codec=codec)) == codec


# What `locale -a` lists on macOS for the languages the rows name: every
# locale has its codeset in its name, spelled in capitals, and none is bare.
MAC_LOCALES = ("C", "POSIX", "de_DE.ISO8859-1", "de_DE.ISO8859-15", "de_DE.UTF-8",
               "en_US.ISO8859-15", "en_US.UTF-8", "ru_RU.KOI8-R", "ru_RU.ISO8859-5",
               "th_TH.ISO8859-11", "th_TH.UTF-8")


@pytest.fixture
def mac_locales(monkeypatch):
    """The driver's three questions to the system answered as macOS answers
    them: which names exist, whether the C library takes one, its codeset."""
    def resolves(env):
        return env["LC_ALL"] in MAC_LOCALES

    def codeset(env):
        name = env["LC_ALL"]
        return name.split(".", 1)[1] if "." in name and name in MAC_LOCALES else "US-ASCII"

    monkeypatch.setattr(wpe_driver, "_system_locale_names", lambda: MAC_LOCALES)
    monkeypatch.setattr(wpe_driver, "editor_locale_resolves", resolves)
    monkeypatch.setattr(wpe_driver, "_system_charmap",
                        lambda name: codeset({"LC_ALL": name}))


@pytest.mark.parametrize("env,bare,spelled", [
    ({"LC_ALL": "de_DE"}, "iso8859-1", "de_DE.ISO8859-1"),
    ({"LC_ALL": "en_US.iso885915"}, None, "en_US.ISO8859-15"),
    ({"LC_ALL": "ru_RU"}, "iso8859-5", "ru_RU.ISO8859-5"),
    ({"LC_ALL": "ru_RU.koi8r"}, None, "ru_RU.KOI8-R"),
    ({"LC_ALL": "en_US.UTF-8"}, None, "en_US.UTF-8"),
])
def test_a_locale_is_spelled_as_the_system_spells_the_codeset_asked(mac_locales, env, bare, spelled):
    assert wpe_driver.system_locale_env(env, bare)["LC_ALL"] == spelled


def test_a_locale_the_system_has_no_codeset_of_is_a_named_absence(mac_locales):
    with pytest.raises(wpe_driver.LocaleNotHere, match="th_TH.*tis-620"):
        wpe_driver.system_locale_env({"LC_ALL": "th_TH.tis620"})


def test_a_lookup_that_cannot_run_is_an_error_and_not_a_missing_locale(monkeypatch):
    """The system's own tools failing is no sign the locale is absent: it must
    not read as a skip."""
    def broken(name):
        raise wpe_driver.LocaleLookupBroken("locale charmap did not run")
    monkeypatch.setattr(wpe_driver, "editor_locale_resolves", lambda env: True)
    monkeypatch.setattr(wpe_driver, "_system_charmap", broken)
    monkeypatch.setattr(wpe_driver, "_system_locale_names", lambda: ("de_DE.ISO8859-1",))
    with pytest.raises(wpe_driver.LocaleLookupBroken):
        wpe_driver.system_locale_env({"LC_ALL": "de_DE"}, "iso8859-1")


def test_c_posix_and_a_locale_no_machine_has_stay_as_named(mac_locales):
    env = {"LC_ALL": "C", "LANG": "POSIX", "LC_CTYPE": MISSING_LOCALE}
    assert wpe_driver.system_locale_env(env, missing=(MISSING_LOCALE,)) == env


def test_only_the_locale_variables_decide_the_codeset():
    env = {"LC_ALL": "en_US.iso885915", "LANG": "en_US.UTF-8", "HOME": "/x",
           "PATH": "/usr/bin", "LOCPATH": "/usr/lib/locale"}
    assert wpe_driver.locale_env(env) == {
        "LC_ALL": "en_US.iso885915", "LANG": "en_US.UTF-8",
        "LOCPATH": "/usr/lib/locale"}


def test_a_letter_is_one_byte_in_a_one_byte_locale_and_utf8_elsewhere():
    latin = wpe_driver.typing_codec(_system_env({"LC_ALL": "en_US.iso885915"}))
    assert wpe_driver.typed_bytes("é", latin) == b"\xe9"
    assert wpe_driver.typed_bytes("é", "utf-8") == b"\xc3\xa9"


def test_a_long_key_of_escape_sequences_is_never_cut_inside_one(tmp_path):
    """85 Right and one Down in one key are 258 bytes, more than a paste's
    chunk: cut inside the Down's sequence the editor would type "[B" into the
    file.  The key goes in one write, so the Z lands on the second line."""
    right, down = "\033[C", "\033[B"
    with wpe_driver.WpeSession(str(tmp_path), "a" * 100 + "\n" + "b" * 100 + "\n",
                               filename="t.txt") as w:
        w.key(right * 85 + down + "Z", delay=0.8)
        w.save()
        lines = w.text().splitlines()
    assert lines == ["a" * 100, "b" * 85 + "Z" + "b" * 15], lines


def test_a_letter_the_codeset_lacks_is_a_row_error_not_utf8():
    latin = wpe_driver.typing_codec(_system_env({"LC_ALL": "en_US.iso885915"}))
    with pytest.raises(wpe_driver.TypedTextError, match="no byte for"):
        wpe_driver.typed_bytes("㩀", latin)


def test_a_codeset_of_several_bytes_to_a_letter_is_refused():
    env = _system_env({"LC_ALL": "ja_JP.eucJP"})
    with pytest.raises(wpe_driver.TypedTextError, match="several bytes"):
        wpe_driver.typing_codec(env)
