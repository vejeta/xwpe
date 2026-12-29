"""The setting that gives commands names on the open network: AIContainLookups.

On a stub host (tests/host_tools.py, stub_host) names resolve in a command with the web on.  The
user turns that off in their own xwperc, with XWPE_AI_CONTAIN_LOOKUPS for one session, or with the
box "Names in commands" (Alt-N) in Options > AI.  Off means addresses only: a name fails at once, a
numeric address still works, the file a command reads has no server, and the header says
`web(addresses)`.  A project's xwperc may not set it, and the choice holds from the next command.
"""
import os
import signal

import pytest

import gui_owner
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
LANE_END_S = 30          # a lane told to end takes its folder away and goes
DIALOG_ROWS_MAX = 22     # the box and its frame: the room an 80x24 terminal leaves with the menu bar and the line below
ALT_NAMES = "\033n"
ALT_OK = "\033o"
PLANTED = "search planted.example\nnameserver 127.0.0.53\noptions edns0\n"
FORWARDED = "nameserver 192.0.2.3\n"
ENV_NOTE_NEEDLE = "XWPE_AI_CONTAIN_LOOKUPS decides this session (on)"
UNREAD_NEEDLE ='AIContainLookups "of" is not on or off: read as off'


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


# @scenario SC-ai-contain-lookups-project-on
def test_a_project_file_cannot_turn_lookups_on_against_the_users_off(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, COMMANDS, probe=True, config=OFF_IN_FILE,
                                        project=["AIContainLookups : on"])
    assert_addresses_only(outs)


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


# @scenario SC-ai-contain-lookups-env-wins
def test_the_pane_says_the_variable_decides_when_the_box_is_cleared_and_the_variable_says_on(tmp_path, monkeypatch):
    seen_text = []

    def keep(s):
        seen_text.append("\n".join(pane_text_with_history(s, [ENV_NOTE_NEEDLE])))

    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP_ONLY], probe=True,
                                        env_extra={"XWPE_AI_CONTAIN_LOOKUPS": "on", "XDG_CONFIG_HOME": ""},
                                        before=clear_names_box_and_ok, session=keep)
    assert ENV_NOTE_NEEDLE in seen_text[0], "the pane does not say the variable decides:\n" + seen_text[0]
    assert "off from the next command on" not in seen_text[0], "the pane promises off while names resolve"
    assert probe_lines(outs[0]).get("lookup") == host.answer, "names stopped although the variable says on: " + outs[0]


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


def lane(face, workspace, tmp_path, env=None, resolv_text=None, command=("/bin/cat", "/etc/resolv.conf")):
    """The face on the open network inside a stub host: (the report line, what the command wrote)."""
    folder = tmp_path / "stubface"
    folder.mkdir()
    host = stub_host(folder, helper_path())
    if resolv_text is not None:
        (folder / "stub-resolv.conf").write_text(resolv_text)
    done = face(["--workspace", str(workspace), "--net", "open", "--report", "--"] + list(command),
                env=env, wrap=lambda argv: [host.editor] + argv[1:])
    lines = done.stdout.splitlines()
    return (lines[0] if lines else done.stderr), "\n".join(lines[1:]) + "\n"


# @scenario SC-ai-contain-lookups-lane
def test_a_lane_has_no_state_folder_and_gets_the_forward_by_a_folder_of_its_own(face, workspace, tmp_path):
    line, shown = lane(face, workspace, tmp_path, resolv_text=PLANTED)
    assert " net=open " in line and " dns=" not in line, line
    assert shown == FORWARDED, "the lane reads another file than ours: " + shown


# @scenario SC-ai-contain-lookups-lane-off
def test_off_means_the_same_in_a_lane_and_the_report_says_so(face, workspace, tmp_path):
    line, shown = lane(face, workspace, tmp_path, env={"XWPE_AI_CONTAIN_LOOKUPS": " off "}, resolv_text=PLANTED)
    assert " net=open " in line and " dns=off" in line, line
    assert "planted" not in shown and "nameserver" not in shown.replace("# no name server", ""), shown


# @scenario SC-ai-contain-lookups-lane-folder
def test_a_lane_leaves_no_folder_of_its_own_behind_when_it_ends_and_when_a_signal_ends_it(face, workspace, tmp_path):
    """The folder a lane makes for its resolver file is taken away by whoever made it: with a tracked run or
    without, at the ordinary end and at the end SIGTERM brings.  Counted under the row's own TMPDIR."""
    if os.stat("/").st_uid not in (0, os.getuid()):
        pytest.skip("this host's / belongs to an unknown user (a user namespace): no $TMPDIR is taken, "
                    "the lane's folder is made in the fallback folder and cannot be counted under the row's own")
    scratch = tmp_path / "lane-tmp"
    scratch.mkdir()
    env = {"TMPDIR": str(scratch)}

    def folders():
        return [name for name in os.listdir(str(scratch)) if name.startswith("xwpe-names-")]

    done = face(["--workspace", str(workspace), "--net", "open", "--", "/bin/true"], env=env)
    assert done.returncode == 0, done.stderr
    assert folders() == [], "a lane that ended left its folder: %r" % folders()
    argv = [helper_path(), "--workspace", str(workspace), "--net", "open", "--", "/bin/sh", "-c",
            "echo started; exec cat"]
    lane_run = gui_owner.current().launch(argv, gui_owner.tool_env(extra_env=env), None, str(tmp_path),
                                          "tool", "a lane that a signal ends", stdio=gui_owner.PIPES)
    try:
        assert lane_run.proc.stdout.readline().strip() == b"started", "the lane's command did not start"
        assert folders() != [], "the lane made no folder: the row would prove nothing"
        lane_run.proc.send_signal(signal.SIGTERM)
        lane_run.proc.wait(timeout=gui_owner.scaled(LANE_END_S))
    finally:
        lane_run.end()
    assert folders() == [], "a lane ended by a signal left its folder: %r" % folders()


# @scenario SC-ai-contain-lookups-lane-folder
@pytest.mark.parametrize("place", ["the workspace", "a folder given to write"])
def test_a_command_never_reaches_the_lanes_own_folder_where_the_temporary_folder_is_shown_writable(
        face, workspace, tmp_path, place):
    """$TMPDIR may lie where the command writes (a project that keeps its temporary files inside itself).  The
    lane then makes its folder elsewhere: a command that can write there could change the file its names are
    read from, or put a link in the folder's place that the lane's end would follow."""
    given = tmp_path / "given"
    given.mkdir()
    scratch = (workspace if place == "the workspace" else given) / "lane-tmp"
    scratch.mkdir()
    look = "ls -A %s; cat /etc/resolv.conf" % scratch
    done = face(["--workspace", str(workspace), "--rw", str(given), "--net", "open", "--", "/bin/sh", "-c", look],
                env={"TMPDIR": str(scratch)})
    assert done.returncode == 0, done.stderr
    assert "xwpe-names" not in done.stdout, "the command sees the lane's own folder where it can write: " + done.stdout
    assert done.stdout == FORWARDED, "the command reads another resolver file than ours: " + done.stdout


# @scenario SC-ai-contain-lookups-lane-tmp
def test_a_lane_with_a_temporary_folder_that_cannot_be_used_still_gets_names(face, workspace, tmp_path):
    folder = tmp_path / "stubface"
    folder.mkdir()
    host = stub_host(folder, helper_path())
    done = face(["--workspace", str(workspace), "--net", "open", "--report", "--", "/bin/true"],
                env={"TMPDIR": str(tmp_path / "does-not-exist")}, wrap=lambda argv: [host.editor] + argv[1:])
    line = done.stdout.splitlines()[0] if done.stdout else done.stderr
    assert " net=open " in line and " dns=" not in line, line


# @scenario SC-ai-contain-lookups-unread
def test_a_value_that_is_no_known_word_is_off_and_said_once(tmp_path, monkeypatch):
    seen_text = []

    def keep(s):
        seen_text.append("\n".join(pane_text_with_history(s, [UNREAD_NEEDLE])))

    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP_ONLY, LOOKUP_ONLY], probe=True,
                                        config=["AIContainLookups : of"], session=keep)
    assert probe_lines(outs[0]).get("lookup") == "fail", "an unknown word was taken for on: " + outs[0]
    assert seen_text[0].count(UNREAD_NEEDLE) == 1, "the word was not said exactly once:\n" + seen_text[0]


# @scenario SC-ai-contain-lookups-old-pasta
def test_a_pasta_without_the_forward_options_gives_addresses_only_not_a_refusal(tmp_path, monkeypatch):
    """The seam old-pasta stands for a pasta that refuses --dns-host (the wrapper is found in fixed folders, so a
    stand-in on the PATH is not taken): the probe tries the forward, then the plain network."""
    env = {"XWPE_AI_CONTAIN_FORCE": "old-pasta"}
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, ["echo hello", RESOLV_FILE], env_extra=env)
    assert outs[0].strip() == "hello", "the command was not run: " + outs[0]
    assert "nameserver" not in outs[1].replace("# no name server", ""), outs[1]
    assert "agent containment dns none" in seen, seen[-400:]


def plant_names_file(workspace):
    """A file where the editor's folder for the resolver file must be: the file cannot be made."""
    state = workspace / ".local" / "state" / "xwpe"
    state.mkdir(parents=True)
    (state / "ai-names").write_text("planted\n")


# @scenario SC-ai-contain-lookups-state-planted
def test_a_resolver_file_that_cannot_be_made_gives_no_network_and_the_notice_says_why(tmp_path, monkeypatch):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, [LOOKUP_ONLY], probe=True, setup=plant_names_file)
    assert probe_lines(outs[0]).get("lookup") == "fail", "a name resolved with no resolver file: " + outs[0]
    assert "agent containment dns none" in seen, "nothing said why there is no network: " + seen[-400:]


# @scenario SC-ai-contain-lookups-uncontained
@pytest.mark.parametrize("force", [{"XWPE_AI_CONTAIN": "off"}, {"XWPE_AI_CONTAIN_FORCE": "no-pasta"}])
def test_where_the_network_is_not_the_sandboxs_own_the_pane_says_nothing_of_names(tmp_path, monkeypatch, force):
    outs, host, seen = run_on_stub_host(tmp_path, monkeypatch, ["echo hello"], env_extra=force,
                                        resolv_text="nameserver ::1\n")
    assert outs[0].strip() == "hello", outs[0]
    assert "agent containment dns none" not in seen, "the pane judged names for a network that is not pasta's: " + seen[-400:]


# @scenario SC-ai-contain-lookups-env-label
def test_the_box_says_when_the_environment_decides(tmp_path):
    with wpe_driver.WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                               env_extra={"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XDG_CONFIG_HOME": "",
                                          "XWPE_AI_CONTAIN_LOOKUPS": "off"}) as s:
        rows = open_options(s)
    assert any("Names in commands (env)" in row for row in rows), "\n".join(rows)
