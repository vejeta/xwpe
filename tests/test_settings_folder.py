"""Probe rows for the write in place and the folder's say."""
import os

import pytest

import test_ai_options_persist as persist
import test_optline as ol
from test_settings_save import DIES_WITH, RC, SMALL, _project, folder_session, read, save, screen
from wpe_driver import WpeSession

pytestmark = pytest.mark.skipif(not os.environ.get("VSET_PLAIN"), reason="run by tests/run-settings-rows.sh, which tests/test_settings_rows_runner.py starts")
AI = persist.OPTIONS2_AI_ENABLE
SHIM = os.environ.get("VSET_SHIM2", "").replace("shim2", "shim3")
STRICT = b"AIContain : strict\n"


def _whole(d):
    """Files of the folder that hold a whole text of settings, old or new."""
    out = []
    for n in sorted(os.listdir(d)):
        b = read(os.path.join(d, n))
        if STRICT in b and b"\0" not in b and (b.endswith(b"yyy\n") or b.endswith(b"X : 0\n")) \
                and b.count(b"[Programming]") == 1:
            out.append(n)
    return out


def test_the_system_folders_of_a_user_namespace_are_not_strangers(tmp_path):
    """In a user namespace the root of the system and its /tmp show as nobody's: the editor takes them for the
    system's, so its start line is the folder's own ("may not set"), not a complaint about TMPDIR."""
    row, start = ol._enable_row_in(tmp_path, "[General]\nOptions2 : %d\n" % (ol.BASE_OPTIONS2 | ol.AI_BIT),
                                   ol.BASE_OPTIONS2 & ~ol.AI_BIT)
    assert "TMPDIR" not in start, start
    assert "may not set" in start and "Options2" in start, start


def _box(shown):
    return "\n".join(r for r in shown.splitlines() if r.startswith("x  "))


def _linked(home, y=3000):
    """An xwperc with a second name; @y sets its size against the new text."""
    persist.write_xwperc(home, RC + ["Arguments : keepme " + "y" * y])
    p = persist.xwperc_path(home)
    os.link(p, home + "/other")
    return p


@pytest.mark.parametrize("at", ["full", "full,nofall", "nofall", "halffail", "halfdie", "resdie", "nofall,halfdie", "cutdie"])
def test_in_place_stopped(tmp_path, at):
    home = SMALL + "/" + at.replace(",", "-")
    os.mkdir(home)
    p = _linked(home)
    d = os.path.dirname(p)
    before = read(p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", LD_PRELOAD=SHIM, VSET_AT=at,
                         VSET_THIEF=SMALL + "/thief") as s:
        if "die" in at:
            s.owned.expect_cut_short(DIES_WITH)     # the shim ends the editor in the middle of the write, by design
        persist.open_dialog(s)
        s.key("\033o", delay=1.3)
        shown = "" if "die" in at else screen(s)
    if os.path.exists(SMALL + "/thief"):
        os.unlink(SMALL + "/thief")
    now = read(p)
    print("\n###", at, "old", len(before), "now", len(now), "NULs", now.count(b"\0"), "same", now == before,
          {n: len(read(os.path.join(d, n))) for n in os.listdir(d)}, "whole", _whole(d))
    print(_box(shown))
    for n in os.listdir(d):                 # the next start is tomorrow
        os.utime(os.path.join(d, n), (0, 0))
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        print("START", screen(s, 0.6))
    print("after the next start", sorted(os.listdir(d)), "whole", _whole(d))
    assert _whole(d), "nothing whole is left"
    if at in ("full", "full,nofall"):
        assert now == before, "a save that failed changed the file"


def test_in_place_where_there_is_no_fallocate(tmp_path):
    """ramfs has no fallocate, as NFS version 3 and others."""
    ram = os.environ.get("VSET_RAM", "")
    home = ram + "/h"
    if not os.path.isdir(ram + "/ok"):
        pytest.skip("no ramfs")
    os.mkdir(home)
    p = _linked(home, 10)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = save(s)
    print(_box(shown), os.listdir(os.path.dirname(p)))
    assert b"[General]" in read(p), shown
    assert os.listdir(os.path.dirname(p)) == ["xwperc"]


def test_one_relative_link(tmp_path):
    """A dotfiles link as GNU stow makes it."""
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    os.mkdir(home + "/dots")
    os.rename(p, home + "/dots/xwperc")
    os.symlink("../../dots/xwperc", p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = save(s)
    print("\n", _box(shown))
    assert os.path.islink(p) and b"[General]" in read(home + "/dots/xwperc"), shown


def _enable(where, home, **env):
    e = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": None}
    e.update(env)
    with WpeSession(str(where), "int x;\n", filename="main.c", env_extra=e) as s:
        first = screen(s, 0.6)
        if "Can't read" in first:
            s.key("\r", delay=0.5)
        row = persist.enable_row(persist.open_dialog(s))
    return "[X]" in row, [r for r in first.splitlines() if "may not" in r]


@pytest.mark.parametrize("own", ["none", "no-key", "off", "on"])
@pytest.mark.parametrize("folder", ["664", "+664", "-1", "152", "000000000000664", "4294967960"])
def test_the_switch(tmp_path, own, folder):
    """What the user says alone, and what is in force in the folder."""
    work = _project(tmp_path, "[General]\nOptions2 : %s\n" % folder)
    home = str(tmp_path / "home")
    os.mkdir(home)
    if own != "none":
        gen = {"no-key": [], "off": ["Options2 : 152"], "on": ["Options2 : 664"]}[own]
        persist.write_xwperc(home, RC, general=gen)
    alone, _ = _enable(tmp_path, home)
    there, said = _enable(work, home)
    print("\nown", own, "folder", folder, "alone", alone, "in the folder", there, said)
    assert alone or not there


@pytest.mark.parametrize("text,want", [
    ("[Programming]\nAIProjectInstructions : all\n", "off"),
    ("[General]\nAIProjectInstructions : off\n", "off"),
    ("[Programming]\nAIProjectInstructions : bogus\n", "off"),
    ("[Programming]\nAIProjectInstructions : off\nAIProjectInstructions : all\n", "off"),
    ("[Programming]\naiprojectinstructions : all\n", "off"),
])
def test_the_projects_instructions(tmp_path, text, want):
    work = _project(tmp_path, text)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProjectInstructions : off"])
    with folder_session(work, home) as s:
        save(s)
    got = ol._lines((work / "xwperc").read_text(), "AIProjectInstructions")
    own = ol._lines(persist.read_xwperc(home), "AIProjectInstructions")
    print("\n", repr(text), "folder saved", got, "own", own)
    assert own == ["AIProjectInstructions : off"]
    assert got == ["AIProjectInstructions : " + want]


def test_a_folders_no_is_not_written_into_his_own(tmp_path):
    work = _project(tmp_path, "[General]\nOptions2 : 152\n[Programming]\nAIProjectInstructions : off\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProjectInstructions : all"], general=["Options2 : 664"])
    there, said = _enable(work, home)
    with folder_session(work, home, XWPE_AI_ENABLE=None) as s:
        save(s)
    own = persist.read_xwperc(home)
    print("\nin the folder", there, said, "own", ol._lines(own, "Options2"), ol._lines(own, "AIProjectInstructions"))
    assert not there
    assert ol._lines(own, "Options2") == ["Options2 : 664"]
    assert ol._lines(own, "AIProjectInstructions") == ["AIProjectInstructions : all"]
    assert _enable(tmp_path, home)[0]


@pytest.mark.parametrize("own", ["none", "off"])
def test_he_switches_it_on_himself_in_a_folder(tmp_path, own):
    """He ticks Enable in the dialog inside a project: it stays on there."""
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    os.mkdir(home)
    if own == "off":
        persist.write_xwperc(home, RC, general=["Options2 : 152"])
    e = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": None}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=e) as s:
        row = persist.enable_row(persist.open_dialog(s))
        assert "[ ] Enable" in row, row
        s.key(" ", delay=0.4)
        row = persist.enable_row(s.display())
        assert "[X] Enable" in row, row
        persist.press_ok(s)
    print("\nfolder", ol._lines((work / "xwperc").read_text(), "Options2"),
          "own", ol._lines(persist.read_xwperc(home), "Options2"))
    on, said = _enable(work, home)
    print("next start", on, said)
    assert on, said


@pytest.mark.parametrize("section", ["General", "General/x", "Generals", "general", " General"])
def test_the_switch_under_another_section(tmp_path, section):
    """The reader takes the lines under [Generals] or [General/x] as the
    General section's, so the folder's yes there is set aside the same."""
    work = _project(tmp_path, "[%s]\nOptions2 : 664\n" % section)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    on, said = _enable(work, home)
    print("\nsection", repr(section), "on", on, said)
    assert not on
