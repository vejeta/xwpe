"""Honest work goes on and a run that goes round is stopped, in every kind of run.

The agent's run, a plan's study and a hosted engine's turn share one detector.
A hosted turn is never interrupted for repeating itself: the engine has rules
of its own (it reads a file again after it shortened its context, it runs
helpers side by side), so the pane says once that it asked the same thing four
times and Esc is the user's.  What counts as the same call is the engine's
whole input and the sub-agent that asked, never the one field the pane shows,
and a read of a file is the same call only while the file is as it was.  A
search or a listing has no state the editor can read cheaply, so it runs again
and is judged by what it prints.
"""
import json
import os
import textwrap

import pytest
from build_config import requires
import gui_owner
from wpe_driver import WpeSession, ALT, wait_screen, wait_trace

pytestmark = requires("enable-ai")
needs_host = requires("enable-ai-agent-host")

POLL_S = 40
SEED = "int a = 1;\n"
SAID = "[agent] asked the same thing 4 times; Esc stops it"

# A stand-in engine: it plays the steps of steps.json (calls, results, writes
# to files, a request to ask, a pause) and records what the editor sent it.
ENGINE = textwrap.dedent('''\
    import sys, json
    steps = json.load(open("steps.json"))
    log = open("engine.log", "a")
    def note(s):
        log.write(s + "\\n"); log.flush()
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def wait(kind):
        # Block until the editor sent a line of this kind: the editor handles
        # the lines in order, so what it answered is what it has read so far.
        while True:
            line = sys.stdin.readline()
            if not line: sys.exit(0)
            note("IN " + line.strip())
            if kind in line: return
    wait('"user"')
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    def turn():
        for st in steps:
            if st["do"] == "emit":
                emit(st["o"])
            elif st["do"] == "batch":
                sys.stdout.write("".join(json.dumps(o) + "\\n" for o in st["o"])); sys.stdout.flush()
            elif st["do"] == "write":
                open(st["path"], "w").write(st["text"])
            elif st["do"] == "sync":
                emit({"type": "control_request", "request_id": "s", "request": {
                    "subtype": "can_use_tool", "tool_name": "Read", "input": {"file_path": st["path"]}}})
                wait('"control_response"')
            elif st["do"] == "answer":
                wait('"control_response"')
    while True:
        turn()
        note("TURN finished")
        emit({"type": "result", "subtype": "success", "is_error": False, "result": "finished"})
        wait('"user"')
''')


def use(n, name, inp, parent=None):
    return {"type": "assistant", "parent_tool_use_id": parent, "message": {"content": [
        {"type": "tool_use", "id": "t%d" % n, "name": name, "input": inp}]}}


def res(n):
    return {"type": "user", "message": {"content": [
        {"type": "tool_result", "tool_use_id": "t%d" % n, "is_error": False, "content": "ok"}]}}


def calls(*items):
    """Steps that make each call of @items, (tool, input[, parent]), and answer it."""
    out = []
    for n, it in enumerate(items):
        if isinstance(it, dict):
            out.append(it)
            continue
        out.append({"do": "emit", "o": use(n, it[0], it[1], it[2] if len(it) > 2 else None)})
        out.append({"do": "emit", "o": res(n)})
    return out


def host(tmp_path, steps, policy="auto", act=None, tmo=20):
    """One hosted turn; returns (trace, screen, engine log)."""
    (tmp_path / "steps.json").write_text(json.dumps(steps))
    (tmp_path / "engine.py").write_text(ENGINE)
    trace = tmp_path / "h.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": policy,
           "XWPE_AI_HOST_CMD": "python3 %s" % (tmp_path / "engine.py"), "XWPE_AI_TRACE": str(trace)}
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("work"); s.key("\r", delay=0.8)
        if act:
            act(s, trace)
        assert wait_trace(s, trace, "host result", tmo, 1), gui_owner.trace_text(trace)
        s._drain(0.3)
        words = "\n".join(s.display())
    return gui_owner.trace_text(trace), words, (tmp_path / "engine.log").read_text()


def honest(tmp_path, steps):
    """The turn goes on to its end and the pane does not say it goes round."""
    trace, words, log = host(tmp_path, steps)
    assert "host loop said" not in trace, trace
    assert "host interrupt" not in trace, trace
    assert "TURN finished" in log, log


@needs_host
def test_h1_parts_of_a_long_file(tmp_path):
    honest(tmp_path, calls(*[("Read", {"file_path": "t.c", "offset": i * 2000 + 1, "limit": 2000})
                             for i in range(5)]))


@needs_host
def test_h2_the_same_words_in_other_folders(tmp_path):
    honest(tmp_path, calls(*[("Grep", {"pattern": "foo", "path": p}) for p in ("src", "lib", "tests", "docs")]))


@needs_host
def test_h3_a_file_that_changes_between_reads(tmp_path):
    steps = []
    for i in range(5):
        steps += [{"do": "write", "path": "log.txt", "text": "line %d\n" % i}] + calls(("Read", {"file_path": "log.txt"}))
        steps.append({"do": "sync", "path": "log.txt"})     # the editor has the read before the next write
    honest(tmp_path, steps)


@needs_host
def test_h4_four_helpers_read_one_file(tmp_path):
    honest(tmp_path, calls(*[("Read", {"file_path": "t.c"}, "task%d" % i) for i in range(5)]))


@needs_host
def test_h6_polling_a_background_job(tmp_path):
    honest(tmp_path, calls(*[("BashOutput", {"bash_id": "1"}) for _ in range(6)]))


@needs_host
def test_h7_a_read_after_the_engine_wrote(tmp_path):
    items = []
    for _ in range(5):
        items += [("Read", {"file_path": "t.c"}), ("Read", {"file_path": "u.c"}),
                  ("Edit", {"file_path": "t.c", "old_string": "a", "new_string": "b"})]
    honest(tmp_path, calls(*items))


@needs_host
def test_h8_one_page_other_questions(tmp_path):
    honest(tmp_path, calls(*[("WebFetch", {"url": "http://x.invalid/", "prompt": "q%d" % i}) for i in range(5)]))


@needs_host
def test_h9_a_command_again_and_again(tmp_path):
    honest(tmp_path, calls(*[("Bash", {"command": "make check"}) for _ in range(6)]))


@needs_host
def test_h14_four_files_under_a_long_folder(tmp_path):
    deep = "/" + "/".join(["d" * 60] * 5)
    honest(tmp_path, calls(*[("Read", {"file_path": deep + "/f%d.c" % i}) for i in range(5)]))


@needs_host
def test_h15_reads_around_commands(tmp_path):
    items = []
    for _ in range(5):
        items += [("Read", {"file_path": "t.c"}), ("Read", {"file_path": "u.c"}), ("Bash", {"command": "make"})]
    honest(tmp_path, calls(*items))


@needs_host
def test_h10_the_same_read_again_is_said_once_and_the_turn_goes_on(tmp_path):
    trace, words, log = host(tmp_path, calls(*[("Read", {"file_path": "t.c"})] * 6))
    assert trace.count("host loop said") == 1, trace
    assert words.count(SAID) == 1, words
    assert "host interrupt" not in trace and "interrupt" not in log, log
    assert "TURN finished" in log, log
    assert "nothing has changed" not in words, words


@needs_host
def test_h10b_four_helpers_asking_for_the_same_file_and_then_a_fifth_main_read(tmp_path):
    steps = calls(*([("Read", {"file_path": "t.c"}, "a")] * 4))
    trace, words, log = host(tmp_path, steps)
    assert trace.count("host loop said") == 1, trace


@needs_host
def test_h11_a_new_task_counts_from_nothing(tmp_path):
    def again(s, trace):
        assert wait_trace(s, trace, "host result", 20, 1)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("more"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "host result", 20, 2)
    trace, words, log = host(tmp_path, calls(*[("Read", {"file_path": "t.c"})] * 3), act=again)
    assert log.count("TURN finished") == 2, log
    assert "host loop said" not in trace, trace


@needs_host
@pytest.mark.parametrize("key,behavior", [("y", '"allow"'), ("n", '"deny"')])
def test_h5_a_question_after_the_line_is_answered_and_the_turn_goes_on(tmp_path, key, behavior):
    """The fourth read and a request to write arrive in one piece."""
    write = {"file_path": "new.txt", "content": "hello\n"}
    ask = {"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Write", "tool_use_id": "t9", "input": write}}
    batch = [use(i, "Read", {"file_path": "t.c"}) for i in range(4)] + [use(9, "Write", write), ask]

    def answer(s, trace):
        assert wait_trace(s, trace, "box diff-box settled", 20), gui_owner.trace_text(trace)
        s.key(key, delay=0.5)
    trace, words, log = host(tmp_path, [{"do": "batch", "o": batch}, {"do": "answer"}], policy="ask", act=answer)
    assert trace.count("host loop said") == 1, trace
    assert "host interrupt" not in trace, trace
    assert behavior in log and "TURN finished" in log, log


@needs_host
def test_h13_a_question_open_while_reads_arrive_is_never_cut(tmp_path):
    ask = {"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": "Write", "tool_use_id": "t9",
        "input": {"file_path": "new.txt", "content": "hello\n"}}}
    steps = [{"do": "emit", "o": ask}, {"do": "batch", "o": [use(i, "Read", {"file_path": "t.c"}) for i in range(4)]},
             {"do": "answer"}]

    def answer(s, trace):
        s._drain(2.0)
        assert "host interrupt" not in gui_owner.trace_text(trace)
        s.key("y", delay=0.5)
    trace, words, log = host(tmp_path, steps, policy="ask", act=answer)
    assert "host interrupt" not in trace, trace
    assert "TURN finished" in log, log


# ---- the editor's own runs

POLL = 40


def run(tmp_path, turns, change=None, plan=False, delay=1500, policy="auto"):
    """The editor's run on scripted model turns.  @change: {request number: function},
    called once that request went out (the model then answers after @delay ms)."""
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": policy,
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(turns), "XWPE_AI_TRACE": str(trace)}
    if change:
        env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", delay))
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("f" if plan else "g"); s._drain(0.5)
        s.key("study"); s.key("\r", delay=0.8)
        for n in sorted(change or {}):
            assert wait_trace(s, trace, "mock request", POLL, n)
            change[n]()
        assert wait_trace(s, trace, "agent end reason=", POLL, 1), gui_owner.trace_text(trace)
        words = " ".join("\n".join(s.display()).split())
    return gui_owner.trace_text(trace), words


def _model_was_told(trace, text):
    """Did a request carry a tool's result that holds @text?"""
    return any(text in line for line in trace.splitlines()
               if "mock request" in line and "last=TOOL RESULT" in line)


def test_a1_a_search_after_the_user_saved_runs_again_and_finds_the_new_line(tmp_path):
    (tmp_path / "n.txt").write_text("needle one\n")
    t, _ = run(tmp_path, ["TOOL grep_in n.txt needle"] * 2 + ["DONE ok"],
               {2: lambda: (tmp_path / "n.txt").write_text("needle two\n")})
    assert "agent skip" not in t, t
    assert _model_was_told(t, "needle two"), t


def test_a1p_a_plan_search_after_the_user_saved_runs_again(tmp_path):
    (tmp_path / "n.txt").write_text("needle one\n")
    t, _ = run(tmp_path, ["TOOL grep needle"] * 2 + ["prose"],
               {2: lambda: (tmp_path / "n.txt").write_text("needle two\n")}, plan=True)
    assert "agent skip" not in t, t
    assert _model_was_told(t, "needle two"), t


@pytest.mark.parametrize("plan", [False, True])
def test_a2_a_listing_after_a_new_file_runs_again(tmp_path, plan):
    (tmp_path / "d").mkdir()
    t, _ = run(tmp_path, ["TOOL list_dir d"] * 2 + ["DONE ok"],
               {2: lambda: (tmp_path / "d" / "new.txt").write_text("x")}, plan)
    assert "agent skip" not in t, t


def test_a3_a_file_rewritten_with_the_same_size_and_time_is_read_again(tmp_path):
    p = tmp_path / "n.txt"
    p.write_text("one\n")
    st = p.stat()

    def swap():
        p.write_text("two\n")
        os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns))
    t, _ = run(tmp_path, ["TOOL read_file n.txt"] * 2 + ["DONE ok"], {2: swap})
    assert "agent skip" not in t, t


def test_a14_parts_of_a_file_with_a_long_path(tmp_path):
    deep = "/".join(["d" * 60] * 5)
    (tmp_path / deep).mkdir(parents=True)
    (tmp_path / deep / "f.txt").write_text("".join("line %d\n" % i for i in range(100)))
    t, _ = run(tmp_path, ["TOOL read_file %s/f.txt:%d-%d" % (deep, i * 10 + 1, i * 10 + 10) for i in range(5)] + ["DONE ok"])
    assert "agent skip" not in t and "reason=done" in t, t


def test_a15_a_plan_reads_again_what_the_user_typed(tmp_path):
    """The window holds the new text and the disk does not."""
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(["TOOL read_file t.c"] * 2 + ["prose"]),
           "XWPE_AI_TRACE": str(trace)}
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 3000))
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("f"); s._drain(0.5)
        s.key("study"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "mock request", POLL, 2)
        s.key("ZZZ", delay=0.3)
        assert wait_trace(s, trace, "agent end reason=", POLL, 1), gui_owner.trace_text(trace)
    t = gui_owner.trace_text(trace)
    assert "agent skip" not in t, t
    assert "ZZZ" in t, t


def test_a18_a_window_opened_again_with_other_text_is_read_again(tmp_path):
    """The file's window is closed, a program rewrites the file, the user opens
    it again: a new window that may sit where the old one was."""
    trace = tmp_path / "ai.trace"
    (tmp_path / "o.c").write_text("int o;\n")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(["TOOL read_file t.c"] * 2 + ["prose"]),
           "XWPE_AI_TRACE": str(trace)}
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 9000))
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        s.key("\033OR", delay=1.0)
        s.key("o.c"); s.key("\r", delay=1.0)
        s.key(ALT.AI); s.key("f"); s._drain(0.5)
        s.key("study"); s.key("\r", delay=0.8)
        assert wait_trace(s, trace, "mock request", POLL, 2)
        s.key("\0331", delay=0.8)
        s.key("\x17", delay=1.0)
        (tmp_path / "t.c").write_text("int b = 2;\n")
        s.key("\033OR", delay=1.0)
        s.key("t.c"); s.key("\r", delay=1.0)
        assert wait_screen(s, "int b = 2;", 12), "\n".join(s.display())
        assert wait_trace(s, trace, "agent end reason=", POLL, 1), gui_owner.trace_text(trace)
    t = gui_owner.trace_text(trace)
    assert "agent skip" not in t, t
    assert _model_was_told(t, "int b = 2;"), t


def test_a12_a_plan_reads_an_unchanged_window_once(tmp_path):
    t, _ = run(tmp_path, ["TOOL read_file t.c"] * 2 + ["prose"], None, plan=True)
    assert t.count("agent skip tool=read_file") == 1, t


def test_a16_a_plan_listing_again_and_again_is_stopped_with_its_line(tmp_path):
    """The study's own commands end in the shared callback, which stops the run."""
    (tmp_path / "d").mkdir()
    (tmp_path / "d" / "x.txt").write_text("x\n")
    t, words = run(tmp_path, ["TOOL list_dir d"] * 6 + ["prose"], plan=True)
    assert "reason=loop" in t, t
    assert "the run is repeating list_dir d - stopped (loop)" in words, words


def test_a16a_an_agent_search_again_and_again_is_stopped_with_its_line(tmp_path):
    (tmp_path / "n.txt").write_text("needle\n")
    t, words = run(tmp_path, ["TOOL grep_in n.txt needle"] * 6 + ["DONE no"])
    assert "reason=loop" in t, t
    assert "the run is repeating grep_in n.txt needle - stopped (loop)" in words, words


def test_a17_a_plan_then_an_agent_begin_from_nothing(tmp_path):
    trace = tmp_path / "ai.trace"
    (tmp_path / "a.txt").write_text("one\n")
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(["TOOL read_file a.txt"] * 9), "XWPE_AI_TRACE": str(trace)}
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        for n, k in enumerate("fg", 1):
            s.key(ALT.AI); s.key(k); s._drain(0.5)
            s.key("study"); s.key("\r", delay=0.8)
            assert wait_trace(s, trace, "agent end reason=", POLL, n), gui_owner.trace_text(trace)
            s._drain(0.5)
    t = gui_owner.trace_text(trace)
    assert t.count("end reason=loop") == 2 and t.count("agent skip") == 4, t


@pytest.mark.parametrize("plan", [False, True])
def test_a4_a_b_a_b_is_stopped(tmp_path, plan):
    (tmp_path / "a.txt").write_text("a\n")
    (tmp_path / "b.txt").write_text("b\n")
    t, _ = run(tmp_path, ["TOOL read_file a.txt", "TOOL read_file b.txt"] * 6 + ["DONE no"], plan=plan)
    assert "reason=loop" in t, t


def test_a6_read_files_with_the_names_in_another_order_is_stopped(tmp_path):
    (tmp_path / "a.txt").write_text("a\n")
    (tmp_path / "b.txt").write_text("b\n")
    t, _ = run(tmp_path, ["TOOL read_files a.txt b.txt", "TOOL read_files b.txt a.txt"] * 5 + ["DONE no"])
    assert "reason=loop" in t, t


def test_a6b_read_files_after_one_of_its_files_changed_is_read_again(tmp_path):
    (tmp_path / "a.txt").write_text("a\n")
    (tmp_path / "b.txt").write_text("b\n")
    t, _ = run(tmp_path, ["TOOL read_files a.txt b.txt"] * 2 + ["DONE ok"],
               {2: lambda: (tmp_path / "b.txt").write_text("bb\n")})
    assert "agent skip" not in t, t


def test_a7_a_missing_file_that_appears_is_read_again(tmp_path):
    t, _ = run(tmp_path, ["TOOL read_file m.txt"] * 2 + ["DONE ok"],
               {2: lambda: (tmp_path / "m.txt").write_text("now\n")})
    assert "agent skip" not in t, t


def test_a8_empty_missing_files_and_twins_are_not_repeats(tmp_path):
    (tmp_path / "e1").write_text("")
    (tmp_path / "e2").write_text("")
    (tmp_path / "w1").write_text("same\n")
    (tmp_path / "w2").write_text("same\n")
    t, _ = run(tmp_path, ["TOOL read_file " + f for f in ("e1", "e2", "m1", "m2", "w1", "w2")] + ["DONE ok"])
    assert "agent skip" not in t and "same output" not in t and "reason=done" in t, t


def test_a9_parts_that_show_the_same_lines_are_honest_work(tmp_path):
    (tmp_path / "z.txt").write_text("0\n" * 100)
    t, _ = run(tmp_path, ["TOOL read_file z.txt:%d-%d" % (i * 20 + 1, i * 20 + 20) for i in range(5)] + ["DONE ok"])
    assert "reason=done" in t, t


def test_a18_ranges_that_overlap_and_show_other_text_never_count(tmp_path):
    (tmp_path / "w.txt").write_text("".join("row %03d of the file\n" % i for i in range(1, 161)))
    reads = ["TOOL read_file w.txt:%d-%d" % (i * 7 + 1, i * 7 + 100) for i in range(9)]
    t, _ = run(tmp_path, reads + ["DONE ok"])
    assert "agent skip" not in t and "same output" not in t and "reason=done" in t, t


def test_a19_ranges_past_the_end_again_and_again_are_going_round(tmp_path):
    (tmp_path / "w.txt").write_text("".join("row %03d of the file\n" % i for i in range(1, 51)))
    reads = ["TOOL read_file w.txt:1-%d" % (200 + i) for i in range(8)]
    t, words = run(tmp_path, reads + ["DONE never"])
    assert "reason=loop" in t, t
    assert "the run is repeating read_file w.txt:1-203 - stopped (loop)" in words, words


def test_a13_a_plan_asks_about_a_file_outside_before_it_looks_at_it(tmp_path):
    out = tmp_path.parent / (tmp_path.name + "-outside.txt")
    out.write_text("secret\n")
    os.utime(out, ns=(10 ** 18, out.stat().st_mtime_ns))
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_MOCK_REPLY": "TOOL read_file %s@@TURN@@prose" % out, "XWPE_AI_TRACE": str(trace)}
    with WpeSession(str(tmp_path), SEED, cols=200, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("f"); s._drain(0.5)
        s.key("study"); s.key("\r", delay=0.8)
        assert wait_screen(s, "Allow this read", 12), "\n".join(s.display())
        assert out.stat().st_atime_ns == 10 ** 18, "the file was looked at before the user answered"
