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
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest
import test_ai_options_persist as persist
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_until

pytestmark = requires("enable-ai")

INJECTED = "AIContain : off"
BAD_NAME = "good\n" + INJECTED + "\nAIContainLookups : on"
MODEL_PICKED = "fine-model"
SENTENCE_START = "Not saved:"
PROJECT_SENTENCE = "Left out of the project file"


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


def _save_provider_with_model(tmp_path, model, name="odd"):
    home = str(tmp_path / "home")
    persist.write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1",
                                "AIPolicy : ask", "AIContain : strict",
                                "AIProvider : keep|http://k/v1|km|"])
    shown = ""
    with persist.session(tmp_path, home, XWPE_AI_ENABLE="1", XWPE_AI_MODEL=model) as s:
        persist.open_dialog(s)
        _save_provider_as(s, name)
        s.key("\033o", delay=0.8)                      # Ok: the save runs
        shown = "\n".join(s.display(drain=0.4))
        if SENTENCE_START in shown:
            s.key("\r", delay=0.6)                      # the sentence's OK
    return home, shown


# @scenario SC-optline-03
def test_a_provider_with_a_bar_is_left_out_and_the_rest_is_saved(tmp_path):
    home, shown = _save_provider_with_model(tmp_path, "m|x")
    saved = persist.read_xwperc(home)
    assert persist.provider_lines(saved) == ["AIProvider : keep|http://k/v1|km|"], saved
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved
    assert SENTENCE_START in shown and "AIProvider" in shown, shown


# @scenario SC-optline-04
def test_a_provider_with_a_line_break_is_left_out_and_the_rest_is_saved(tmp_path):
    home, shown = _save_provider_with_model(tmp_path, "m\n" + INJECTED)
    saved = persist.read_xwperc(home)
    assert persist.provider_lines(saved) == ["AIProvider : keep|http://k/v1|km|"], saved
    assert _lines(saved, "AIContain") == ["AIContain : strict"], saved
    assert SENTENCE_START in shown and "AIProvider" in shown, shown


# @scenario SC-optline-05
def test_a_good_provider_is_still_saved_whole(tmp_path):
    home, shown = _save_provider_with_model(tmp_path, "m\u00fcnchen:8b")
    saved = persist.read_xwperc(home)
    assert "AIProvider : odd|http://127.0.0.1:1/v1|m\u00fcnchen:8b|" in saved, saved
    assert SENTENCE_START not in shown, shown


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
