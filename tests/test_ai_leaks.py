"""A long session with the assistant costs no memory.

The rows run under the sanitizer build with leak detection on, by the recipe
of test_dialog_leaks.py: WPE_BIN=$PWD/wpe-asan.  Under a plain build they
skip by name.  The model is the mock backend or a stand-in on 127.0.0.1.

A row ends the editor with Alt-X and reads the sanitizer's report: nothing may
be in it, and the editor must have ended with code 0 or left a report.  The
checker says nothing when it finds nothing, so an editor that ended by
_exit(0), skipping the check, would pass.  A thing the editor keeps and frees only at its end is no leak there,
so the last row asks while the editor runs, after 10 and after 60 turns, for
every block that is live, and compares them by the place that allocated them.
"""
import os
import re
import subprocess

import pytest

import gui_owner
import host_git
from build_config import requires
from test_ai_changeset import COMMIT_ENDS
from test_ai_model_autopick import _FakeOllama
from test_ai_review_kept import ESC, Ws
from test_dialog_leaks import (SANITIZER_BUILD, SEED, _allocator_of, _leak_blocks,
                               _leak_env, _sanitizer_report)
from wpe_driver import (ALT, WpeSession, wait_box_keys, wait_question_readable,
                        wait_screen, wait_trace, wait_until)

pytestmark = [
    requires("enable-ai"),
    pytest.mark.skipif(not SANITIZER_BUILD,
                       reason="needs the sanitizer build: WPE_BIN must name wpe-asan"),
    pytest.mark.wpe_row_budget(600),
]

ALT_X = "\033x"
ALT_M = "\033m"
CHAT_TURNS = 10
PANE_ROUNDS = 10
MODEL_ROUNDS = 5
QUIT_S = 120
COMPILE_S = 60
RUN_S = 60
REPLY = "An answer of two lines.\nThe second line."
CHAT_DONE = "chat done"
WRITE = "TOOL write_file %s\n%s\n@@END"
MODELS = ["llama3:70b", "qwen2.5-coder:7b", "gemma:2b"]


def _chat_env(tmp_path, **more):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": REPLY,
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XDG_STATE_HOME": str(tmp_path / "state"), "HOME": str(tmp_path / "home")}
    env.update(_leak_env(tmp_path))
    env.update(more)
    return env


def _quit(s):
    """Alt-X, and wait until the editor is gone: the leak check runs at its end.

    An end by another code with no report is an end that ran no check."""
    s.key(ALT_X, delay=0.8)
    code = s.ended_within(QUIT_S)
    assert code == 0 or _sanitizer_report(s.workdir), \
        "the editor ended with %s and no report: the leak check did not run" % code


def _assert_no_report(tmp_path):
    report = _sanitizer_report(tmp_path)
    owners = sorted({_allocator_of(b) or "?" for b in _leak_blocks(report)})
    assert not report, "leaked by %s:\n%s" % (", ".join(owners), report)


def _chat(s, trace, turn):
    """Send chat turn number @turn (from 1) from the armed pane; wait for its end."""
    s.key("question %03d" % turn, delay=0.1)
    s.key("\r", delay=0.1)
    assert wait_trace(s, trace, CHAT_DONE, RUN_S, count=turn), "turn %d never ended" % turn


def _open_chat(s):
    s.key(ALT.AI, delay=0.3)
    s.key("a", delay=0.8)


# @scenario SC-ai-runtime-75
def test_ten_chat_turns_leak_nothing(tmp_path):
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=_chat_env(tmp_path)) as s:
        _open_chat(s)
        for turn in range(1, CHAT_TURNS + 1):
            _chat(s, trace, turn)
        s.key(ESC, delay=0.5)
        _quit(s)
    _assert_no_report(tmp_path)


# @scenario SC-ai-runtime-76
def test_the_pane_closed_and_opened_ten_times_leaks_nothing(tmp_path):
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=_chat_env(tmp_path)) as s:
        for turn in range(1, PANE_ROUNDS + 1):
            _open_chat(s)
            _chat(s, trace, turn)
            s.key("\x17", delay=0.8)
            assert wait_until(s, lambda: not any("question %03d" % turn in r for r in s.display()),
                              RUN_S, what="the pane to close"), "\n".join(s.display())
        _quit(s)
    _assert_no_report(tmp_path)


def _say_yes_or_no(s, ws, number, key):
    wait_box_keys(s, ws.ai, gui_owner.box_settled("diff-box"), RUN_S, count=number)
    s.key(key, delay=0.8)


def _run_with_three_edits(tmp_path, **more):
    files = ["a.txt", "b.txt", "c.txt"]
    turns = [WRITE % (name, "the run's " + name) for name in files]
    if more.get("XWPE_AI_POLICY") != "ask":
        turns.append("TOOL run_command cat a.txt")    # one command in the sandbox
    reply = "@@TURN@@".join(turns + ["DONE ok"])
    ws = Ws(tmp_path, builtin=reply, **_leak_env(tmp_path), **more)
    for name in files:
        (ws.dir / name).write_text("his %s\n" % name)
    ws.commit(*files)
    return ws


def _open_review(s, ws, count=1):
    """The review that came by itself takes no plain key: he opens it."""
    wait_box_keys(s, ws.ai, gui_owner.REVIEW_SETTLED, RUN_S, count=count, he_opens_it=True)


def _reviewed(s, ws):
    ws.ask()
    ws.owed()
    ws.open_it()
    _open_review(s, ws)


def _last_committed(ws):
    """The files of the workspace's last commit."""
    return sorted(host_git.run(
        [*host_git.IDENTITY, "show", "--name-only", "--format=", "HEAD"],
        cwd=ws.dir, check=True, stdout=subprocess.PIPE, text=True).stdout.split())


def _reverted(s, ws, number):
    ws.answer("r")
    assert wait_until(s, lambda: ws.trace().count("changeset revert all failed=") >= number,
                      RUN_S, what="the revert"), ws.trace()[-1500:]
    s._drain(0.5)


# @scenario SC-ai-runtime-77
def test_edits_accepted_and_refused_at_their_boxes_leak_nothing(tmp_path):
    """Three writes under the ask dial: yes, no, yes."""
    ws = _run_with_three_edits(tmp_path, XWPE_AI_POLICY="ask")
    with ws.start() as s:
        ws.ask()
        for number, key in enumerate("yny", 1):
            _say_yes_or_no(s, ws, number, key)
        assert wait_trace(s, ws.ai, "agent end", RUN_S), ws.trace()[-1500:]
        assert (ws.dir / "b.txt").read_text() == "his b.txt\n", ws.trace()[-1500:]
        _quit(s)
    _assert_no_report(tmp_path)


# @scenario SC-ai-runtime-78
def test_a_revert_brought_back_and_reverted_again_leaks_nothing(tmp_path):
    """r at the review, the way back through the review's key, and r there."""
    ws = _run_with_three_edits(tmp_path)
    with ws.start() as s:
        _reviewed(s, ws)
        _reverted(s, ws, 1)
        assert (ws.dir / "a.txt").read_text() == "his a.txt\n", ws.trace()[-1500:]
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        _reverted(s, ws, 2)
        assert (ws.dir / "a.txt").read_text() == "the run's a.txt\n", ws.trace()[-1500:]
        _quit(s)
    _assert_no_report(tmp_path)


# @scenario SC-ai-runtime-79
def test_a_review_answered_file_by_file_and_brought_back_leaks_nothing(tmp_path):
    """f keeps the first file, reverts the second and keeps the third; then the
    way back."""
    ws = _run_with_three_edits(tmp_path)
    with ws.start() as s:
        _reviewed(s, ws)
        asked = ws.trace().count(gui_owner.QUESTION_SETTLED)
        ws.answer("f")
        for number, key in enumerate("yny", 1):     # each file's question, once it reads keys
            assert wait_trace(s, ws.ai, gui_owner.QUESTION_SETTLED, RUN_S,
                              count=asked + number), ws.trace()[-1500:]
            wait_question_readable(s, ws.ai, RUN_S)
            ws.answer(key)
        assert wait_trace(s, ws.ai, "changeset file-by-file", RUN_S), ws.trace()[-1500:]
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        _reverted(s, ws, 1)
        _quit(s)
    _assert_no_report(tmp_path)


# @scenario SC-ai-runtime-80
def test_a_commit_from_the_review_leaks_nothing(tmp_path):
    ws = _run_with_three_edits(tmp_path, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t",
                               GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t")
    with ws.start() as s:
        _reviewed(s, ws)
        ws.answer("c")
        s.key("\r", delay=1.0)
        assert wait_trace(s, ws.ai, COMMIT_ENDS, RUN_S), ws.trace()[-1500:]
        assert _last_committed(ws) == ["a.txt", "b.txt", "c.txt"], ws.trace()[-1500:]
        _quit(s)
    _assert_no_report(tmp_path)


# @scenario SC-ai-runtime-81
@requires("enable-ai-agent-host")
def test_a_hosted_run_and_its_review_leak_nothing(tmp_path):
    ws = Ws(tmp_path, **_leak_env(tmp_path))
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host result", RUN_S), ws.trace()[-1500:]
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.8)
        s.key(ESC, delay=1.0)
        ws.owed()
        ws.open_it()
        _open_review(s, ws)
        ws.answer("a")
        assert wait_trace(s, ws.ai, "changeset keep all", RUN_S), ws.trace()[-1500:]
        _quit(s)
    _assert_no_report(tmp_path)


# @scenario SC-ai-runtime-82
def test_the_model_list_opened_and_left_with_esc_leaks_nothing(tmp_path):
    """Alt-A s, Alt-M lists the server's models, Esc leaves the list and Esc the
    dialog."""
    server = _FakeOllama(MODELS)
    server.start()
    try:
        env = _chat_env(tmp_path, XWPE_AI_BACKEND="ollama", XWPE_AI_ENDPOINT=server.url)
        with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
            for _ in range(MODEL_ROUNDS):
                s.key(ALT.AI, delay=0.3)
                s.key("s", delay=0.8)
                s.key(ALT_M, delay=0.5)
                assert wait_screen(s, "gemma:2b", RUN_S), "\n".join(s.display())
                s.key(ESC, delay=0.8)
                s.key(ESC, delay=0.8)
            _quit(s)
    finally:
        server.stop()
    _assert_no_report(tmp_path)


# A library put in front of the sanitizer build for one row: a thread that
# runs the leak check whenever a byte comes through a fifo, and says so with a
# file.  The programs the editor starts do not get it.
HEAP_ASK_C = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char fifo[4000];

static void *serve(void *unused)
{
 int (*check)(void) = (int (*)(void))dlsym(RTLD_DEFAULT, "__lsan_do_recoverable_leak_check");
 int asked = 0;

 (void)unused;
 for (;;) {
  int fd = open(fifo, O_RDONLY | O_CLOEXEC);
  char byte;

  if (fd < 0 || check == NULL)
   return NULL;
  while (read(fd, &byte, 1) == 1) {
   char done[4100];

   check();
   snprintf(done, sizeof done, "%s.%d", fifo, ++asked);
   close(open(done, O_WRONLY | O_CREAT, 0600));
  }
  close(fd);
 }
}

__attribute__((constructor)) static void start(void)
{
 const char *path = getenv("XWPE_HEAP_ASK");
 sigset_t all, before;
 pthread_t thread;

 if (path == NULL || strlen(path) >= sizeof fifo)
  return;
 strcpy(fifo, path);
 unsetenv("XWPE_HEAP_ASK");
 unsetenv("LD_PRELOAD");
 sigfillset(&all);
 pthread_sigmask(SIG_SETMASK, &all, &before);
 pthread_create(&thread, NULL, serve, NULL);
 pthread_sigmask(SIG_SETMASK, &before, NULL);
}
"""
# Nothing counts as a root, so every live block is in the report.
NO_ROOTS = "use_globals=0:use_stacks=0:use_registers=0:use_tls=0:use_root_regions=0"
LEAK_HEAD = re.compile(r"leak of (\d+) byte\(s\) in (\d+) object\(s\)")
# Frames of the editor that tell one allocating place from another.
SITE_DEPTH = 4
FEW_TURNS = 10
MANY_TURNS = 60
# What one place may grow by in a turn and still be noise.
NOISE_BYTES_A_TURN = 8
# What a session keeps on purpose until its end, by the function that keeps it:
# the text of the pane and its line table, which he scrolls back through, the
# conversation, which is sent to the model and saved, and what he typed, which
# later writes are checked against.
KEPT_ON_PURPOSE = ("e_buffer_set_line_ended", "buffer_splice_take",
                   "wpe_rec_join", "conv_take_mine", "wpe_ai_taint_typed_take")


def _live_by_place(report):
    """{the editor's innermost frames: live bytes} of one leak report."""
    sizes = [int(m.group(1)) for m in LEAK_HEAD.finditer(report)]
    places = {}
    for size, frames in zip(sizes, _leak_blocks(report)):
        place = tuple([f for f in frames if f][:SITE_DEPTH])
        places[place] = places.get(place, 0) + size
    return places


def _ask_heap(s, tmp_path, number, seen):
    """The live blocks now; @seen is how much of the sanitizer text was read."""
    fifo = str(tmp_path / "ask")
    with open(fifo, "w") as fh:
        fh.write("?")
    assert wait_until(s, lambda: os.path.exists("%s.%d" % (fifo, number)), QUIT_S,
                      what="the heap's answer")
    text = _sanitizer_report(tmp_path)
    return _live_by_place(text[seen:]), len(text)


# @scenario SC-ai-runtime-83
def test_what_a_session_holds_does_not_grow_with_every_turn(tmp_path):
    source, library = tmp_path / "heap_ask.c", tmp_path / "heap_ask.so"
    source.write_text(HEAP_ASK_C)
    gui_owner.run_tool(["cc", "-shared", "-fPIC", "-o", str(library), str(source),
                        "-lpthread", "-ldl"], COMPILE_S, check=True)
    os.mkfifo(tmp_path / "ask")
    env = _chat_env(tmp_path, LD_PRELOAD=str(library), XWPE_HEAP_ASK=str(tmp_path / "ask"),
                    LSAN_OPTIONS=NO_ROOTS + ":exitcode=0")
    env["ASAN_OPTIONS"] += ":verify_asan_link_order=0"
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_chat(s)
        for turn in range(1, FEW_TURNS + 1):
            _chat(s, trace, turn)
        few, seen = _ask_heap(s, tmp_path, 1, 0)
        for turn in range(FEW_TURNS + 1, MANY_TURNS + 1):
            _chat(s, trace, turn)
        many, seen = _ask_heap(s, tmp_path, 2, seen)
        _quit(s)
        # with no roots the check at the end lists the whole heap too: asked
        # for, so it is no fault, and it goes before the session judges reports
        for name in tmp_path.glob("asan*"):
            name.unlink()
    assert few and many, "the heap was never listed"
    grown = sorted(((many[p] - few.get(p, 0), p) for p in many), reverse=True)
    for bytes_, place in grown[:25]:
        print(bytes_, " < ".join(place))
    print("total", sum(many.values()) - sum(few.values()))
    over = [(b, p) for b, p in grown
            if b > NOISE_BYTES_A_TURN * (MANY_TURNS - FEW_TURNS)
            and not set(p) & set(KEPT_ON_PURPOSE)]
    assert not over, "grows with every turn:\n" + "\n".join(
        "%d %s" % (b, " < ".join(p)) for b, p in over)
