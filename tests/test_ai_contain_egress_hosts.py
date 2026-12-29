"""AIEgressHosts: the hosts the user adds to what an engine may reach.

The editor's proxy knows the hosts of the Claude engines.  An engine whose
hosts it cannot know (the user's own hosted command) and a connector the user
wants for the Claude CLI (mcp-proxy.anthropic.com) reach their hosts only when
the user names them, once, in his own config file (key AIEgressHosts, field
"Only these hosts (Alt-L)" in Options > AI > Advanced).  A project folder cannot
name them.  An entry that would let more through than a host name does (a
wildcard, a port, a private address) is dropped, and the editor says why.

Each row runs the editor with a stand-in engine and a listener of the test's
own on the machine's loopback (see test_ai_contain_egress.py); the proxy's test
seam sends the one listed name to that listener, so nothing leaves the machine.
"""
import os
import socket
import sys
import tempfile
import textwrap

import gui_owner
import pytest
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_until, pane_text_with_history

import test_ai_contain_egress as base

pytestmark = [requires("enable-ai"), needs("fact:namespaces", "fact:open-network")]

LISTED = "files.example.test"
OTHER = "other.example.test"
CONNECTORS = "mcp-proxy.anthropic.com"
NO_HOSTS_LINE = "no hosts named for this engine: set AIEgressHosts"
IGNORED_LINE = "./xwperc may not set"
KEY = "AIEgressHosts"
NET_WAIT_S = 25
SEED = base.SEED


def _write_config(home, lines):
    """The user's own config file under @home."""
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


def _targets(*names):
    return ",".join("%s:443" % n for n in names)


def _trace(tmp_path):
    return base._read(tmp_path / "ui.trace")


def _ai_trace(tmp_path):
    return base._read(tmp_path / "ai.trace")


# ---------------------------------------------------------------- claude CLI --

# @scenario SC-ai-contain-p4c-listed
def test_a_host_the_user_lists_is_tunnelled_and_an_unlisted_one_is_refused(tmp_path):
    _write_config(tmp_path, ["%s : %s" % (KEY, LISTED)])
    listener = base.Listener()
    try:
        got = base._ask_once(tmp_path, "targets", listener, seam_host=LISTED,
                             XWPE_STUB_TARGETS=_targets(LISTED, OTHER))
    finally:
        listener.close()
    assert got.get("target0") == "200" and got.get("reply0") == base.REPLY, \
        "a host the user listed was not tunnelled: %s" % got
    assert got.get("target1") == "403", "a host nobody listed was not refused: %s" % got
    assert listener.accepted == 1, "the listener took %d connections" % listener.accepted
    trace = _trace(tmp_path)
    assert "egress allow host=%s port=443" % LISTED in trace
    assert "egress refuse host=%s port=443 reason=not-listed" % OTHER in trace


# @scenario SC-ai-contain-p4c-connectors
def test_the_connectors_host_is_reached_only_when_the_user_lists_it(tmp_path):
    """Without the key the connectors' host is refused (test_ai_contain_egress.py,
    the unlisted row); with it, the Claude engine reaches it."""
    _write_config(tmp_path, ["%s : %s" % (KEY, CONNECTORS)])
    listener = base.Listener()
    try:
        got = base._ask_once(tmp_path, "targets", listener, seam_host=CONNECTORS,
                             XWPE_STUB_TARGETS=_targets(CONNECTORS))
    finally:
        listener.close()
    assert got.get("target0") == "200" and got.get("reply0") == base.REPLY, \
        "the connectors' host the user listed was not tunnelled: %s" % got
    assert "egress allow host=%s port=443" % CONNECTORS in _trace(tmp_path)


# @scenario SC-ai-contain-p4c-user-only
def test_a_start_folder_xwperc_cannot_name_hosts_and_the_line_says_so(tmp_path, tmp_path_factory):
    ws = tmp_path            # the stand-in writes its notes in the workspace, the only folder it may write
    home = tmp_path_factory.mktemp("home")      # beside the workspace: a workspace that holds the home is refused
    (ws / "xwperc").write_text("[Programming]\n%s : %s\n" % (KEY, LISTED))
    listener = base.Listener()
    try:
        env = base._stub_session_env(tmp_path, "targets", listener, seam_host=LISTED,
                                     XWPE_STUB_TARGETS=_targets(LISTED), HOME=str(home))
        out = tmp_path / "stub.out"
        with WpeSession(str(ws), SEED, env_extra=env) as s:
            first = "\n".join(s.display())
            s.key(ALT.AI); s.key("a")
            s.key("look something up"); s.key("\r", delay=1.0)
            ended = wait_until(s, lambda: "done=1" in base._read(out), base.LIMIT_S,
                               what="the stand-in engine's end")
    finally:
        listener.close()
    got = base._results(tmp_path)
    assert ended, "the stand-in engine never finished"
    bottom = first.splitlines()[-1]
    assert IGNORED_LINE in bottom and KEY in bottom, \
        "no status line names the key the folder could not set:\n" + first
    assert got.get("target0") == "403", "a host named by the start folder's file was tunnelled: %s" % got
    assert listener.accepted == 0
    assert "reason=not-listed" in _trace(tmp_path)


# @scenario SC-ai-contain-p4c-invalid
def test_an_entry_that_is_not_a_host_name_is_dropped_and_the_editor_says_why(tmp_path):
    _write_config(tmp_path, ["%s : *.example.test, 10.0.0.1, bad.example.test:8443, %s" % (KEY, LISTED)])
    listener = base.Listener()
    try:
        got = base._ask_once(tmp_path, "targets", listener, seam_host=LISTED,
                             XWPE_STUB_TARGETS=_targets(LISTED, "sub.example.test"))
    finally:
        listener.close()
    assert got.get("target0") == "200", "the good entry beside the bad ones was lost: %s" % got
    assert got.get("target1") == "403", "a wildcard entry listed the hosts under it: %s" % got
    said = _ai_trace(tmp_path)
    line = next((l for l in said.splitlines() if "egress note" in l and "dropped" in l), "")
    assert line, "the editor did not say it dropped entries:\n" + said
    for entry, why in (("*.example.test", "wildcard"), ("10.0.0.1", "private address"),
                       ("bad.example.test:8443", "port")):
        assert "%s (%s)" % (entry, why) in line, "no reason for %s: %s" % (entry, line)
    assert LISTED not in line, "the good entry was reported as dropped: " + line


# ------------------------------------------------------------ hosted command --

HOST_STUB = base.STUB.replace(
    "log(stdin_bytes=len(sys.stdin.read()))     # the prompt the editor wrote must arrive",
    "log(stdin_bytes=len(sys.stdin.readline()))").replace(
    """print('{"type":"result","subtype":"success","is_error":false,"result":"engine ran"}')""",
    textwrap.dedent('''\
        import json
        for event in ({"type": "system", "subtype": "init", "session_id": "m"},
                      {"type": "assistant", "message": {"content": [{"type": "text", "text": "ran"}]}},
                      {"type": "result", "subtype": "success", "is_error": False, "result": "ran"}):
            sys.stdout.write(json.dumps(event) + "\\n")
            sys.stdout.flush()
        '''))
assert "readline()" in HOST_STUB and "json.dumps" in HOST_STUB


def _host_command_run(tmp_path, listener, hosts, targets):
    """One task for the user's hosted command (the stand-in); what it wrote, and the pane's text."""
    stub = tmp_path / "host_engine.py"
    stub.write_text(HOST_STUB)
    if hosts:
        _write_config(tmp_path, ["%s : %s" % (KEY, hosts)])
    env = base._stub_session_env(tmp_path, "targets", listener, seam_host=LISTED,
                                 XWPE_STUB_TARGETS=targets,
                                 XWPE_AI_AGENT_ENGINE="claude-code",
                                 XWPE_AI_HOST_CMD="%s %s" % (sys.executable, stub))
    for name in ("XWPE_AI_BACKEND", "XWPE_AI_MODEL"):
        env.pop(name, None)
    out = tmp_path / "stub.out"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: "done=1" in base._read(out), NET_WAIT_S,
                           what="the hosted command's end")
        s._drain(0.5)
        pane = "\n".join(pane_text_with_history(s, [NO_HOSTS_LINE]))   # the line scrolled up as the turn went on
    assert ended, "the hosted command never finished:\n%s\n%s" % (base._read(out), _ai_trace(tmp_path))
    return base._results(tmp_path), pane


# @scenario SC-ai-contain-p4c-command-own
@requires("enable-ai-agent-host")
def test_a_hosted_command_with_no_list_has_the_users_own_network(tmp_path):
    """As in his terminal: no proxy of the editor's, and a server on this machine (a local model) answers."""
    listener = base.Listener()
    try:
        got, pane = _host_command_run(tmp_path, listener, "", _targets(LISTED))
    finally:
        listener.close()
    assert got.get("no_proxy") == "1", "the editor put a proxy before the user's own command: %s" % got
    assert got.get("direct_listener") != "fail" and listener.accepted == 1, \
        "the hosted command did not reach the server on this machine: %s" % got
    assert NO_HOSTS_LINE not in pane, pane


ABSTRACT_ENGINE = textwrap.dedent('''\
    import json, os, socket, sys
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        s.connect("\\0" + sys.argv[1])
        said = "REACHED"
    except OSError as e:
        said = "refused %d" % e.errno
    open(os.path.join(os.getcwd(), "abstract.txt"), "w").write(said + "\\n")
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "tried"})
''')


# @scenario SC-ai-contain-p4c-command-abstract
@requires("enable-ai-agent-host")
@needs("fact:landlock-6")
def test_the_users_own_network_does_not_open_the_desktops_abstract_sockets(tmp_path):
    """X11 and some buses listen on a name no folder hides.  A program that reached one could type into the
    user's windows, so it is refused though the network is his own."""
    name = "xwpe-test-abstract-%d" % os.getpid()
    work, home = tmp_path / "work", tmp_path / "home"
    work.mkdir()
    home.mkdir()
    script = work / "engine.py"
    script.write_text(ABSTRACT_ENGINE)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(home),
           "XWPE_AI_HOST_CMD": "%s %s %s" % (sys.executable, script, name)}
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as desk:
        desk.bind("\0" + name)
        desk.listen(1)
        with WpeSession(str(work), SEED, env_extra=env) as s:
            s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
            s.key("try it\r", delay=1.0)
            assert wait_until(s, lambda: (work / "abstract.txt").exists(), NET_WAIT_S,
                              what="the engine's answer"), "\n".join(s.display())
    said = (work / "abstract.txt").read_text()
    assert said.startswith("refused"), "the hosted command reached a socket of the desktop: " + said


# @scenario SC-ai-contain-p4c-command-empty
@requires("enable-ai-agent-host")
def test_a_list_with_no_host_in_it_closes_the_network_and_the_pane_says_so(tmp_path):
    """The user meant to narrow it: a list whose words are all dropped is no reason to open everything."""
    listener = base.Listener()
    try:
        got, pane = _host_command_run(tmp_path, listener, "*.example.test", _targets(LISTED))
    finally:
        listener.close()
    assert got.get("no_proxy") != "1", "the hosted command was given no proxy to go through: %s" % got
    assert got.get("target0") == "403", "a host nobody listed was tunnelled for the command: %s" % got
    assert got.get("direct_listener") == "fail", "the hosted command reached the machine's loopback: %s" % got
    assert listener.accepted == 0
    assert "egress refuse host=%s port=443 reason=not-listed" % LISTED in _trace(tmp_path)
    assert NO_HOSTS_LINE in _ai_trace(tmp_path), "the editor did not say no hosts were named:\n" + _ai_trace(tmp_path)
    assert NO_HOSTS_LINE in pane, "the pane never said no hosts were named:\n" + pane


# @scenario SC-ai-contain-p4c-command-listed
@requires("enable-ai-agent-host")
def test_a_hosted_command_reaches_the_hosts_the_user_named_and_no_other(tmp_path):
    listener = base.Listener()
    try:
        got, _ = _host_command_run(tmp_path, listener, LISTED, _targets(LISTED, "api.anthropic.com"))
    finally:
        listener.close()
    assert got.get("target0") == "200" and got.get("reply0") == base.REPLY, \
        "a host the user named was not tunnelled for the command: %s" % got
    assert got.get("target1") == "403", \
        "the Claude engines' own host was open to the user's command: %s" % got
    assert got.get("direct_listener") == "fail", got
    assert NO_HOSTS_LINE not in _ai_trace(tmp_path)


# ------------------------------------------------------------------- Options --

TMP_ENGINE = textwrap.dedent('''\
    import json, sys
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    open("written-by-engine", "w").write("ok")
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "REPLYFROMTMP"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "REPLYFROMTMP"})
''')
TMP_REPLY = "REPLYFROMTMP"


# @scenario SC-ai-contain-p4c-command-in-tmp
@requires("enable-ai-agent-host")
def test_a_hosted_command_and_workspace_under_tmp_get_a_reply():
    """The hosted command's view has an empty /tmp of its own, but the command the user configured and
    the workspace stay where they are, whatever folder they live in."""
    with tempfile.TemporaryDirectory(dir="/tmp") as ws, tempfile.TemporaryDirectory(dir="/tmp") as engine, \
            tempfile.TemporaryDirectory(dir="/tmp") as home:      # beside the workspace, not inside it
        script = os.path.join(engine, "engine.py")
        with open(script, "w") as fh:
            fh.write(TMP_ENGINE)
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
               "XWPE_AI_HOST_CMD": "%s %s" % (sys.executable, script),
               "XWPE_AI_TRACE": os.path.join(ws, "ai.trace"), "HOME": home}
        with WpeSession(ws, SEED, env_extra=env) as s:
            s._drain(0.5)
            s.key(ALT.AI); s.key("g"); s._drain(0.5)
            s.key("say something"); s.key("\r", delay=1.0)
            written = wait_until(s, lambda: os.path.exists(os.path.join(ws, "written-by-engine")),
                                 NET_WAIT_S, what="the engine's file in the workspace")
            s._drain(0.5)
            pane = "\n".join(pane_text_with_history(s, [TMP_REPLY]))
    assert written, "the engine never ran: its script or the workspace under /tmp was hidden from it"
    assert TMP_REPLY in pane, "the reply never reached the pane:\n" + pane


LIST_ENGINE = textwrap.dedent('''\
    import json, os, sys
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    with open(os.path.join(os.getcwd(), "listing.txt"), "w") as out:
        for d in sys.argv[1:]:
            try:
                for name in sorted(os.listdir(d)):
                    out.write("%s\\t%s\\n" % (d, name))
            except OSError as e:
                out.write("%s\\tERR\\n" % d)
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "listed"})
''')


PROBE_ENGINE = textwrap.dedent('''\
    import json, os, sys
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()
    home = os.getcwd()          # the workspace: the one folder the command may write (its home is empty)
    with open(os.path.join(home, "probe.txt"), "w") as out:
        for path in open(os.path.join(home, "targets.txt")).read().split():
            out.write("%s\\t%s\\n" % (path, "present" if os.path.exists(path) else "absent"))
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "probed"})
''')


def _what_the_engine_sees(tmp_path, command_paths, targets, env_more=None):
    """Run a hosted command whose line names @command_paths; it reports, for each of @targets,
    whether the path exists in its view.  Returns {path: "present" | "absent"}."""
    home = tmp_path / "home"
    ws = tmp_path / "ws"
    ws.mkdir()
    home.mkdir()
    (ws / "targets.txt").write_text("\n".join(targets) + "\n")
    engine = ws / "probe_engine.py"      # in the workspace: a script's folder that holds the home is refused
    engine.write_text(PROBE_ENGINE)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(home),
           "XWPE_AI_HOST_CMD": "%s %s %s" % (sys.executable, engine, " ".join(command_paths))}
    env.update(env_more or {})
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("probe"); s.key("\r", delay=1.0)
        done = wait_until(s, lambda: (ws / "probe.txt").exists(), NET_WAIT_S, what="the engine's probe")
        s._drain(0.5)
    assert done, "the engine never ran"
    return dict(line.split("\t") for line in (ws / "probe.txt").read_text().splitlines())


def _a_socket_in(folder):
    """A listening AF_UNIX socket named `s` in @folder; the socket, which keeps it open."""
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.bind(os.path.join(folder, "s"))
    sock.listen(1)
    return sock


# @scenario SC-ai-contain-p4c-below-only
@requires("enable-ai-agent-host")
def test_a_file_directly_in_tmp_or_var_tmp_does_not_show_the_whole_folder(tmp_path):
    """A command that names a file directly in /tmp or /var/tmp must not make that folder visible:
    only a folder strictly below them is shown again.  A socket a sibling folder holds stays absent."""
    socks = []
    try:
        with tempfile.TemporaryDirectory(dir="/var/tmp") as var_sibling, \
                tempfile.TemporaryDirectory(dir="/tmp") as tmp_sibling, \
                tempfile.NamedTemporaryFile(dir="/var/tmp") as var_file, \
                tempfile.NamedTemporaryFile(dir="/tmp") as tmp_file:
            socks = [_a_socket_in(var_sibling), _a_socket_in(tmp_sibling)]
            targets = [os.path.join(var_sibling, "s"), os.path.join(tmp_sibling, "s")]
            seen = _what_the_engine_sees(tmp_path, [var_file.name, tmp_file.name], targets)
    finally:
        for sock in socks:
            sock.close()
    for path in targets:
        assert seen.get(path) == "absent", "%s was visible: naming a file in its parent showed the whole folder: %s" % (path, seen)


# @scenario SC-ai-contain-p4c-runtime-parent
@requires("enable-ai-agent-host")
def test_a_command_that_names_the_parent_of_the_runtime_folder_does_not_see_beside_it(tmp_path):
    """The folder that holds XDG_RUNTIME_DIR is never shown, so nothing beside the runtime folder
    shows either."""
    runtime = gui_owner.current().make_runtime_dir()
    parent = os.path.dirname(runtime)
    marker = os.path.join(parent, "beside-the-runtime-folder")
    open(marker, "w").close()
    try:
        seen = _what_the_engine_sees(tmp_path, [parent], [marker], {"XDG_RUNTIME_DIR": runtime})
    finally:
        os.unlink(marker)
    assert seen.get(marker) == "absent", "a file beside the runtime folder was visible: %s" % seen


def _names_the_engine_lists(tmp_path, command_words, env_more):
    """Run the hosted command that lists the folders of @command_words; the entry names it saw."""
    home = tmp_path / "home"
    ws = tmp_path / "ws"
    ws.mkdir()
    home.mkdir()
    engine = ws / "list_engine.py"       # in the workspace: a script's folder that holds the home is refused
    engine.write_text(LIST_ENGINE)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "HOME": str(home),
           "XWPE_AI_HOST_CMD": "%s %s %s" % (sys.executable, engine, " ".join(command_words))}
    env.update(env_more)
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("list it"); s.key("\r", delay=1.0)
        done = wait_until(s, lambda: (ws / "listing.txt").exists(), NET_WAIT_S, what="the engine's listing")
        s._drain(0.5)
    assert done, "the engine never ran"
    return {line.split("\t")[1] for line in (ws / "listing.txt").read_text().splitlines()}


# @scenario SC-ai-contain-p4c-runtime-hidden
@requires("enable-ai-agent-host")
def test_a_command_that_names_the_runtime_folder_set_in_the_environment_does_not_see_it(tmp_path):
    """XDG_RUNTIME_DIR names the user's runtime folder (the session bus, the user's systemd): the view
    hides it wherever it is, and a command line that names it or a file in it brings nothing back.  (A row
    can only name a runtime folder the suite's owner made, so this one is under the owner's tree.)"""
    runtime = gui_owner.current().make_runtime_dir()
    real_names = {"bus", "systemd-private"}
    for name in real_names:
        open(os.path.join(runtime, name), "w").close()
    seen = _names_the_engine_lists(tmp_path, [runtime, runtime + "/bus"], {"XDG_RUNTIME_DIR": runtime})
    assert not (seen & real_names), "the runtime folder's entries were visible: %s" % sorted(seen & real_names)


# @scenario SC-ai-contain-p4c-runtime-default
@requires("enable-ai-agent-host")
def test_a_command_that_names_run_user_does_not_see_the_runtime_folder_when_the_environment_has_none(tmp_path):
    """A session with no XDG_RUNTIME_DIR (a login over ssh, a service) still has /run/user/<uid>.  A
    hosted command that names it, or /run/user which holds it, does not make it visible."""
    runtime = "/run/user/%d" % os.getuid()
    if not os.path.isdir(runtime) or not os.listdir(runtime):
        pytest.skip("this host has no runtime folder with entries")
    seen = _names_the_engine_lists(tmp_path, [runtime, "/run/user"], {})
    leaked = seen & set(os.listdir(runtime))
    assert not leaked, "the runtime folder's entries were visible to the hosted command: %s" % sorted(leaked)


ADVANCED_KEY = "\033a"
FIELD_KEY = "\033l"
TYPED = "typed.example.test"


def _open_advanced(s):
    s.key("\033o", delay=0.5); s.key("i", delay=0.7)     # Options > AI
    s.key(ADVANCED_KEY, delay=0.7)
    assert "Advanced AI settings" in "\n".join(s.display()), \
        "the Advanced dialog did not open:\n" + "\n".join(s.display())


def _type_hosts_and_confirm(s, text):
    s.key(FIELD_KEY, delay=0.4)
    for ch in text:
        s.key(ch, delay=0.03)
    s.key("\033o", delay=0.7)                            # Ok (advanced): kept for the main dialog
    s.key("\033o", delay=0.7)                            # Ok (main) -> apply + save; Esc takes it back


def _env_for_options(home):
    return {"XWPE_AI_ENABLE": "1", "HOME": str(home)}


# @scenario SC-ai-contain-p4c-field
def test_the_allowed_hosts_field_shows_the_key_and_saves_what_is_typed(tmp_path):
    cfg = tmp_path / ".config" / "xwpe"
    _write_config(tmp_path, ["AIBackend : 4", "%s : %s" % (KEY, LISTED)])
    with WpeSession(str(tmp_path), SEED, env_extra=_env_for_options(tmp_path), filename="t.c") as s:
        _open_advanced(s)
        shown = "\n".join(s.display())
        assert "Only these hosts (Alt-L)" in shown and LISTED in shown, \
            "the field is not on the dialog with the listed host:\n" + shown
        _type_hosts_and_confirm(s, TYPED)       # the first key replaces what the field held
    text = (cfg / "xwperc").read_text()
    assert "%s : %s\n" % (KEY, TYPED) in text, "the typed hosts were not saved:\n" + text


# @scenario SC-ai-contain-p4c-save-user-only
def test_a_save_from_a_start_folder_puts_the_hosts_in_the_users_file(tmp_path):
    ws = tmp_path / "ws"
    home = tmp_path / "home"
    ws.mkdir()
    home.mkdir()
    (ws / "xwperc").write_text("[General]\nTab : 3\n")
    _write_config(home, ["AIBackend : 4"])
    with WpeSession(str(ws), SEED, env_extra=_env_for_options(home), filename="t.c") as s:
        _open_advanced(s)
        _type_hosts_and_confirm(s, TYPED)
    folder = (ws / "xwperc").read_text()
    own = (home / ".config" / "xwpe" / "xwperc").read_text()
    assert KEY not in folder, "the hosts were written into the project's file:\n" + folder
    assert "%s : %s" % (KEY, TYPED) in own, "the hosts did not reach the user's file:\n" + own
