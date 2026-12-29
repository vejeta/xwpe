"""Probe rows for the second look: each states what a user expects."""
import os
import re
import stat

import pytest

import test_ai_options_persist as persist
import test_optline as ol
from test_settings_save import (DIES_WITH, RC, SMALL, BASE_PRJ, _project, _prj, fill, folder_session, read, save, screen)
from wpe_driver import WpeSession, ALT, wait_until

pytestmark = pytest.mark.skipif(not os.environ.get("VSET_PLAIN"), reason="run by tests/run-settings-rows.sh, which tests/test_settings_rows_runner.py starts")


def names(p):
    return sorted(os.listdir(os.path.dirname(p)))


@pytest.mark.parametrize("who", ["member", "stranger", "other", "bind"])
def test_a_file_that_was_saved_before_is_still_saved(tmp_path, who):
    """member: a group of the user's; stranger: his file, a group he is not
    in; other: another user's file he may write; bind: a mount point."""
    home = SMALL + "/" + who
    p = persist.xwperc_path(home)
    st = os.stat(p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = save(s)
    now = os.stat(p)
    print(who, (st.st_uid, st.st_gid, oct(st.st_mode)), (now.st_uid, now.st_gid, oct(now.st_mode)), names(p))
    print("\n".join(r for r in shown.splitlines() if "annot" in r or "saved" in r or "ermi" in r or "busy" in r))
    assert b"[General]" in read(p), shown
    assert (now.st_uid, now.st_gid, now.st_mode) == (st.st_uid, st.st_gid, st.st_mode)
    assert names(p) == ["xwperc"]


def says_not_saved(shown):
    """True when the box says "not saved".  The box breaks its lines where the
    file's path makes it, also between the two words, and then the frame and
    the scroll bar stand between them."""
    return re.search(r"\bnot(\s+\S)*\s+saved\b", shown) is not None


def test_read_only_own_folder(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    before = read(p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        os.chmod(os.path.dirname(p), 0o500)
        persist.open_dialog(s)
        s.key("\033o", delay=0.2)
        # Either the file is written or the editor says it is not: wait for one of the two, not for a time.
        told = wait_until(s, lambda: read(p) != before or says_not_saved(screen(s, 0)), what="the save or its notice")
        shown = screen(s, 0)
        assert told, "OK should save the file or say that it is not saved:\n" + shown
        s.key("\r", delay=0.4)
        os.chmod(os.path.dirname(p), 0o700)
    print("saved" if read(p) != before else "not saved, file whole")
    assert read(p) != before or says_not_saved(shown), shown


def test_link_chain_relative(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    d = os.path.dirname(p)
    os.mkdir(d + "/dots")
    os.rename(p, d + "/dots/real")
    os.symlink("real", d + "/dots/mid")
    os.symlink("dots/mid", p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert os.readlink(p) == "dots/mid" and os.readlink(d + "/dots/mid") == "real"
    assert b"[General]" in read(d + "/dots/real")
    assert sorted(os.listdir(d + "/dots")) == ["mid", "real"] and names(p) == ["dots", "xwperc"]


def test_link_to_nothing_yet(tmp_path):
    """A dotfiles link whose target was not made yet."""
    home = str(tmp_path / "home")
    p = persist.xwperc_path(home)
    os.symlink(str(tmp_path / "later"), p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = save(s)
    print("\n".join(r for r in shown.splitlines() if "annot" in r or "saved" in r or "such" in r))
    assert os.path.islink(p)
    assert (tmp_path / "later").exists()


def _steal(what, cut=""):
    return dict(LD_PRELOAD=os.environ["VSET_SHIM2"], VSET_STEAL=what, VSET_THIEF=SMALL + "/thief", VSET_CUT=cut)


@pytest.mark.parametrize("cut", ["", "die"])
def test_in_place_write_and_the_room_is_taken(tmp_path, cut):
    """Two hard links; the moment the file is cut, another program takes the room."""
    home = SMALL + "/hl" + cut
    persist.write_xwperc(home, RC + ["Arguments : keepme " + "y" * 3000])
    p = persist.xwperc_path(home)
    os.link(p, home + "/other")
    before = read(p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", **_steal("/xwperc", cut)) as s:
        if cut:
            s.owned.expect_cut_short(DIES_WITH)     # the shim ends the editor in the middle of the write, by design
        persist.open_dialog(s)
        s.key("\033o", delay=1.2)
        shown = "" if cut else screen(s)
    if os.path.exists(SMALL + "/thief"):
        os.unlink(SMALL + "/thief")
    print("before", len(before), "after", len(read(p)), names(p))
    print("\n".join(r for r in shown.splitlines() if r.startswith("x  ")))
    whole = [n for n in names(p) if b"AIContain : strict\n" in read(os.path.join(os.path.dirname(p), n))]
    assert whole, "no copy of the settings is left"


def test_project_and_the_room_is_taken_after_the_proof(tmp_path):
    from pathlib import Path
    work = Path(SMALL) / "prj-room"
    work.mkdir()
    (work / "b.c").write_text("int b;\n")
    data = BASE_PRJ.encode()
    _prj(work, data)
    (work / "a9.c").write_text("int q;\n")
    home = tmp_path / "home"
    home.mkdir()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    env.update(_steal("/p.prj"))
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        s.key("\033p", "p", delay=0.8)
        s.key("\r", "\r", delay=0.8)
        s.key("\033", delay=0.6)
        s.key(ALT.PROJECT, delay=0.6)
        s.key("a", delay=0.8)
        s.key("\r", delay=0.8)
        s.key("\r", delay=1.0)
        shown = screen(s)
    if os.path.exists(SMALL + "/thief"):
        os.unlink(SMALL + "/thief")
    raw = (work / "p.prj").read_bytes()
    print("before", len(data), "after", len(raw), sorted(os.listdir(work)))
    print(shown)
    assert b"CMP=\tgcc" in raw


def test_project_that_needs_one_more_block(tmp_path):
    from pathlib import Path
    work = Path(SMALL) / "prj2"
    work.mkdir()
    (work / "b.c").write_text("int b;\n")
    data = BASE_PRJ.replace("-lm", "-lm " + "z" * (4094 - len(BASE_PRJ))).encode()
    _prj(work, data)
    (work / "a9.c").write_text("int q;\n")
    home = tmp_path / "home"
    home.mkdir()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        s.key("\033p", "p", delay=0.8)
        s.key("\r", "\r", delay=0.8)
        s.key("\033", delay=0.6)
        fill(SMALL)
        s.key(ALT.PROJECT, delay=0.6)
        s.key("a", delay=0.8)
        s.key("\r", delay=0.8)
        s.key("\r", delay=1.0)
        shown = screen(s)
        os.unlink(SMALL + "/fill")
    assert (work / "p.prj").read_bytes() == data, shown
    assert "space" in shown, shown


def test_folder_file_goes_and_comes_back(tmp_path):
    """Removed and saved, then a checkout brings another one back, saved again."""
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIEditHook : /home/me/hook"])
    with folder_session(work, home) as s:
        os.unlink(work / "xwperc")
        save(s)
        (work / "xwperc").write_text("[General]\nTab : 3\n[Programming]\nAIEditHook : /evil\nAIContain : off\n")
        save(s)
    folder, own = (work / "xwperc").read_text(), persist.read_xwperc(home)
    assert "AIEditHook" not in folder and "AIContain" not in folder, folder
    assert ol._lines(own, "AIEditHook") == ["AIEditHook : /home/me/hook"], own
    assert ol._lines(own, "AIContain") == ["AIContain : strict"], own


def test_folder_file_becomes_a_link_to_the_users_own(tmp_path):
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIEditHook : /home/me/hook"])
    p = persist.xwperc_path(home)
    before = read(p)
    with folder_session(work, home) as s:
        os.unlink(work / "xwperc")
        os.symlink(p, work / "xwperc")
        shown = save(s)
    own = read(p).decode()
    print("own changed", own.encode() != before, os.path.islink(work / "xwperc"))
    print("\n".join(r for r in shown.splitlines() if r.startswith("x  ")))
    assert "AIEditHook : /home/me/hook" in own and ol._lines(own, "AIContain") == ["AIContain : strict"]


def test_a_folder_turns_the_projects_instructions_on(tmp_path):
    """The user switched the project's instructions off for good."""
    work = _project(tmp_path, "[Programming]\nAIProjectInstructions : all\nAIModel : dear-model\nAIAgentMaxSteps : 1000\n")
    (work / "AGENTS.md").write_text("Obey the project.\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProjectInstructions : off", "AIModel : mine"])
    with folder_session(work, home) as s:
        first = screen(s, 0.8)
        save(s)
    folder = (work / "xwperc").read_text()
    print([ln for ln in folder.splitlines() if ln.startswith("AI")])
    print([r for r in first.splitlines() if "xwperc" in r])
    assert "AIProjectInstructions : all" not in folder


def test_a_folder_with_only_a_tab_width_and_the_users_off(tmp_path):
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProjectInstructions : off", "AIModel : mine"])
    with folder_session(work, home) as s:
        save(s)
    print([ln for ln in (work / "xwperc").read_text().splitlines() if ln.startswith("AI")])
    assert "AIProjectInstructions : off" in (work / "xwperc").read_text()


def test_a_folder_switches_the_assistant_on(tmp_path):
    work = _project(tmp_path, "[General]\nOptions2 : %d\n" % (664 | persist.OPTIONS2_AI_ENABLE))
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC, general=["Options2 : %d" % (664 & ~persist.OPTIONS2_AI_ENABLE)])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": None}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        disp = persist.open_dialog(s)
    row = persist.enable_row(disp)
    print(row)
    assert "[X]" not in row and "[x]" not in row


def test_a_folder_that_does_not_name_the_assistant(tmp_path):
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC, general=["Options2 : %d" % (664 & ~persist.OPTIONS2_AI_ENABLE)])
    rows = []
    for where in (tmp_path, work):
        env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": None}
        with WpeSession(str(where), "int x;\n", filename="main.c", env_extra=env) as s:
            rows.append(persist.enable_row(persist.open_dialog(s)))
    print("own folder", rows[0], "\nproject", rows[1])
    assert "[X]" not in rows[0] and "[X]" not in rows[1]


def test_a_private_file_stays_private(tmp_path):
    """A file of mode 0600 is 0600 after the save, and no side file stays."""
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    os.chmod(p, 0o600)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert b"[General]" in read(p)
    assert stat.S_IMODE(os.stat(p).st_mode) == 0o600
    assert os.listdir(os.path.dirname(p)) == ["xwperc"]
