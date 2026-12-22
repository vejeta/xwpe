"""The setting that gives commands names on the open network: AIContainLookups.

On a stub host (tests/host_tools.py, stub_host) names resolve in a command with the web on.  The
user turns that off in their own xwperc, with XWPE_AI_CONTAIN_LOOKUPS for one session, or with the
box "Names in commands" (Alt-N) in Options > AI.  Off means addresses only: a name fails at once, a
numeric address still works, the file a command reads has no server, and the header says
`web(addresses)`.  A project's xwperc may not set it, and the choice holds from the next command.
"""
import pytest

import test_ai_chat_web as chat_web
import wpe_driver
from build_config import requires
from contain_support import read_text
from host_tools import needs, stub_host
from test_ai_contain_face import face, helper_path, workspace  # noqa: F401  (fixtures)
from test_ai_contain_names import LOOKUP_ONLY, RESOLV_FILE, probe_lines, run_on_stub_host
from wpe_driver import ALT, pane_text_with_history

pytestmark = [
    requires("enable-ai"),
    needs("fact:namespaces", "fact:open-network", "fact:stub-host"),
]

OFF_IN_FILE = ["AIContainLookups : off"]
NUMERIC = "python3 -c 'import socket; print(socket.gethostbyname(\"203.0.113.7\"))'"
ADDRESS_WORD = "web(addresses)"
HEADER_NEEDLE = "[AI: mock"
FAST_FAILURE_S = 2.0
DIALOG_ROWS_MAX = 22     # the box and its frame: the room an 80x24 terminal leaves with the menu bar and the line below
ALT_NAMES = "\033n"
ALT_OK = "\033o"
NO_PLACE = "dns=none(no place for the resolver file)"


def header_of(text):
    """The pane header line in @text."""
    return next((line for line in text.splitlines() if HEADER_NEEDLE in line), "")


def read_header(holder):
    """A session callback that keeps the pane's header in @holder."""
    def keep(s):
        holder.append(header_of("\n".join(pane_text_with_history(s, [HEADER_NEEDLE]))))
    return keep


def assert_addresses_only(outs, took_limit=FAST_FAILURE_S):
    """The lookup failed at once, the numeric address worked, and the file shows no server."""
    got = probe_lines(outs[0])
    assert got.get("lookup") == "fail", "a name resolved with lookups off: " + outs[0]
    assert float(got["took"]) < took_limit, "the failure was not at once: " + outs[0]
    assert "203.0.113.7" in outs[1], "a numeric address no longer works: " + outs[1]
    assert "nameserver" not in outs[2].replace("# no name server", ""), outs[2]


COMMANDS = [LOOKUP_ONLY, NUMERIC, RESOLV_FILE]


# @scenario SC-ai-contain-lookups-file
def test_the_users_file_turns_lookups_off_and_the_header_says_so(tmp_path, monkeypatch):
    head = []
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, COMMANDS, probe=True, config=OFF_IN_FILE,
                                        session=read_header(head))
    assert_addresses_only(outs)
    assert ADDRESS_WORD in head[0], "the header does not say what is in force: " + head[0]


# @scenario SC-ai-contain-lookups-default
def test_with_no_setting_names_resolve_and_the_header_says_web(tmp_path, monkeypatch):
    head = []
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP_ONLY], probe=True,
                                        session=read_header(head))
    assert probe_lines(outs[0]).get("lookup") == host.answer, outs[0]
    assert ADDRESS_WORD not in head[0] and " web " in head[0], head[0]


# @scenario SC-ai-contain-lookups-env
def test_the_environment_turns_lookups_off_for_one_session(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, COMMANDS, probe=True,
                                        env_extra={"XWPE_AI_CONTAIN_LOOKUPS": "off"})
    assert_addresses_only(outs)


# @scenario SC-ai-contain-lookups-project
def test_a_project_file_cannot_turn_lookups_off(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP_ONLY], probe=True,
                                        project=OFF_IN_FILE)
    assert probe_lines(outs[0]).get("lookup") == host.answer, "a project file turned lookups off: " + outs[0]


def open_options(s):
    """Options > AI; the dialog's rows."""
    s.key(ALT.OPTIONS, delay=0.5)
    s.key("i", delay=0.6)
    rows = s.display()
    assert any("AI settings" in row for row in rows), "the AI settings dialog did not open:\n" + "\n".join(rows)
    return rows


def clear_names_box_and_ok(s):
    """A session step: open Options > AI, clear "Names in commands" by its key, Ok."""
    open_options(s)
    s.key(ALT_NAMES, delay=0.5)
    s.key(ALT_OK, delay=0.8)
    s._drain(0.4)


# @scenario SC-ai-contain-lookups-box
def test_clearing_the_box_saves_off_and_the_next_command_gets_addresses_only(tmp_path, monkeypatch):
    head = []
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, COMMANDS, probe=True,
                                        env_extra={"XDG_CONFIG_HOME": ""}, before=clear_names_box_and_ok,
                                        session=read_header(head))
    saved = read_text(tmp_path / "ws" / ".config" / "xwpe" / "xwperc")
    assert "AIContainLookups : off" in saved.splitlines(), "the file does not say off:\n" + saved
    assert_addresses_only(outs)
    assert ADDRESS_WORD in head[0], head[0]


# @scenario SC-ai-contain-lookups-layout
def test_the_box_sits_under_the_web_box_with_its_own_key_and_the_dialog_fits_80_by_24(tmp_path):
    with wpe_driver.WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                               env_extra={"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
                                          "XDG_CONFIG_HOME": ""}) as s:
        rows = open_options(s)
    top = next(i for i, row in enumerate(rows) if "AI settings" in row)
    bottom = next(i for i, row in enumerate(rows) if i > top and "Cancel" in row)
    assert bottom - top + 2 <= DIALOG_ROWS_MAX and all(len(row.rstrip()) <= 80 for row in rows), \
        "the dialog does not fit 80x24"
    web = next(i for i, row in enumerate(rows) if "Web access" in row)
    assert "Names in commands" in rows[web + 1], "the box is not under the web box:\n" + "\n".join(rows)
    assert rows[web].index("Web access") == rows[web + 1].index("Names in commands"), "the two boxes are not aligned"
    assert any("Ok" in row for row in rows) and any("Cancel" in row for row in rows)
    labels = ["Enable AI assistant", "Web access", "Names in commands", "Model (Alt-M)", "Provider (Alt-V)",
              "Endpoint (Alt-U)", "CA file (Alt-C)", "API key (Alt-K)", "Advanced (Alt-A)"]
    assert all(any(label in row for row in rows) for label in labels), "a label of the box is gone"
    # The keys the box answers to: the ones spelled in the labels, and Alt-E, Alt-W, Alt-N, Alt-O of the
    # boxes and buttons whose key the glyph shows.  No letter is given twice.
    spelled = [label.rsplit("Alt-", 1)[1][0] for label in labels if "Alt-" in label] + ["E", "W", "N", "O"]
    assert len(spelled) == len(set(spelled)), "two fields of the box answer to one key: %r" % spelled


# @scenario SC-ai-contain-lookups-notice
@pytest.mark.parametrize("config, second", [
    ([], "through this machine's resolver; Options > AI turns the lookups off."),
    (OFF_IN_FILE, "through this machine's resolver once Options > AI turns the lookups on."),
])
def test_the_first_use_web_notice_says_what_commands_can_do_with_names_in_force(tmp_path, config, second):
    first = "Commands the assistant runs can then reach the internet, and look names up"
    requests = []
    srv, port = chat_web._web_server(requests)
    try:
        chat_web._seed_xwperc(tmp_path, ["AISearchURL : " + chat_web._search_url(port)] + config)
        env = chat_web._mock_env(tmp_path, "TOOL web_search xwpe editor@@TURN@@ANSWER", policy="auto",
                                 XDG_CONFIG_HOME="")
        rows = chat_web._chat(tmp_path, env, "what is new?", ["Web access", first + " " + second],
                              keys_after=["n"], key_wait=chat_web.NOTICE_FIRST)
    finally:
        srv.shutdown()
    text = "\n".join(rows)
    assert first + " " + second in text, text


# @scenario SC-ai-contain-lookups-lane
def test_a_lane_has_no_state_folder_so_its_report_says_no_place_for_the_resolver_file(face, workspace, tmp_path):
    folder = tmp_path / "stubface"
    folder.mkdir()
    host = stub_host(folder, helper_path())
    done = face(["--workspace", str(workspace), "--net", "open", "--report", "--", "/bin/true"],
                wrap=lambda argv: [host.editor] + argv[1:])
    line = done.stdout.splitlines()[0] if done.stdout else done.stderr
    assert " net=open " in line and NO_PLACE in line, line
