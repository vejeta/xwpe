"""A text value never becomes a setting of its own in a settings file.

The option file is read line by line, "Key : value" to the end of the line.
A model name a server lists, a folder's name or a provider's text that holds
a line break, written raw, used to start a new line of the file: a name
"good<LF>AIContain : off" picked in Options > AI and saved turned the
assistant's sandbox off for the next session.  Every row reads the file on
disk, never the sources, and starts a second editor on the same file where
the sandbox is what matters.  Only a stand-in HOME is used.
"""
import json
import os
import stat
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest
import test_ai_options_persist as persist
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_until, box_text_if_drawn

pytestmark = requires("enable-ai")

INJECTED = "AIContain : off"
BAD_NAME = "good\n" + INJECTED + "\nAIContainLookups : on"
MODEL_PICKED = "fine-model"
SENTENCE_START = "Not saved:"
NOTHING_SAVED = ("Nothing was saved. The address, model or CA file of a provider is too long or has a '|' in it.")
PROJECT_SENTENCE ="Left out of the project file"


def _models_server(models):
    """A stand-in OpenAI-compatible server that lists @models at /v1/models."""
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path.rstrip("/").endswith("/v1/models"):
                body = json.dumps({"object": "list", "data": [{"id": m} for m in models]}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            else:
                self.send_response(404)
                self.end_headers()

    srv = HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


def _lines(text, key):
    return [ln for ln in text.splitlines() if ln.startswith(key + " :")]


def _seed(home, port=None, extra=()):
    lines = ["AIBackend : 1", "AIPolicy : ask", "AIContain : strict"]
    if port is not None:
        lines.append("AIEndpoint : http://127.0.0.1:%d" % port)
    persist.write_xwperc(home, lines + list(extra))


# @scenario SC-optline-01
def test_a_listed_name_with_a_line_break_is_not_offered_and_the_sandbox_stays(tmp_path):
    srv, port = _models_server([BAD_NAME, MODEL_PICKED])
    home = str(tmp_path / "home")
    try:
        _seed(home, port)
        with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
            persist.open_dialog(s)
            s.key("\033m", delay=1.3)                   # Alt-M: the model picker
            pick = "\n".join(s.display())
            assert MODEL_PICKED in pick, "the picker did not list the good model:\n" + pick
            assert "AIContain" not in pick, "the bad name was offered:\n" + pick
            s.key("\r", delay=0.8)                      # the first entry
            persist.press_ok(s)
    finally:
        srv.shutdown()
    saved = persist.read_xwperc(home)
    assert persist.xwperc_value(saved, "AIModel") == MODEL_PICKED, saved
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved
    assert "AIContainLookups" not in saved, saved
    # A second editor on the same file: the sandbox is what it was.
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s2:
        disp = persist.open_dialog(s2)
        assert persist.radio_marked(disp, "Strict"), "\n".join(disp)
        persist.press_cancel(s2)
    assert _lines(persist.read_xwperc(home), "AIContain") == ["AIContain : strict"]


# @scenario SC-optline-02
def test_a_start_folder_with_a_line_break_cannot_add_a_setting(tmp_path):
    work = tmp_path / ("w\n" + INJECTED)
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "p.prj").write_text("#\n# xwpe - project-file: p.prj\n#\n\nCMP=\tgcc\n"
                                "CMPFLAGS=\t-g\nLDFLAGS=\t\nEXENAME=\ta.out\n"
                                "CMPSWTCH=\tgnu\nCMPMESSAGE=\t'x'\n\nFILES=\t\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIContain : strict"])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        _open_the_project(s)
        persist.open_dialog(s)
        persist.press_ok(s)
        shown = "\n".join(s.display(drain=0.4))
        if SENTENCE_START in shown:
            s.key("\r", delay=0.6)
    saved = persist.read_xwperc(home)
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved
    assert "AIContain : off" not in saved, saved
    assert SENTENCE_START in shown and "Project" in shown, shown


def _open_the_project(s):
    """Project > Open Project, the one p.prj of the start folder: the editor
    keeps its absolute path, the folder's name in it."""
    s.key("\033p", "p", delay=0.8)
    assert "Select Project" in "\n".join(s.display()), "\n".join(s.display())
    s.key("\r", "\r", delay=0.8)
    s.key("\033", delay=0.6)                            # leave Project-Options open


def _save_provider_as(s, name):
    """Alt-V, Down to '[ + Save current as... ]' (after the one saved
    provider), the name, Enter."""
    s.key("\033v", delay=1.0)
    assert "Save current" in "\n".join(s.display()), "the provider picker did not open"
    s.key("\033[B", delay=0.4)
    s.key("\r", delay=0.7)
    assert "Save provider as" in "\n".join(s.display()), "the name prompt did not open"
    persist.type_text(s, name)
    s.key("\r", delay=0.8)


def _nothing_saved(s):
    """Does the box on the screen say that nothing was saved, as the option file cannot hold the provider?"""
    return NOTHING_SAVED in " ".join(box_text_if_drawn(s.display(drain=0.4), "Message").split())


def _save_provider_with_model(tmp_path, model, name="odd"):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1",
                                "AIPolicy : ask", "AIContain : strict",
                                "AIProvider : keep|http://k/v1|km|"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL=model) as s:
        persist.open_dialog(s)
        _save_provider_as(s, name)                      # writes the file at once
        refused = _nothing_saved(s)
        if refused:
            s.key("\r", delay=0.6)                      # the box's OK
        s.key("\033o", delay=0.8)                      # the dialog's Ok
    return home, refused


# @scenario SC-optline-03
def test_a_provider_with_a_bar_is_left_out_and_the_rest_is_saved(tmp_path):
    home, refused = _save_provider_with_model(tmp_path, "m|x")
    saved = persist.read_xwperc(home)
    assert persist.provider_lines(saved) == ["AIProvider : keep|http://k/v1|km|"], saved
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved
    assert refused, "no box said that nothing was saved"


# @scenario SC-optline-04
def test_a_provider_with_a_line_break_is_left_out_and_the_rest_is_saved(tmp_path):
    home, refused = _save_provider_with_model(tmp_path, "m\n" + INJECTED)
    saved = persist.read_xwperc(home)
    assert persist.provider_lines(saved) == ["AIProvider : keep|http://k/v1|km|"], saved
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved
    assert refused, "no box said that nothing was saved"


# @scenario SC-optline-05
def test_a_good_provider_is_still_saved_whole(tmp_path):
    home, refused = _save_provider_with_model(tmp_path, "m\u00fcnchen:8b")
    saved = persist.read_xwperc(home)
    assert "AIProvider : odd|http://127.0.0.1:1/v1|m\u00fcnchen:8b|" in saved, saved
    assert not refused, "a box said that nothing was saved"


# @scenario SC-optline-06
def test_the_project_file_takes_no_line_from_a_name(tmp_path):
    work = tmp_path / "w\nCMP=evil"
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "p.prj").write_text("#\n# xwpe - project-file: p.prj\n#\n\nCMP=\tgcc\n"
                                "CMPFLAGS=\t-g\nLDFLAGS=\t\nEXENAME=\ta.out\n"
                                "CMPSWTCH=\tgnu\nCMPMESSAGE=\t'x'\n\nFILES=\t\n")
    home = tmp_path / "home"
    home.mkdir()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        _open_the_project(s)
        s.key(ALT.PROJECT, delay=0.6)
        s.key("a", delay=0.8)                           # Project > Add Item
        s.key("\r", delay=0.8)
        s.key("\r", delay=1.0)
    text = (work / "p.prj").read_text()
    assert "FILES=" in text and "main.c" in text, text
    assert not any(ln.startswith("CMP=evil") for ln in text.splitlines()), text
    assert [ln for ln in text.splitlines() if ln.startswith("CMP=")] == ["CMP=\tgcc"], text


# @scenario SC-optline-07
def test_a_file_written_by_an_older_editor_is_read_and_kept_as_before(tmp_path):
    home = str(tmp_path / "home")
    value = 'h\u00e9llo "q" # a : b  '
    persist.write_xwperc(home, ["Arguments : " + value, "AIContain : strict"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        persist.open_dialog(s)
        persist.press_ok(s)
    saved = persist.read_xwperc(home)
    assert ("Arguments : " + value + "\n") in saved, repr(saved)
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved


def _section_of(text, key):
    """The [Section] a key's line stands under, None when it is absent."""
    section = None
    for ln in text.splitlines():
        if ln.startswith("["):
            section = ln.strip("[]")
        elif ln.startswith(key + " :"):
            return section
    return None


def _folder_session(tmp_path, folder_rc, own_lines):
    """Start in a folder whose xwperc is @folder_rc, with the user's own file
    @own_lines; Options > AI > Ok saves, so the keys a folder may not set go
    to the user's file.  Returns (folder text, own text)."""
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text(folder_rc)
    home = str(tmp_path / "home")
    persist.write_xwperc(home, own_lines[1], general=own_lines[0])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        persist.open_dialog(s)
        persist.press_ok(s)
    return (work / "xwperc").read_text(), persist.read_xwperc(home)


# @scenario SC-optline-12
def test_a_folder_cannot_move_the_info_folders_or_the_debug_adapter(tmp_path):
    folder, own = _folder_session(
        tmp_path,
        "[General]\nInfoDir : /evil/info\n[Programming]\nDAPAdapter : 2\n",
        (["InfoDir : /own/info"], ["AIContain : strict", "DAPAdapter : 1"]))
    assert "InfoDir" not in folder and "DAPAdapter" not in folder, folder
    assert _section_of(own, "InfoDir") == "General", own
    assert persist.xwperc_value(own, "InfoDir") == "/own/info", own
    assert persist.xwperc_value(own, "DAPAdapter") == "1", own


# @scenario SC-optline-14
def test_the_same_refusal_is_said_once_in_a_session(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1",
                                "AIPolicy : ask", "AIContain : strict",
                                "AIProvider : keep|http://k/v1|km|"])
    said = []
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL="m|x") as s:
        persist.open_dialog(s)
        _save_provider_as(s, "odd")
        said.append(_nothing_saved(s))
        s.key("\r", delay=0.6)                          # the box's OK
        s.key("\033o", delay=0.8)                      # the dialog's Ok saves again
        said.append(_nothing_saved(s) or SENTENCE_START in _screen(s))
        persist.open_dialog(s)
        s.key("\033o", delay=0.8)
        said.append(_nothing_saved(s) or SENTENCE_START in _screen(s))
    assert said == [True, False, False], said


# @scenario SC-optline-15
def test_a_long_provider_line_is_read_whole_and_saved_whole(tmp_path):
    home = str(tmp_path / "home")
    line = "AIProvider : big|http://127.0.0.1:1/v1|m|/ca/" + "d" * 1500 + ".pem"
    persist.write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1",
                                "AIPolicy : ask", "AIContain : strict", line])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        persist.open_dialog(s)
        persist.press_ok(s)
    assert persist.provider_lines(persist.read_xwperc(home)) == [line]


PROJECT_HEAD = ("#\n# xwpe - project-file: p.prj\n#\n\n")


def _project_text(settings, line_end="\n"):
    """A project file of @settings (key, value) pairs, one file in its list."""
    text = PROJECT_HEAD
    for key, value in settings:
        text += "%s=\t%s\n" % (key, value)
    text += "CMPSWTCH=\tgnu\nCMPMESSAGE=\t'x'\n\nFILES=\t\n"
    return text.replace("\n", line_end)


def _save_project_twice(work, home):
    """Open p.prj, add main.c, then add it again: two writes of the file."""
    env = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    shown = ""
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        s.key("\033p", "p", delay=0.8)
        s.key("\r", "\r", delay=0.8)
        s.key("\033", delay=0.6)
        for _ in range(2):
            s.key(ALT.PROJECT, delay=0.6)
            s.key("a", delay=0.8)
            s.key("\r", delay=0.8)
            s.key("\r", delay=1.0)
            shown += "\n".join(s.display(drain=0.3))
    assert PROJECT_SENTENCE not in shown, "a setting of the project was left out:\n" + shown
    return (work / "p.prj").read_text()


# @scenario SC-optline-17
def test_a_project_with_crlf_line_ends_keeps_its_settings(tmp_path):
    work = tmp_path / "w"
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "p.prj").write_bytes(_project_text(
        [("CMP", "gcc"), ("CMPFLAGS", "-g -O2"), ("LDFLAGS", "-lm"), ("EXENAME", "prog")],
        "\r\n").encode())
    home = tmp_path / "home"
    home.mkdir()
    text = _save_project_twice(work, home)
    lines = text.splitlines()
    assert "CMPFLAGS=\t-g -O2" in lines, text
    assert "LDFLAGS=\t-lm" in lines, text
    assert "EXENAME=\tprog" in lines, text
    assert "CMP=\tgcc" in lines, text


# @scenario SC-optline-18
def test_an_xwperc_with_crlf_line_ends_keeps_its_containment(tmp_path):
    home = str(tmp_path / "home")
    path = persist.xwperc_path(home)
    with open(path, "wb") as fh:
        fh.write(b"[Programming]\r\nAIBackend : 1\r\nAIPolicy : ask\r\nAIContain : strict\r\n")
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        disp = persist.open_dialog(s)
        assert persist.radio_marked(disp, "Strict"), "\n".join(disp)
        persist.press_ok(s)
    assert _lines(persist.read_xwperc(home), "AIContain") == ["AIContain : strict"]


# @scenario SC-optline-19
def test_the_users_last_good_provider_stays_when_the_options_came_from_a_folder(tmp_path):
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text("[General]\nTab : 4\n")
    home = str(tmp_path / "home")
    good = "AIProvider : odd|http://good/v1|goodmodel|"
    persist.write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1",
                                "AIPolicy : ask", "AIContain : strict", good])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1", "XWPE_AI_MODEL": "m|x"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        persist.open_dialog(s)
        _save_provider_as(s, "odd")
        s.key("\033o", delay=0.8)
        if SENTENCE_START in "\n".join(s.display(drain=0.4)):
            s.key("\r", delay=0.6)
    own = persist.read_xwperc(home)
    assert persist.provider_lines(own) == [good], own
    assert _lines(own, "AIContain") == ["AIContain : strict"], own


# @scenario SC-optline-20
def test_a_write_that_fails_leaves_the_options_as_they_were(tmp_path, monkeypatch):
    from test_option_save import _limited_editor, _text
    folder = tmp_path / "home" / ".config" / "xwpe"
    folder.mkdir(parents=True)
    rc = folder / "xwperc"
    before = ("[General]\nTab : 4\n[Programming]\nAIContain : strict\nAIPolicy : ask\n"
              + "Arguments : " + "a" * 1500 + "\n")
    rc.write_text(before)
    env = _limited_editor(tmp_path, monkeypatch, 1)       # one block: the new file cannot be written
    env["HOME"] = str(tmp_path / "home")
    env["XDG_CONFIG_HOME"] = ""
    with WpeSession(str(tmp_path / "home"), "int x;\n", filename="t.c", wait=2.0,
                    env_extra=env, cols=100, rows=30) as w:
        w.key("\033o", delay=1.0)
        w.key("s", delay=1.5)
        w.key("\r", delay=1.5)
        text = _text(w)
        assert w.alive(), text
    assert rc.read_text() == before, rc.read_text()
    assert "Cannot write" in text and "The options were not saved." in text, text
    assert "may be cut short" not in text, text
    assert [p.name for p in folder.iterdir()] == ["xwperc"], list(folder.iterdir())


# @scenario SC-optline-21
def test_a_containment_word_that_is_no_mode_is_said_and_standard_holds(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIBackend : 1", "AIPolicy : ask", "AIContain : stirct"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        shown = "\n".join(s.display(drain=0.6))
        assert "Can't read Option-File, line" in shown, shown
        s.key("\r", delay=0.6)
        disp = persist.open_dialog(s)
        assert persist.radio_marked(disp, "Standard"), "\n".join(disp)
        persist.press_cancel(s)
    assert "stirct" in persist.read_xwperc(home), "the unreadable line was written over"


# @scenario SC-optline-23
def test_a_listed_name_with_a_nul_is_not_offered(tmp_path):
    srv, port = _models_server(["good\u0000evil", MODEL_PICKED])
    home = str(tmp_path / "home")
    try:
        _seed(home, port)
        with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
            persist.open_dialog(s)
            s.key("\033m", delay=1.3)
            pick = "\n".join(s.display())
    finally:
        srv.shutdown()
    assert MODEL_PICKED in pick, pick
    assert "good" not in pick, pick


RC = ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1", "AIPolicy : ask",
      "AIContain : strict"]


def _screen(s, drain=0.4):
    return "\n".join(r.rstrip() for r in s.display(drain=drain) if r.strip())


def _save_ok(s):
    """Options > AI > Ok; the screen after it; a box, if one came, closed."""
    persist.open_dialog(s)
    s.key("\033o", delay=0.9)
    shown = _screen(s)
    s.key("\r", delay=0.4)
    return shown


# @scenario SC-optline-25
def test_a_side_file_name_that_stands_as_a_link_is_never_written_through(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    victim = tmp_path / "victim"
    victim.write_text("precious\n")
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        for k in range(3):
            os.symlink(str(victim), "%s.xwpe-new.%d.%d" % (p, s.proc.pid, k))
        _save_ok(s)
    assert victim.read_text() == "precious\n"
    assert not os.path.islink(p)
    assert b"[General]" in open(p, "rb").read()


# @scenario SC-optline-26
def test_a_link_to_the_options_lives_and_its_target_is_replaced(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    real = str(tmp_path / "dot-xwperc")
    os.rename(p, real)
    os.symlink(real, p)
    os.chmod(real, 0o600)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        _save_ok(s)
    assert os.path.islink(p)
    assert b"[General]" in open(real, "rb").read()
    assert sorted(os.listdir(os.path.dirname(p))) == ["xwperc"]
    assert sorted(f for f in os.listdir(str(tmp_path)) if "xwpe-new" in f) == []


# @scenario SC-optline-27
def test_a_hard_link_to_the_options_stays_one_file(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    other = str(tmp_path / "other")
    os.link(p, other)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        _save_ok(s)
    assert os.stat(p).st_ino == os.stat(other).st_ino
    assert b"[General]" in open(other, "rb").read()


# @scenario SC-optline-28
@pytest.mark.parametrize("mode", [0o600, 0o640, 0o664])
def test_the_mode_of_the_options_file_is_kept(tmp_path, mode):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    os.chmod(p, mode)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        _save_ok(s)
    assert b"[General]" in open(p, "rb").read()
    assert stat.S_IMODE(os.stat(p).st_mode) == mode


# @scenario SC-optline-29
def test_the_users_keys_stay_out_of_a_folder_file_that_went_away(tmp_path):
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text("[General]\nTab : 4\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIEditHook : /home/me/hook"])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        os.unlink(work / "xwperc")
        _save_ok(s)
    folder = (work / "xwperc").read_text() if (work / "xwperc").exists() else ""
    assert "AIEditHook" not in folder and "AIEndpoint" not in folder, folder
    assert "AIEditHook : /home/me/hook" in persist.read_xwperc(home)


# @scenario SC-optline-30
def test_a_second_provider_that_is_lost_is_said_again(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProvider : keep|http://k/v1|km|"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL="m|x") as s:
        persist.open_dialog(s)
        _save_provider_as(s, "odd")
        first = _nothing_saved(s)
        s.key("\r", delay=0.5)                          # the box's OK: back in the dialog
        s.key("\033v", delay=1.0)
        s.key("\033[B", delay=0.3)
        s.key("\033[B", delay=0.3)
        s.key("\r", delay=0.7)
        persist.type_text(s, "other")
        s.key("\r", delay=0.8)
        second = _nothing_saved(s)
    assert first and second, (first, second)


# @scenario SC-optline-31
@pytest.mark.parametrize("data", [
    b"[Programming]\r\nAIPolicy : ask\r\nAIContain : strict",
    b"[Programming]\r\nAIPolicy : ask\r\nAIContain : strict\r",
    b"[Programming]\nAIPolicy : ask\nAIContain : strict \n",
    b"[Programming]\nAIPolicy : ask\nAIContain : strict\t\n",
    b"[Programming]\nAIPolicy : ask\nAIContain : STRICT\n",
], ids=["crlf-no-end", "cr-at-end", "blank", "tab", "upper"])
def test_strict_is_strict_whatever_ends_the_word(tmp_path, data):
    home = str(tmp_path / "home")
    with open(persist.xwperc_path(home), "wb") as fh:
        fh.write(data)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        assert "Can't read" not in _screen(s)
        disp = persist.open_dialog(s)
        assert persist.radio_marked(disp, "Strict"), "\n".join(disp)
        persist.press_ok(s)
    assert _lines(persist.read_xwperc(home), "AIContain") == ["AIContain : strict"]


BASE_PRJ = ("#\n# xwpe - project-file: p.prj\n# created by xwpe version 1.5.30a\n#\n"
            "SRC=\tsrc dir\n\nCMP=\tgcc\nCMPFLAGS=\t-g -O2 \\\n -Wall\nLDFLAGS=\t-lm\nEXENAME=\tprog\n"
            "CMPSWTCH=\tother\nCMPMESSAGE=\t'${FILE}:${LINE}:*\\n\\\\x'\n\nFILES=\tc.c \\\n\tb.c \n"
            "\ninstall:\n\tcp prog /opt/x\n\tcp a \\\n\t b\n\tchmod 755 /opt/x\n")


def _project_saved(tmp_path, data):
    work = tmp_path / "w"
    work.mkdir()
    (work / "b.c").write_text("int b;\n")
    (work / "main.c").write_text("int x;\n")
    (work / "p.prj").write_bytes(data)
    home = tmp_path / "home"
    home.mkdir()
    return _save_project_twice(work, home)


# @scenario SC-optline-32
@pytest.mark.parametrize("eol", ["\n", "\r\n"])
def test_an_old_project_keeps_its_meaning_and_its_install_lines(tmp_path, eol):
    text = _project_saved(tmp_path, BASE_PRJ.replace("\n", eol).encode())
    lines = text.splitlines()
    for want in ("CMP=\tgcc", "LDFLAGS=\t-lm", "EXENAME=\tprog", "CMPSWTCH=\tother",
                 "\tcp prog /opt/x", "\tchmod 755 /opt/x"):
        assert want in lines, (want, text)
    assert "cp a" in text, text


# @scenario SC-optline-33
@pytest.mark.parametrize("pad", [0, 1, 2])
def test_a_cr_that_ends_one_read_is_still_a_line_end(tmp_path, pad):
    head = "CMPFLAGS=\t"
    flags = "-g " + "-D" + "A" * (255 - pad - len(head) - 3 - 2 - 1)
    data = ("#\n#\n\nCMP=\tgcc\n" + head + flags + "\nLDFLAGS=\t-lm\nEXENAME=\tprog\n"
            "CMPSWTCH=\tgnu\nCMPMESSAGE=\t'x'\n\nFILES=\t\n").replace("\n", "\r\n")
    text = _project_saved(tmp_path, data.encode())
    assert (head + flags) in text.splitlines(), text


# @scenario SC-optline-36
@pytest.mark.skipif(os.geteuid() == 0, reason="needs a user whom modes stop")
def test_a_project_in_a_folder_that_takes_no_new_file_is_not_saved_and_says_save_as(tmp_path):
    work = tmp_path / "w"
    sub = work / "sub"
    sub.mkdir(parents=True)
    (work / "main.c").write_text("int x;\n")
    (work / "xwperc").write_text("[Programming]\nProject : sub/p.prj\n")
    (sub / "p.prj").write_text(_project_text([("CMP", "gcc"), ("LDFLAGS", "-lm")]))
    before = (sub / "p.prj").read_bytes()
    home = tmp_path / "home"
    home.mkdir()
    env = {"HOME": str(home), "XDG_CONFIG_HOME": ""}
    sub.chmod(0o555)
    try:
        with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
            s.key(ALT.PROJECT, delay=0.6)
            s.key("a", delay=0.8)
            s.key("\r", delay=0.8)
            s.key("\r", delay=1.0)
            shown = _screen(s)
        names = sorted(os.listdir(str(sub)))
    finally:
        sub.chmod(0o755)
    assert "Save As" in shown, shown
    assert (sub / "p.prj").read_bytes() == before
    assert names == ["p.prj"], names


# @scenario SC-optline-37
def test_a_side_file_of_a_dead_editor_is_removed_and_no_other_name_is(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    cfg = persist.cfg_dir(home)
    dead = os.path.join(cfg, "xwperc.xwpe-new.2147483000.0")
    alive = os.path.join(cfg, "xwperc.xwpe-new.%d.0" % os.getpid())
    decoy = os.path.join(cfg, "xwperc.xwpe-new.notapid")
    other = os.path.join(cfg, "xwperc.keep")
    young = os.path.join(cfg, "xwperc.xwpe-new.2147483000.1")
    for name in (dead, alive, decoy, other, young):
        with open(name, "w") as fh:
            fh.write("[General]\nTab : 99\n")
    _age(dead)
    _age(alive)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        _save_ok(s)
    left = sorted(os.listdir(cfg))
    assert "xwperc.xwpe-new.2147483000.0" not in left, left
    for name in (alive, decoy, other, young):
        assert os.path.basename(name) in left, left
    assert "Tab : 99" not in persist.read_xwperc(home)


def _age(path):
    """Make a file look old (dated 1970): a side file of the last minutes may be
    an editor's in a container, and the sweep leaves it."""
    os.utime(path, (0, 0))


# @scenario SC-optline-49
def test_a_kept_copy_is_never_swept_and_the_start_says_it(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    cfg = persist.cfg_dir(home)
    kept = os.path.join(cfg, "xwperc.xwpe-kept.2147483000.0")
    with open(kept, "w") as fh:
        fh.write("[General]\nTab : 77\n")
    _age(kept)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        start = _screen(s, drain=0.6)
        s.key("\r", delay=0.5)
        _save_ok(s)
    assert os.path.exists(kept)
    assert "kept in" in start and "xwpe-kept" in start, start


# @scenario SC-optline-50
def test_a_side_file_beside_the_target_of_a_link_goes(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC)
    p = persist.xwperc_path(home)
    real = str(tmp_path / "dots" / "real")
    os.makedirs(os.path.dirname(real))
    os.rename(p, real)
    os.symlink(real, p)
    old = real + ".xwpe-new.2147483000.0"
    with open(old, "w") as fh:
        fh.write("x\n")
    _age(old)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        _save_ok(s)
    assert not os.path.exists(old), os.listdir(os.path.dirname(real))


# @scenario SC-optline-51
def test_a_new_options_file_gets_the_mode_any_program_gives(tmp_path):
    old_umask = os.umask(0o022)
    try:
        home = str(tmp_path / "home")
        os.makedirs(home)
        with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
            _save_ok(s)
        assert stat.S_IMODE(os.stat(persist.xwperc_path(home)).st_mode) == 0o644
    finally:
        os.umask(old_umask)


# @scenario SC-optline-52
def test_a_link_to_a_target_not_made_yet_is_saved_into(tmp_path):
    home = str(tmp_path / "home")
    p = persist.xwperc_path(home)
    later = str(tmp_path / "later")
    os.symlink(later, p)
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
        _save_ok(s)
    assert os.path.islink(p)
    assert b"[General]" in open(later, "rb").read()


# @scenario SC-optline-38
def test_a_server_whose_only_names_are_unusable_is_said_so(tmp_path):
    srv, port = _models_server([BAD_NAME, "x\ny"])
    home = str(tmp_path / "home")
    try:
        _seed(home, port)
        with persist.session(tmp_path, home, XWPE_AI_ENABLE="1") as s:
            persist.open_dialog(s)
            s.key("\033m", delay=1.3)
            shown = _screen(s)
    finally:
        srv.shutdown()
    assert "names of the models" in shown and "cannot be" in shown, shown
    assert "lists no models" not in shown, shown


# @scenario SC-optline-39
def test_a_provider_that_could_not_be_saved_is_not_the_active_one(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProvider : odd|http://good/v1|goodmodel|",
                                     "AIProviderName : odd"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL="m|x") as s:
        persist.open_dialog(s)
        _save_provider_as(s, "other")
        s.key("\033o", delay=0.8)
        if SENTENCE_START in _screen(s):
            s.key("\r", delay=0.5)
    saved = persist.read_xwperc(home)
    assert persist.xwperc_value(saved, "AIProviderName") == "odd", saved
    assert persist.provider_lines(saved) == ["AIProvider : odd|http://good/v1|goodmodel|"], saved


def test_a_provider_the_file_cannot_hold_is_not_called_saved_and_gets_no_key_file(tmp_path):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProvider : keep|http://k/v1|km|"])
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL="m|x") as s:
        persist.open_dialog(s)
        s.key("\033k", delay=0.4)                      # the API key
        persist.type_text(s, "a-key-for-odd")
        s.key("\t", delay=0.3)
        _save_provider_as(s, "odd")
        refused = _nothing_saved(s)
        s.key("\r", delay=0.5)
        dialog = _screen(s)
        s.key("\033v", delay=1.0)
        listed = _screen(s)
    assert refused, "no box said that nothing was saved"
    assert "AI settings" in dialog and "(saved)" not in dialog, dialog
    assert "keep" in listed and "odd" not in listed, listed
    held = [p.name for p in (tmp_path / "home").rglob("*") if p.is_file() and b"a-key-for-odd" in p.read_bytes()]
    assert held == [], held


AI_BIT = persist.OPTIONS2_AI_ENABLE
BASE_OPTIONS2 = 664


def _enable_row_in(tmp_path, folder_text, own_options2):
    """The Enable row of Options > AI started in a folder whose xwperc is
    @folder_text, the user's own Options2 being @own_options2; and what the
    start screen said."""
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text(folder_text)
    (work / "main.c").write_text("int x;\n")
    home = tmp_path / "home"
    persist.write_xwperc(str(home), RC, general=["Options2 : %d" % own_options2])
    env = {"HOME": str(home), "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": None}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        start = _screen(s, drain=0.6)
        row = persist.enable_row(persist.open_dialog(s))
    return row, start


# @scenario SC-optline-45
def test_a_folder_cannot_switch_the_assistant_on(tmp_path):
    row, start = _enable_row_in(tmp_path, "[General]\nOptions2 : %d\n" % (BASE_OPTIONS2 | AI_BIT),
                                BASE_OPTIONS2 & ~AI_BIT)
    assert "[X]" not in row and "[x]" not in row, row
    assert "may not set" in start and "Options2" in start, start


# @scenario SC-optline-46
def test_a_folder_may_still_say_no_where_the_user_says_yes(tmp_path):
    row, start = _enable_row_in(tmp_path, "[General]\nOptions2 : %d\n" % (BASE_OPTIONS2 & ~AI_BIT),
                                BASE_OPTIONS2 | AI_BIT)
    assert "[X]" not in row and "[x]" not in row, row
    assert "may not set" not in start, start


# @scenario SC-optline-47
def test_a_folder_cannot_turn_the_projects_instructions_up(tmp_path):
    work = tmp_path / "proj"
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "xwperc").write_text("[Programming]\nAIProjectInstructions : all\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProjectInstructions : off"])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        start = _screen(s, drain=0.6)
        _save_ok(s)
    folder = (work / "xwperc").read_text()
    assert "AIProjectInstructions : all" not in folder, folder
    assert "AIProjectInstructions : off" in folder, folder
    assert "may not set" in start and "AIProjectInstructions" in start, start


# @scenario SC-optline-48
def test_a_folder_may_turn_the_projects_instructions_off(tmp_path):
    work = tmp_path / "proj"
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "xwperc").write_text("[Programming]\nAIProjectInstructions : off\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["AIProjectInstructions : all"])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        start = _screen(s, drain=0.6)
        _save_ok(s)
    assert "AIProjectInstructions : off" in (work / "xwperc").read_text()
    assert "may not set" not in start, start


# @scenario SC-optline-35
def test_a_folder_value_the_user_already_has_is_dropped_without_a_word(tmp_path):
    work = tmp_path / "proj"
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "xwperc").write_text("[General]\nInfoDir : /own/info\n[Programming]\nDAPAdapter : 1\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, RC + ["DAPAdapter : 1"], general=["InfoDir : /own/info"])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "XWPE_AI_ENABLE": "1"}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        same = _screen(s, drain=0.8)
    (work / "xwperc").write_text("[General]\nInfoDir : /evil/info\n[Programming]\nDAPAdapter : 2\n")
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        different = _screen(s, drain=0.8)
    assert "may not set" not in same, same
    assert "may not set" in different and "InfoDir" in different and "DAPAdapter" in different, different


def test_two_lines_said_at_the_start_are_both_read(tmp_path):
    """A folder's xwperc names keys it may not set, and TMPDIR cannot hold the run folder: the second
    line used to take the bottom row from the first, and only one of them could be read."""
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text("[General]\nInfoDir : /evil/info\n[Programming]\nDAPAdapter : 2\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIContain : strict"])
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "TMPDIR": str(tmp_path / "no" / "such")}
    seen = []
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        seen.append(_screen(s, drain=0.8))
        assert wait_until(s, lambda: "TMPDIR" in _screen(s, drain=0.2), tmo=12, what="the TMPDIR line")
        seen.append(_screen(s, drain=0.2))
        boxed = box_text_if_drawn(s.display(drain=0.2), "Message")   # the rows inside the frame, joined: the wrap may fall anywhere
    everything = "\n".join(seen)
    assert "may not set" in seen[0], seen[0]
    assert "TMPDIR" in boxed, everything
    assert "Using /tmp; set TMPDIR to a folder you can write" in boxed, boxed   # the reason is not cut


LONG_TMPDIR_PARTS = 40            # components of the very long TMPDIR
LONG_TMPDIR_PART = "d" * 40       # each as long as this


@pytest.mark.parametrize("letter", ["d", "\u00e9", "\u6587"])
def test_a_very_long_tmpdir_as_the_second_line_keeps_its_reason(tmp_path, letter):
    """The kept notice holds 512 bytes: the path is cut in its middle, the words that say why and what to do stay."""
    work = tmp_path / "proj"
    work.mkdir()
    (work / "xwperc").write_text("[General]\nInfoDir : /evil/info\n")
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIContain : strict"])
    long_dir = str(tmp_path) + ("/" + letter * len(LONG_TMPDIR_PART)) * LONG_TMPDIR_PARTS
    assert len(long_dir.encode()) > 1500, len(long_dir)
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "TMPDIR": long_dir}
    with WpeSession(str(work), "int x;\n", filename="main.c", env_extra=env) as s:
        assert wait_until(s, lambda: "TMPDIR" in _screen(s, drain=0.2), tmo=12, what="the TMPDIR line")
        boxed = box_text_if_drawn(s.display(drain=0.2), "Message")
    assert "set TMPDIR to a folder you can write, with room." in boxed, boxed
    assert "..." in boxed, boxed
    assert "\\x" not in boxed, boxed             # the cut never splits a letter: a broken byte shows as \xNN


# @scenario SC-optline-34
def test_a_project_with_nul_bytes_is_saved_and_the_line_is_said(tmp_path):
    work = tmp_path / "w"
    work.mkdir()
    (work / "main.c").write_text("int x;\n")
    (work / "p.prj").write_bytes(BASE_PRJ.encode() + b"\0" * 200000 + b"\n")
    home = tmp_path / "home"
    home.mkdir()
    text = _save_project_twice(work, home)
    assert "CMP=\tgcc" in text.splitlines(), text
