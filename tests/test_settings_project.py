"""Probe rows for the third look: each states what a user expects."""
import os
import stat

import pytest

import test_ai_options_persist as persist
from test_settings_save import (DIES_WITH, RC, SMALL, BASE_PRJ, _project, _prj, folder_session, read, save, screen)
from test_settings_files import _steal
from wpe_driver import WpeSession, ALT

pytestmark = pytest.mark.skipif(not os.environ.get("VSET_PLAIN"), reason="run by tests/run-settings-rows.sh, which tests/test_settings_rows_runner.py starts")
DEAD = ".xwpe-new.2147483000.0"


@pytest.fixture(autouse=True)
def _aged(tmp_path, monkeypatch):
    """A side file a row plants is an hour old, as a real leftover would be."""
    from pathlib import Path
    real = Path.write_text

    def write(self, text, *a, **k):
        out = real(self, text, *a, **k)
        if "xwpe-new" in self.name:
            os.utime(self, (1700000000, 1700000000))
        return out
    monkeypatch.setattr(Path, "write_text", write)


def _work(tmp_path, base=None):
    work = tmp_path / "w" if base is None else base
    work.mkdir()
    (work / "b.c").write_text("int b;\n")
    _prj(work, BASE_PRJ.encode())
    (work / "a9.c").write_text("int q;\n")
    home = tmp_path / "home"
    home.mkdir()
    return work, home


def _session(work, home, **env):
    e = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    e.update(env)
    return WpeSession(str(work), "int x;\n", filename="main.c", env_extra=e)


def _open(s):
    s.key("\033p", "p", delay=0.8)
    s.key("\r", "\r", delay=0.8)
    s.key("\033", delay=0.6)


def _add(s):
    s.key(ALT.PROJECT, delay=0.6)
    s.key("a", delay=0.8)
    s.key("\r", delay=0.8)
    s.key("\r", delay=1.0)
    return screen(s)


def _box(shown):
    return "\n".join(r for r in shown.splitlines() if r.startswith("x  "))


def test_only_opened_in_a_read_only_folder_then_quit(tmp_path):
    work, home = _work(tmp_path)
    before = (work / "p.prj").read_bytes()
    with _session(work, home) as s:
        os.chmod(work, 0o555)
        try:
            _open(s)
            opened = screen(s)
            s.key("\033x", delay=1.5)
            shown = screen(s) if s.alive() else ""
            alive = s.alive()
        finally:
            os.chmod(work, 0o755)
    print("alive after Alt-X", alive, "\n", _box(shown))
    print("opened", "Cannot" in opened)
    assert not alive, shown
    assert (work / "p.prj").read_bytes() == before


def test_changed_in_a_read_only_folder_then_quit(tmp_path):
    """He added a file to the list: what does it take to leave?"""
    work, home = _work(tmp_path)
    before = (work / "p.prj").read_bytes()
    with _session(work, home) as s:
        os.chmod(work, 0o555)
        try:
            _open(s)
            print("ADD", _box(_add(s)))
            for n in range(6):
                s.key("\r", delay=0.5) if n == 0 else s.key("\033", delay=0.4)
            for n in range(4):
                if not s.alive():
                    break
                s.key("\033x", delay=1.2)
                if s.alive():
                    print("QUIT", n, _box(screen(s)))
                    s.key("\r", delay=0.8)
        finally:
            alive = s.alive()
            os.chmod(work, 0o755)
    print("alive at the end", alive, "saved", (work / "p.prj").read_bytes() != before)


def test_new_project_mode(tmp_path):
    work = tmp_path / "w"
    work.mkdir()
    home = tmp_path / "home"
    home.mkdir()
    with _session(work, home) as s:
        s.key("\033p", "n", delay=0.8)
        persist.type_text(s, "q.prj")
        s.key("\r", delay=1.0)
        s.key("\033o", delay=1.0)
        s.key("\r", delay=0.8)
        s.key("\033", delay=0.6)
        print(screen(s))
    made = [f for f in os.listdir(work) if f.endswith(".prj")]
    print([(f, oct(os.stat(work / f).st_mode)) for f in made])
    assert made and all(stat.S_IMODE(os.stat(work / f).st_mode) & 0o044 for f in made)


def test_the_only_whole_copy_is_not_swept(tmp_path):
    """The editor ended while a hard-linked file was written in place: the
    side file is the only whole text left.  The next start removes it?"""
    home = SMALL + "/sweep"
    persist.write_xwperc(home, RC + ["Arguments : keepme"])
    p = persist.xwperc_path(home)
    os.link(p, home + "/other")
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", **_steal("/xwperc", "die")) as s:
        s.owned.expect_cut_short(DIES_WITH)       # the shim ends the editor in the middle of the write, by design
        persist.open_dialog(s)
        s.key("\033o", delay=1.2)
    d = os.path.dirname(p)
    print("after the end", {n: len(read(os.path.join(d, n))) for n in os.listdir(d)})
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = screen(s, 0.6)
    print("after the next start", {n: len(read(os.path.join(d, n))) for n in os.listdir(d)})
    assert any(b"AIContain : strict\n" in read(os.path.join(d, n)) for n in os.listdir(d)), shown


def test_leftover_beside_the_target_of_a_link(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    dots = tmp_path / "dots"
    dots.mkdir()
    os.rename(p, dots / "rc")
    os.symlink(str(dots / "rc"), p)
    (dots / ("rc" + DEAD)).write_text("left\n")
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert sorted(os.listdir(dots)) == ["rc"]


def test_leftover_when_the_config_folder_is_a_link(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    d = persist.cfg_dir(home)
    os.rename(d, tmp_path / "dotxwpe")
    os.symlink(str(tmp_path / "dotxwpe"), d)
    (tmp_path / "dotxwpe" / ("xwperc" + DEAD)).write_text("left\n")
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        save(s)
    assert "xwperc" + DEAD not in os.listdir(d), os.listdir(d)


def test_leftover_in_the_project_folder(tmp_path):
    work = _project(tmp_path)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    (work / ("xwperc" + DEAD)).write_text("left\n")
    os.symlink(str(work / "xwperc"), work / "xwperc.xwpe-new.2147483001.0")
    os.mkdir(work / "xwperc.xwpe-new.2147483002.0")
    with folder_session(work, home) as s:
        screen(s, 0.5)
        left = sorted(n for n in os.listdir(work) if "xwpe-new" in n)
    print(left)
    assert "xwperc" + DEAD not in left


def test_a_project_shared_by_a_group_he_is_not_in(tmp_path):
    from pathlib import Path
    work = Path(SMALL) / "shared"
    if not work.is_dir():
        pytest.skip("made by tests/run-settings-rows.sh")
    home = tmp_path / "home"
    home.mkdir()
    before = (work / "p.prj").read_bytes()
    with _session(work, home) as s:
        _open(s)
        shown = _add(s)
    print(_box(shown), os.stat(work / "p.prj").st_gid)
    assert (work / "p.prj").read_bytes() != before


def test_save_as_from_a_read_only_folder(tmp_path):
    work, home = _work(tmp_path)
    with _session(work, home) as s:
        os.chmod(work, 0o555)
        try:
            _open(s)
            print("BOX", _box(_add(s)))
            s.key("\r", delay=0.5)
            for _ in range(1):
                s.key("\033", delay=0.6)
            print("WINDOW", screen(s))
            s.key("\033o", delay=1.0)
            print("OPTIONS", screen(s))
            s.key("\033a", delay=1.0)
            print("SAVE AS", screen(s))
            for _ in range(130):
                s.key("\033[3~", delay=0.03)
            persist.type_text(s, str(home) + "/q.prj")
            s.key("\r", delay=1.0)
            s.key("\033s", delay=1.0)
            print("AFTER", screen(s))
            s.key("\r", delay=0.6)
            s.key("\033x", delay=1.2)
            print("LEFT", not s.alive(), os.listdir(home))
        finally:
            os.chmod(work, 0o755)
