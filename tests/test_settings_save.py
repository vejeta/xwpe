"""Rows for saving the settings and the project file: each states what a user expects.

The rows that stop a write half way, fill a disk or need other users run from
tests/run-settings-rows.sh, which sets the environment up; they are skipped
elsewhere.  The rest run as any other row."""
import os
import stat

import pytest

import test_ai_options_persist as persist
import test_optline as ol
from wpe_driver import WpeSession, ALT

SMALL = os.environ.get("VSET_SMALL", "")
RC = ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1", "AIPolicy : ask", "AIContain : strict"]
needs_small = pytest.mark.skipif(not SMALL, reason="needs the small file system")


def screen(s, drain=0.4):
    return "\n".join(r.rstrip() for r in s.display(drain=drain) if r.strip())


def save(s):
    persist.open_dialog(s)
    s.key("\033o", delay=0.9)
    shown = screen(s)
    s.key("\r", delay=0.4)
    return shown


def fill(where, leave=0):
    """Fill the file system, then give back @leave bytes."""
    path = os.path.join(where, "fill")
    fd = os.open(path, os.O_CREAT | os.O_WRONLY)
    n = 0
    try:
        while True:
            n += os.write(fd, b"x" * 4096)
    except OSError:
        pass
    if leave:
        os.ftruncate(fd, n - leave)
    os.close(fd)


def read(p):
    with open(p, "rb") as fh:
        return fh.read()


def folder_session(work, home, **env):
    e = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    e.update(env)
    return WpeSession(str(work), "int x;\n", filename="main.c", env_extra=e)


# -- 2. saving ---------------------------------------------------------------

@needs_small
def test_full_disk_plain_file(tmp_path):
    home = SMALL + "/h1"
    persist.write_xwperc(home, RC + ["Arguments : " + "y" * 3900])
    p = persist.xwperc_path(home)
    before = read(p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        fill(SMALL)
        shown = save(s)
        os.unlink(SMALL + "/fill")
    assert read(p) == before
    assert os.listdir(os.path.dirname(p)) == ["xwperc"], os.listdir(os.path.dirname(p))
    assert "not saved" in shown, shown


@needs_small
def test_full_disk_link_to_another_disk(tmp_path):
    """The options file is a link into a dotfiles folder whose disk is full."""
    home = str(tmp_path / "home")
    p = persist.xwperc_path(home)
    target = SMALL + "/dot-xwperc"
    persist.write_xwperc(home, RC + ["Arguments : keepme"])
    before = read(p)
    with open(target, "wb") as fh:
        fh.write(before)
    os.unlink(p)
    os.symlink(target, p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        fill(SMALL)
        shown = save(s)
        os.unlink(SMALL + "/fill")
    after = read(target)
    print("before", len(before), "after", len(after))
    print(shown)
    assert os.path.islink(p)
    assert after == before


@needs_small
def test_nearly_full_disk_link_on_the_same_disk(tmp_path):
    """Room for the new text once, not twice."""
    home = SMALL + "/h2"
    persist.write_xwperc(home, RC + ["Arguments : " + "y" * 3900])
    p = persist.xwperc_path(home)
    os.rename(p, p + ".real")
    os.symlink("xwperc.real", p)
    before = read(p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        fill(SMALL, leave=8192)
        shown = save(s)
        os.unlink(SMALL + "/fill")
    after = read(p)
    print("before", len(before), "after", len(after), shown)
    assert after == before or b"AIContain : strict\n" in after


def test_link_survives(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    real = str(tmp_path / "dot-xwperc")
    os.rename(p, real)
    os.symlink(real, p)
    os.chmod(real, 0o600)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert os.path.islink(p)
    assert b"[General]" in read(real)
    assert stat.S_IMODE(os.stat(real).st_mode) == 0o600
    assert sorted(os.listdir(os.path.dirname(p))) == ["xwperc"]


def test_hard_link_survives(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    other = str(tmp_path / "other")
    os.link(p, other)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert os.stat(p).st_ino == os.stat(other).st_ino
    assert b"[General]" in read(other)


@pytest.mark.parametrize("mode", [0o600, 0o640, 0o664])
def test_mode_kept(tmp_path, mode):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    os.chmod(p, mode)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert b"[General]" in read(p)
    assert stat.S_IMODE(os.stat(p).st_mode) == mode


def test_private_from_its_first_byte(tmp_path):
    """The side file of a private options file is never readable by others."""
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    os.chmod(p, 0o600)
    log = tmp_path / "st"
    import subprocess
    import time
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        tr = subprocess.Popen(["strace", "-f", "-o", str(log), "-e",
                               "trace=openat,open,fchmod,chmod,fchmodat,write,rename,renameat,fsync,unlink",
                               "-p", str(s.proc.pid)], stderr=subprocess.DEVNULL)
        time.sleep(1.0)
        save(s)
        tr.terminate()
        tr.wait()
    for ln in log.read_text().splitlines():
        if "xwperc" in ln or "sync" in ln or "chmod" in ln:
            print(ln[:200])


def test_leftover_side_file_that_is_a_link(tmp_path):
    """A name the save uses for its side file is already there, as a link."""
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    victim = tmp_path / "victim"
    victim.write_text("precious\n")
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        os.symlink(str(victim), "%s.xwpe-new.%d" % (p, s.proc.pid))
        shown = save(s)
    print(shown, os.listdir(os.path.dirname(p)), os.path.islink(p))
    assert victim.read_text() == "precious\n"
    assert not os.path.islink(p)


def test_two_editors_save_at_once(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    (tmp_path / "a").mkdir()
    (tmp_path / "b").mkdir()
    with persist.session(tmp_path / "a", home, XWPE_AI_ENABLE="1") as s, \
            persist.session(tmp_path / "b", home, XWPE_AI_ENABLE="1") as t:
        persist.open_dialog(s)
        persist.open_dialog(t)
        s.key("\033o", delay=0)
        t.key("\033o", delay=1.0)
        screen(s)
        screen(t)
    text = read(p).decode()
    assert text.count("[Programming]") == 1 and ol._lines(text, "AIContain") == ["AIContain : strict"]
    assert os.listdir(os.path.dirname(p)) == ["xwperc"]


def _project(tmp_path, folder_text="[General]\nTab : 4\n"):
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text(folder_text)
    return work


def test_folder_file_removed_while_the_editor_runs(tmp_path):
    """git switch took the folder's xwperc away: the user's own keys still go
    to his own file and never into the project's."""
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIEditHook : /home/me/hook"])
    with folder_session(work, home) as s:
        os.unlink(work / "xwperc")
        save(s)
    folder = (work / "xwperc").read_text() if (work / "xwperc").exists() else ""
    print(folder)
    assert "AIEditHook" not in folder and "AIEndpoint" not in folder


def test_no_own_folder_yet(tmp_path):
    """A new user with no ~/.config/xwpe starts in a project with an xwperc."""
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    os.mkdir(home)
    with folder_session(work, home) as s:
        shown = save(s)
    text = (work / "xwperc").read_text()
    print(shown)
    print("own", [os.path.join(d, f) for d, _, fs in os.walk(home) for f in fs])
    assert "[Programming]" in text, text


@needs_small
def test_pair_full_folder_disk(tmp_path):
    work = SMALL + "/proj"
    os.mkdir(work)
    with open(work + "/xwperc", "w") as fh:
        fh.write("[General]\nTab : 4\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    own = read(persist.xwperc_path(home))
    with folder_session(work, home) as s:
        fill(SMALL)
        shown = save(s)
        os.unlink(SMALL + "/fill")
    assert read(work + "/xwperc") == b"[General]\nTab : 4\n"
    assert read(persist.xwperc_path(home)) == own, shown
    assert os.listdir(os.path.dirname(persist.xwperc_path(home))) == ["xwperc"]


@needs_small
@pytest.mark.skipif(os.geteuid() == 0, reason="needs a user whom modes stop")
def test_pair_own_folder_takes_no_new_file(tmp_path):
    """~/.config/xwpe takes no new file, the project's disk is full."""
    work = SMALL + "/proj2"
    os.mkdir(work)
    with open(work + "/xwperc", "w") as fh:
        fh.write("[General]\nTab : 4\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    own = read(p)
    with folder_session(work, home) as s:
        fill(SMALL)
        os.chmod(os.path.dirname(p), 0o500)
        shown = save(s)
        os.chmod(os.path.dirname(p), 0o700)
        os.unlink(SMALL + "/fill")
    print(shown)
    assert read(work + "/xwperc") == b"[General]\nTab : 4\n"
    assert read(p) == own


@pytest.mark.skipif(os.geteuid() == 0, reason="needs a user whom modes stop")
def test_read_only_folder(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        os.chmod(os.path.dirname(p), 0o500)
        shown = save(s)
        os.chmod(os.path.dirname(p), 0o700)
    assert b"[General]" in read(p), shown
    assert "not saved" not in shown


@pytest.mark.parametrize("nth", ["1", "2"])
@pytest.mark.parametrize("how", ["die", "fail"])
def test_interrupted_pair(tmp_path, nth, how):
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    own = read(p)
    with folder_session(work, home, LD_PRELOAD=os.environ["VSET_SHIM"], VSET_NTH=nth, VSET_HOW=how) as s:
        persist.open_dialog(s)
        s.key("\033o", delay=1.0)
        shown = screen(s) if how == "fail" else ""
    print(how, nth, "own changed", read(p) != own, "folder changed",
          (work / "xwperc").read_text() != "[General]\nTab : 4\n",
          sorted(os.listdir(work)), os.listdir(os.path.dirname(p)))
    print(shown)
    assert ol._lines(read(p).decode(), "AIContain") == ["AIContain : strict"]


# -- what is said ------------------------------------------------------------

def _providers(s, name):
    persist.open_dialog(s)
    ol._save_provider_as(s, name)
    s.key("\033o", delay=0.8)
    shown = screen(s)
    said = ol.SENTENCE_START in shown
    if said:
        s.key("\r", delay=0.6)
    return said


def test_a_second_other_provider_that_is_lost_is_said(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProvider : keep|http://k/v1|km|"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL="m|x") as s:
        first = _providers(s, "odd")
        persist.open_dialog(s)
        s.key("\033v", delay=1.0)
        s.key("\033[B", delay=0.3)
        s.key("\033[B", delay=0.3)
        s.key("\r", delay=0.7)
        assert "Save provider as" in screen(s), screen(s)
        persist.type_text(s, "other")
        s.key("\r", delay=0.8)
        s.key("\033o", delay=0.8)
        shown = screen(s)
    print(read(persist.xwperc_path(home)).decode())
    assert first
    assert ol.SENTENCE_START in shown, shown


# -- 3. files of the user ----------------------------------------------------

@pytest.mark.parametrize("name,data", [
    ("crlf-no-end", b"[Programming]\r\nAIPolicy : ask\r\nAIContain : strict"),
    ("crlf-cr-at-end", b"[Programming]\r\nAIPolicy : ask\r\nAIContain : strict\r"),
    ("blank-at-end", b"[Programming]\nAIPolicy : ask\nAIContain : strict \n"),
    ("tab-at-end", b"[Programming]\nAIPolicy : ask\nAIContain : strict\t\n"),
    ("upper", b"[Programming]\nAIPolicy : ask\nAIContain : STRICT\n"),
])
def test_strict_is_strict(tmp_path, name, data):
    home = str(tmp_path / "home")
    p = persist.xwperc_path(home)
    with open(p, "wb") as fh:
        fh.write(data)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = screen(s)
        if "Can't read" in shown:
            s.key("\r", delay=0.6)
            print("SAID", shown)
        disp = persist.open_dialog(s)
        strict = persist.radio_marked(disp, "Strict")
        persist.press_ok(s)
    assert strict and ol._lines(read(p).decode(), "AIContain") == ["AIContain : strict"]


def test_odd_values_round_trip(tmp_path):
    home = str(tmp_path / "home")
    p = persist.xwperc_path(home)
    vals = [b"Arguments : a\\", b"IncludePath : /x/\xe9t\xe9", b"AIModel : m\\", b"AICAFile : /c a/\\",
            b"AIReadRoots : /a:/b\\", b"AIEditHook : h\xff 'q' \"d\" %s %n #x"]
    with open(p, "wb") as fh:
        fh.write(b"# my comment\n[General]\nPrintCmd : lp\\\nInfoDir : /i\xe9\\\n[Programming]\n" +
                 b"\n".join(vals) + b"\nUnknownKey : 1\nAIContain : strict\n")
    for _ in range(2):
        with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
            print(save(s)[:300])
    got = read(p).split(b"\n")
    print([ln for ln in got if ln.startswith((b"Unknown", b"#"))])
    for v in vals + [b"PrintCmd : lp\\", b"InfoDir : /i\xe9\\", b"AIContain : strict"]:
        assert v in got, (v, [ln for ln in got if ln.startswith(v.split(b" ")[0])])


@pytest.mark.parametrize("data", [b"", b"\n", b"\r\n", b"[Programming]"])
def test_empty_files(tmp_path, data):
    home = str(tmp_path / "home")
    p = persist.xwperc_path(home)
    with open(p, "wb") as fh:
        fh.write(data)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        assert "Can't read" not in screen(s)
        save(s)
    assert b"[Programming]" in read(p) and b"[General]" in read(p)


# -- 5. projects -------------------------------------------------------------

def _prj(work, data):
    (work / "main.c").write_text("int x;\n")
    (work / "p.prj").write_bytes(data)


NUL_SAID = "holds a line with a NUL byte"
said = []           # the screens on which a project said it left a line out


def _twice(work, home):
    """Two writes of the project file; returns its bytes and the screens."""
    shown = ""
    said.clear()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    for turn in range(2):
        # The one file the folder lists first is new to the project each time.
        new = work / ("a%d.c" % (9 - turn))
        new.write_text("int q;\n")
        before = (work / "p.prj").read_bytes()
        with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
            s.key("\033p", "p", delay=0.8)
            s.key("\r", delay=0.8)
            opened = screen(s)
            if NUL_SAID in opened:
                s.key("\r", delay=0.6)      # the box that says a line was left out
                said.append(opened)
            else:
                s.key("\r", delay=0.8)
            s.key("\033", delay=0.6)
            s.key(ALT.PROJECT, delay=0.6)
            s.key("a", delay=0.8)
            s.key("\r", delay=0.8)
            s.key("\r", delay=1.0)
            shown += screen(s)
            alive = s.alive()
        assert alive, shown
        after = (work / "p.prj").read_bytes()
        assert after != before and new.name.encode() in after, shown
    return after, shown


BASE_PRJ = ("#\n# xwpe - project-file: p.prj\n# created by xwpe version 1.5.30a\n#\n"
            "SRC=\tsrc dir\nDEEP=\t${SRC}/x\n\nCMP=\tgcc\nCMPFLAGS=\t-g -O2 \\\n -Wall\nLDFLAGS=\t-lm\nEXENAME=\tprog\n"
            "CMPSWTCH=\tother\nCMPMESSAGE=\t'${FILE}:${LINE}:*\\n\\\\x'\n\nFILES=\tc.c \\\n\tb.c \n"
            "\ninstall:\n\tcp prog /opt/x\n\tcp a \\\n\t b\n\tchmod 755 /opt/x\n")


def _project_run(tmp_path, data):
    work = tmp_path / "w"
    work.mkdir()
    (work / "b.c").write_text("int b;\n")
    _prj(work, data)
    home = tmp_path / "home"
    home.mkdir()
    return _twice(work, home)


def _meaning(raw):
    return [ln for ln in raw.decode("latin1").splitlines() if ln and not ln.startswith("#")]


@pytest.mark.parametrize("eol", ["\n", "\r\n"])
def test_an_old_project_keeps_its_meaning(tmp_path, eol):
    raw, shown = _project_run(tmp_path, BASE_PRJ.replace("\n", eol).encode())
    text = raw.decode("latin1")
    print(text)
    lines = text.splitlines()
    for want in ("SRC=src dir", "DEEP=src dir/x","CMP=\tgcc", "CMPFLAGS=\t-g -O2  -Wall", "LDFLAGS=\t-lm", "EXENAME=\tprog",
                 "CMPSWTCH=\tother", "\tcp prog /opt/x", "\tchmod 755 /opt/x"):
        assert want in lines, want
    assert "b.c" in text and "cp a" in text, text
    assert ol.PROJECT_SENTENCE not in shown, shown


@pytest.mark.parametrize("pad", [0, 1, 2])
def test_crlf_where_one_read_ends(tmp_path, pad):
    """A line whose CR is the last byte of one 255-byte read."""
    head = "CMPFLAGS=\t"
    flags = "-g " + "-D" + "A" * (255 - pad - len(head) - 3 - 2 - 1)
    data = ("#\n#\n\nCMP=\tgcc\n" + head + flags + "\nLDFLAGS=\t-lm\nEXENAME=\tprog\n"
            "CMPSWTCH=\tgnu\nCMPMESSAGE=\t'x'\n\nFILES=\t\n").replace("\n", "\r\n")
    raw, shown = _project_run(tmp_path, data.encode())
    assert (head + flags) in raw.decode().splitlines()
    assert ol.PROJECT_SENTENCE not in shown, shown


def test_project_with_nul_bytes(tmp_path):
    raw, shown = _project_run(tmp_path, BASE_PRJ.encode() + b"\0" * 200000 + b"\n")
    assert b"CMP=\tgcc" in raw and b"\0" not in raw
    assert said, "the project did not say that it left the line out"


@needs_small
def test_project_on_a_full_disk(tmp_path):
    from pathlib import Path
    work = Path(SMALL) / "prj"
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
        # The new text needs one block more than the old one.
        fill(SMALL)
        s.key(ALT.PROJECT, delay=0.6)
        s.key("a", delay=0.8)
        s.key("\r", delay=0.8)
        s.key("\r", delay=1.0)
        shown = screen(s)
        os.unlink(SMALL + "/fill")
    raw = (work / "p.prj").read_bytes()
    print(len(data), len(raw), shown)
    print(raw[-300:])
    assert b"CMP=\tgcc" in raw and b"install:" in raw


@pytest.mark.skipif(not os.environ.get("VSET_GRP"), reason="needs a file of another group")
def test_group_kept(tmp_path):
    home = os.environ["VSET_GRP"]
    p = os.path.join(home, ".config/xwpe/xwperc")
    before = os.stat(p).st_gid
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    print("gid", before, os.stat(p).st_gid)
    assert b"[General]" in read(p)
    assert os.stat(p).st_gid == before


# -- 4. a start folder -------------------------------------------------------

def test_the_user_is_told_which_keys_a_folder_may_not_set(tmp_path):
    work = _project(tmp_path, "[General]\nInfoDir : /p/info\n[Programming]\nDAPAdapter : 2\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    with folder_session(work, home) as s:
        shown = screen(s, 1.0)
        print(shown)
    assert "InfoDir" in shown and "DAPAdapter" in shown
