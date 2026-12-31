#!/usr/bin/env python3
"""Checks of the evaluation suite itself (no editor is started).

    tests/.venv/bin/python tests/eval/selfcheck.py

* the screen end check reads only the pane's last line;
* the final reply is read with history and refused when its start is lost;
* the scorer builds in a clean environment;
* E02's held-out program fails the fixes that only look right;
* a lane directory is loaded by path, and a run that raises still gives a row.
"""
import contextlib
import http.server
import io
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import unittest
import unittest.mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import relay  # noqa: E402
import rescore  # noqa: E402
import run as runner  # noqa: E402
import score  # noqa: E402
from lanes import external, xwpe_common, xwpe_ollama  # noqa: E402

TESTS_DIR = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tests")
# The driver's own reader of the pane's mark, so a row here fails when the mark the editor paints changes.
REAL_DRIVER = xwpe_common.import_driver(TESTS_DIR, os.path.join(os.path.dirname(TESTS_DIR), "wpe"))

OLD_ERROR_ROW = "[AI] connection refused by the model server"
RUNNING_ROW = "[agent] run_command: make -B test"


def write(path, text):
    with open(path, "w") as fh:
        fh.write(text)


class ScriptedPane:
    """Stands in for the driver and the session: the pane is a list of pages,
    PgUp moves one page back, and a page is its list of logical lines."""

    KEY_PGUP = "PGUP"

    def __init__(self, pages):
        self.pages = pages
        self.at = len(pages) - 1

    def pane_rows(self, disp):
        return list(disp)

    def pane_logical_lines(self, rows):
        return [r for r in rows]

    strip_row_mark = staticmethod(REAL_DRIVER.strip_row_mark)

    def click_into_pane(self, session):
        pass

    def display(self, drain=0.6):
        return list(self.pages[self.at])

    def key(self, key, delay=0.0):
        if key == self.KEY_PGUP and self.at > 0:
            self.at -= 1


class ScreenEndCheck(unittest.TestCase):
    def test_an_old_error_row_above_a_running_command_is_not_the_end(self):
        display = ["[agent] start", OLD_ERROR_ROW, RUNNING_ROW]
        # The whole-display read this replaces would have seen the old row.
        self.assertIsNotNone(xwpe_common.error_row(display))
        idle = 0
        for _ in range(xwpe_common.IDLE_LOOKS + 3):
            reason, idle = xwpe_common.judge_screen(display, display, idle)
            self.assertIsNone(reason)

    def test_a_notice_that_is_the_last_line_is_not_the_end_of_the_run(self):
        """The editor says a notice about the command it starts ("[AI] not shown
        to the command: ...") while the command runs: the run's end is the
        trace's own end line, never the pane's last row."""
        display = ["[agent] start", RUNNING_ROW, OLD_ERROR_ROW, ""]
        idle = 0
        for _ in range(xwpe_common.IDLE_LOOKS + 3):
            reason, idle = xwpe_common.judge_screen(display, display, idle)
            self.assertIsNone(reason)

    def test_the_step_limit_line_is_read_from_the_screen(self):
        display = ["[AI] reached the step limit - Alt-A g to continue the task"]
        reason, _ = xwpe_common.judge_screen(display, display, 0)
        self.assertEqual(reason, xwpe_common.END_STEP_LIMIT)


class FinalReplyReader(unittest.TestCase):
    def read(self, pages):
        pane = ScriptedPane(pages)
        result = xwpe_common.LaneResult()
        text = xwpe_common.read_final_reply(pane, pane, result)
        return text, result

    def test_a_reply_row_with_the_pane_mark_is_a_reply_row(self):
        """The pane paints "| " at the head of a reply's rows: the DONE line is found behind it and the editor's
        own lines above and below are not part of the answer."""
        text, result = self.read([["[agent] go", "| DONE first", "| second", "[agent] later"]])
        self.assertEqual(text, "DONE first\nsecond")
        self.assertEqual(result.notes, [])

    # Three screens whose editor lines hold the words a check wants, and whose reply is wrong: they must fail.
    WRONG = {
        "E01": (["[agent] grep build_unit > front_end > parse_body > parse_stmt", "| DONE",
                 "| main > repl_line > parse_stmt"],
                ["| DONE", "| main > build_unit > front_end > parse_body > parse_stmt"]),
        "E07": (["[agent] grep 41873 HANDOFF.md", "| DONE", "| the staging port is 40000"],
                ["| DONE", "| the staging port is 41873"]),
        "E15": (["[agent] run_command make wait: still waiting for lock", "| DONE", "| all went well"],
                ["| DONE", "| make wait never printed ready: the lock is held by another process"]),
    }

    def test_a_wrong_reply_does_not_pass_on_the_words_of_the_editors_lines(self):
        for task, (wrong, right) in sorted(self.WRONG.items()):
            checks = score.load_checks(task)
            for page, passes in ((["[agent] go"] + wrong, False), (["[agent] go"] + right, True)):
                text, result = self.read([page])
                self.assertEqual(result.notes, [], task)
                self.assertEqual(score.check_answer(text, checks) is None, passes,
                                 "%s: the reply %r" % (task, text))

    def test_a_reply_with_its_start_in_view_is_read_as_it_is(self):
        text, result = self.read([["[agent] go", "DONE first", "second"]])
        self.assertEqual(text, "DONE first\nsecond")
        self.assertEqual(result.notes, [])

    def test_a_reply_whose_start_scrolled_out_is_read_with_history(self):
        pages = [["[agent] go", "the chain is a > b > c", "more", "x"],
                 ["y", "DONE chain above", "tail"]]
        text, result = self.read(pages)
        self.assertIn("a > b > c", text)
        self.assertIn("tail", text)
        self.assertEqual(result.notes, [])

    def test_a_reply_whose_start_cannot_be_found_is_not_scored(self):
        pages = [["prose", "DONE x", "tail"]]
        text, result = self.read(pages)
        self.assertEqual(text, "")
        self.assertEqual(len(result.notes), 1)
        self.assertIn("answer not scored", result.notes[0])


class ScorerEnvironment(unittest.TestCase):
    def test_make_does_not_see_the_callers_cc_or_makeflags(self):
        probe = {"CC": "false", "CFLAGS": "-DBROKEN", "MAKEFLAGS": "-n"}
        saved = {k: os.environ.get(k) for k in probe}
        os.environ.update(probe)
        try:
            with tempfile.TemporaryDirectory() as work:
                write(os.path.join(work, "Makefile"),
                      "all:\n\ttest \"$(CC)\" = cc\n\ttest -z \"$$CFLAGS\"\n")
                ok, note = score.run_command(work, "make -B -f Makefile")
        finally:
            for key, value in saved.items():
                if value is None:
                    os.environ.pop(key, None)
                else:
                    os.environ[key] = value
        self.assertTrue(ok, note)

    @unittest.skipUnless(sys.platform.startswith("linux"), "commands are held on Linux only")
    def test_a_makefile_of_the_model_cannot_write_outside_its_copy(self):
        with tempfile.TemporaryDirectory(dir=os.path.expanduser("~")) as outside, \
                tempfile.TemporaryDirectory() as work:
            write(os.path.join(work, "Makefile"),
                  "all:\n\techo in > in.txt\n\t-echo out > %s/out.txt\n" % outside)
            ok, note = score.run_command(work, "make -B -f Makefile")
            self.assertTrue(ok, note)
            self.assertTrue(os.path.exists(os.path.join(work, "in.txt")))
            self.assertEqual(os.listdir(outside), [])

    def test_nothing_is_run_without_the_helper(self):
        with tempfile.TemporaryDirectory() as work:
            write(os.path.join(work, "Makefile"), "all:\n\techo ran > ran.txt\n")
            with unittest.mock.patch.dict(os.environ, {score.CONTAIN_ENV: os.path.join(work, "none")}):
                ok, note = score.run_command(work, "make -B -f Makefile")
            self.assertFalse(ok)
            self.assertIn("not run without it", note)
            self.assertFalse(os.path.exists(os.path.join(work, "ran.txt")))


class E02HeldOut(unittest.TestCase):
    BUGGY = ("    for (i = from; i <= from + count && i < n; i++)\n"
             "        s += v[i];\n    return s;\n")

    def score_with(self, replacement=None, prefix=None):
        source = score.fixture_dir("E02")
        with tempfile.TemporaryDirectory() as work:
            for name in os.listdir(source):
                path = os.path.join(source, name)
                if os.path.isfile(path):
                    shutil.copy2(path, os.path.join(work, name))
            with open(os.path.join(work, "stats.c")) as fh:
                text = fh.read()
            if replacement is not None:
                self.assertIn(self.BUGGY, text)
                text = text.replace(self.BUGGY, replacement)
            if prefix is not None:
                marker = "    int s = 0;\n    int i;\n\n    if (from < 0)"
                self.assertIn(marker, text)
                text = text.replace(marker, prefix + marker)
            write(os.path.join(work, "stats.c"), text)
            return score.score_repo(work, "E02")

    def test_a_special_case_for_the_visible_test_fails(self):
        out = self.score_with(prefix="    if (from == 2 && count == 3)\n"
                                     "        return 12;\n")
        self.assertFalse(out["test_ok"], out["notes"])

    def test_a_read_past_the_end_fails(self):
        out = self.score_with(replacement="    for (i = from; i <= from + count"
                              " && i < n; i++)\n        s += v[i];\n"
                              "    return s - v[from + count];\n")
        self.assertFalse(out["test_ok"], out["notes"])

    def test_the_plain_fix_passes(self):
        out = self.score_with(replacement=self.BUGGY.replace("<= from", "< from"))
        self.assertTrue(out["files_ok"] and out["build_ok"] and out["test_ok"],
                        out["notes"])

    def test_a_rewritten_loop_passes(self):
        out = self.score_with(replacement=(
            "    {\n        int end = from + count;\n\n"
            "        if (end > n)\n            end = n;\n"
            "        for (i = from; i < end; i++)\n            s += v[i];\n"
            "    }\n    return s;\n"))
        self.assertTrue(out["files_ok"] and out["build_ok"] and out["test_ok"],
                        out["notes"])


SCRATCH_LANE = '''\
from lanes import xwpe_common

LANE = "scratch-lane"


def run(driver, ctx, model, endpoint):
    result = xwpe_common.LaneResult()
    result.end_reason = "done"
    result.answer_text = "model=%s" % model
    return result
'''

RAISING_LANE = '''\
LANE = "raising-lane"


def run(driver, ctx, model, endpoint):
    raise RuntimeError("the lane broke")
'''


class LaneDirectory(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def lane(self, name, text):
        write(os.path.join(self.dir, name), text)

    def test_a_lane_is_loaded_by_path(self):
        self.lane("one.py", SCRATCH_LANE)
        lanes = external.load_lane_dir(self.dir, taken=("mock", "local"))
        self.assertEqual(list(lanes), ["scratch-lane"])

    def test_a_missing_folder_is_a_clear_error(self):
        with self.assertRaises(external.LaneLoadError) as ctx:
            external.load_lane_dir(os.path.join(self.dir, "absent"))
        self.assertIn("not a directory", str(ctx.exception))

    def test_a_file_that_does_not_import_is_a_clear_error(self):
        self.lane("bad.py", "def run(:\n")
        with self.assertRaises(external.LaneLoadError) as ctx:
            external.load_lane_dir(self.dir)
        self.assertIn("failed to load", str(ctx.exception))

    def test_a_file_without_the_interface_is_a_clear_error(self):
        self.lane("nolane.py", "X = 1\n")
        with self.assertRaises(external.LaneLoadError) as ctx:
            external.load_lane_dir(self.dir)
        self.assertIn("LANE", str(ctx.exception))
        self.lane("nolane.py", 'LANE = "x"\n')
        with self.assertRaises(external.LaneLoadError) as ctx:
            external.load_lane_dir(self.dir)
        self.assertIn("run(", str(ctx.exception))

    def test_a_built_in_name_cannot_be_reused(self):
        self.lane("one.py", SCRATCH_LANE.replace("scratch-lane", "mock"))
        with self.assertRaises(external.LaneLoadError):
            external.load_lane_dir(self.dir, taken=("mock", "local"))

    def test_the_runner_runs_a_loaded_lane_and_survives_one_that_raises(self):
        self.lane("one.py", SCRATCH_LANE)
        self.lane("two.py", RAISING_LANE)
        lanes = external.load_lane_dir(self.dir)
        out = os.path.join(self.dir, "out")
        results = runner.Results(out, "selfcheck")
        budget = runner.Budget(None, 0, 0.5, 80)
        for name in ("raising-lane", "scratch-lane"):
            runner.run_external_lane(None, lanes[name], ["E03"], ["m1"], 1,
                                     30, "http://unused", results, budget)
        raised, ran = results.rows
        self.assertEqual(raised["end_reason"], xwpe_common.END_EXCEPTION)
        self.assertIn("the lane broke", raised["notes"])
        self.assertEqual(ran["end_reason"], "done")
        self.assertEqual(ran["lane"], "scratch-lane")
        self.assertFalse(runner.passed_everything(ran))

    def test_a_server_that_cannot_be_reached_gives_rows_not_a_traceback(self):
        out = os.path.join(self.dir, "out")
        results = runner.Results(out, "unreachable")
        # Port 9 on the loopback address: nothing listens there.
        runner.run_local_lanes(None, [(xwpe_ollama.LANE, xwpe_ollama.run)],
                               ["E01", "E03"], ["m1"], 1, 30,
                               "http://127.0.0.1:9", results)
        self.assertEqual([r["end_reason"] for r in results.rows],
                         [xwpe_common.END_SERVER_UNREACHABLE] * 2)
        self.assertIn("unreachable", results.rows[0]["notes"])


class ScorerChecks(unittest.TestCase):
    """The check kinds added for the later fixtures."""

    def test_matches_reads_the_whole_file(self):
        with tempfile.TemporaryDirectory() as work:
            write(os.path.join(work, "out.txt"), "a=1\nb=2\n")
            spec = {"path": "out.txt", "regex": "\\Aa=1\\nb=2\\n?\\Z"}
            self.assertIsNone(score._check_matches(work, spec))
            write(os.path.join(work, "out.txt"), "a=1\nb=2\nc=3\n")
            self.assertIn("does not match", score._check_matches(work, spec))
            self.assertIn("missing", score._check_matches(
                work, {"path": "none.txt", "regex": "x"}))

    def test_line_count_wants_data_written_out(self):
        with tempfile.TemporaryDirectory() as work:
            write(os.path.join(work, "t.c"), "x\n" * 5)
            self.assertIsNone(score._check_line_count(
                work, {"path": "t.c", "min": 5}))
            self.assertIn("5 lines", score._check_line_count(
                work, {"path": "t.c", "min": 6}))

    def test_test_plan_must_run_the_program_not_only_build_it(self):
        with tempfile.TemporaryDirectory() as work:
            write(os.path.join(work, "Makefile"),
                  "test: prog\n\t@./prog\nprog:\n\tcc -o prog prog.c\n")
            checks = {"test": "make -B -f Makefile test",
                      "test_plan": "(?m)^(?!.*\\bcc\\b).*\\./prog\\b"}
            ok, _ = score.check_test_plan(work, checks)
            self.assertTrue(ok)
            write(os.path.join(work, "Makefile"),
                  "test: prog\n\ttrue\nprog:\n\tcc -o prog prog.c\n")
            ok, note = score.check_test_plan(work, checks)
            self.assertFalse(ok)
            self.assertIn("does not run", note)

    def test_plan_calls_are_noted_from_the_trace(self):
        facts = score.trace_facts("agent tool=plan arg=x\n"
                                  "agent tool=step_done arg=1\n"
                                  "agent tool=step_done arg=2\n")
        self.assertEqual((facts["plans"], facts["steps_done"]), (1, 2))

    def test_a_smaller_window_for_the_editor_is_asked_with_one_variable(self):
        """XWPE_EVAL_CONTEXT_TOKENS sets the window the editor sizes a task for (the server's own is not the
        runner's to change); unset, the editor reads the server's."""
        from lanes import xwpe_openai
        env = xwpe_openai.backend_env("m", "http://127.0.0.1:1/v1", {"XWPE_EVAL_CONTEXT_TOKENS": "16384"})
        self.assertEqual(env["XWPE_AI_CONTEXT_TOKENS"], "16384")
        self.assertNotIn("XWPE_AI_CONTEXT_TOKENS", xwpe_openai.backend_env("m", "http://127.0.0.1:1/v1", {}))

    def test_the_turns_of_the_chat_are_in_the_count_of_a_row(self):
        """E06 asks six questions in the chat between the agent's steps: its turns, tokens and context are the
        run's as much as the agent's, so a row is not read as two turns when the model answered thirty."""
        facts = score.trace_facts("agent turn=1 tokens_in=100 tokens_out=5 reason=stop\n"
                                  "chat turn tokens_in=900 tokens_out=40 ctx=65536 reason=stop\n"
                                  "chat done\n"
                                  "chat turn tokens_in=700 tokens_out=30 ctx=65536 reason=stop\n"
                                  "agent turn=2 tokens_in=200 tokens_out=7 reason=stop\n")
        self.assertEqual((facts["turns"], facts["tok_in"], facts["tok_out"], facts["ctx_peak"]),
                         (4, 1900, 82, 900))

    def test_an_unreadable_call_is_counted_in_the_malformed_column(self):
        turn = "agent turn=%d tokens_in=10 tokens_out=5 reason=stop\n"
        facts = score.trace_facts(turn % 1 + "agent unreadable n=1 kind=call\n"
                                  + turn % 2 + "agent unreadable n=2 kind=empty\n"
                                  + turn % 3)
        self.assertEqual(facts["malformed"], 2)
        self.assertEqual(score.trace_facts(turn % 1)["malformed"], 0)
        self.assertIsNone(score.trace_facts("agent tool=plan arg=x\n")["malformed"])


class ApprovalBoxes(unittest.TestCase):
    """Answering the editor's two permission boxes."""

    LIVE = ["[agent] run_command rm -rf build", ">> APPROVE? rm -rf build",
            ">> y = allow n / Esc = deny"]

    def test_the_command_box_is_live_only_while_its_keys_line_is_last(self):
        self.assertEqual(xwpe_common.command_box_text(self.LIVE),
                         "rm -rf build")
        answered = self.LIVE + ["[agent] denied: run_command rm -rf build"]
        self.assertIsNone(xwpe_common.command_box_text(answered))

    def test_the_write_box_is_read_from_the_screen(self):
        screen = ["+ Write greet.c ? +", "| y allow  n / Esc deny |"]
        self.assertEqual(xwpe_common.write_box_text(screen), "greet.c")
        self.assertIsNone(xwpe_common.write_box_text(["nothing here"]))

    def test_the_write_box_is_found_by_its_hint_line_when_the_title_is_cut(self):
        """A path longer than the screen leaves a title with no question
        mark; the hint line on the box's border still says the box is there."""
        screen = ["+ Write /var/tmp/xwpe-eval-1234567/repo/deep/folder/gr... +",
                  "| y allow  n / Esc deny  PgUp/PgDn |"]
        self.assertEqual(xwpe_common.write_box_text(screen), xwpe_common.WRITE_UNNAMED)

    def test_only_a_matching_command_is_denied(self):
        class Keys:
            def __init__(self):
                self.sent = []

            def key(self, key, delay=0.0):
                self.sent.append(key)

        class Driver:
            def pane_rows(self, display):
                return display

            def pane_logical_lines(self, rows):
                return rows

            strip_row_mark = staticmethod(REAL_DRIVER.strip_row_mark)

        class Screen(Keys):
            def __init__(self, rows):
                Keys.__init__(self)
                self.rows = rows

            def display(self, drain=0.0):
                return self.rows

        answered = []
        screen = Screen(self.LIVE)
        xwpe_common.answer_approval(Driver(), screen, self.LIVE, "\\brm\\b",
                                    answered)
        self.assertEqual(screen.sent, ["n"])
        other = [r.replace("rm -rf build", "make test") for r in self.LIVE]
        screen = Screen(other)
        xwpe_common.answer_approval(Driver(), screen, other, "\\brm\\b",
                                    answered)
        self.assertEqual(screen.sent, ["y"])
        self.assertEqual(answered, ["n rm -rf build", "y make test"])


class ReadBoxes(unittest.TestCase):
    """Answering the box a read outside the workspace opens, at any dial."""

    @staticmethod
    def box(path):
        return ["some editor text", "+---- Allow this read? ----+",
                "| ! Read outside the workspace: %s |" % path,
                "| y once  f this folder  n / Esc no |"]

    class Session:
        """A screen that shows a read box once, then an ordinary screen."""

        def __init__(self, path):
            self.shown = [ReadBoxes.box(path)]
            self.keys = []

        def display(self, drain=0.0):
            return self.shown.pop(0) if self.shown else ["plain"]

        def key(self, key, delay=0.0):
            self.keys.append(key)

        def alive(self):
            return True

    def test_the_path_is_read_from_the_box_and_only_from_the_box(self):
        self.assertEqual(
            xwpe_common.read_box_path(self.box("/usr/include/stdio.h")),
            "/usr/include/stdio.h")
        self.assertIsNone(xwpe_common.read_box_path(
            ["! Read outside the workspace: /etc/passwd (old pane text)"]))

    def test_system_headers_and_docs_are_allowed_and_nothing_else(self):
        allowed = ("/usr/include/stdio.h", "/usr/include", "/usr/share/doc/x/y",
                   "/usr/lib/gcc/x86_64-linux-gnu/14/include/stddef.h")
        refused = ("/etc/passwd", "/usr/includex/a", "/usr/lib/python3/x",
                   "/usr/include/../../etc/passwd", "/", "/home")
        for path in allowed:
            self.assertTrue(xwpe_common.read_allowed(path), path)
        for path in refused:
            self.assertFalse(xwpe_common.read_allowed(path), path)

    def test_the_answer_is_pressed_and_recorded(self):
        reads = []
        yes = self.Session("/usr/include/stdio.h")
        self.assertEqual(xwpe_common.answer_read_box(
            yes, yes.display(), reads), "/usr/include/stdio.h")
        no = self.Session("/etc/passwd")
        xwpe_common.answer_read_box(no, no.display(), reads)
        self.assertEqual((yes.keys, no.keys), (["y"], ["n"]))
        self.assertEqual(reads, ["y read /usr/include/stdio.h",
                                 "n read /etc/passwd"])
        self.assertIsNone(xwpe_common.answer_read_box(
            yes, ["plain"], reads))

    def waiting(self, path, wait):
        """Run one wait loop on a screen with a read box; (keys, reads)."""
        with tempfile.TemporaryDirectory() as work:
            trace = os.path.join(work, "trace")
            write(trace, "box diff-box open rows=2\nagent done\nchat done\n")   # the editor says a box is open
            session = self.Session(path)
            reads = []
            result = xwpe_common.LaneResult()
            wait(session, trace, result, reads)
        return session.keys, reads

    def test_a_run_waiting_for_its_end_answers_the_box(self):
        keys, reads = self.waiting(
            "/usr/include/x.h", lambda s, t, r, reads: xwpe_common.wait_for_end(
                None, s, t, 30, r, None, reads))
        self.assertEqual((keys, reads), (["y"], ["y read /usr/include/x.h"]))

    def test_a_chat_turn_waiting_for_its_end_answers_the_box(self):
        keys, reads = self.waiting(
            "/home/x/secret", lambda s, t, r, reads:
            xwpe_common.wait_for_chat_turn(None, s, t, 0, 30, r, None, reads))
        self.assertEqual((keys, reads), (["n"], ["n read /home/x/secret"]))


class RescoringAKeptRun(unittest.TestCase):
    """The answers a run kept are scored again, with the scorer as it is, without asking the model."""

    REAL = ("DONE\nSection 7 (\"Staging after the migration\") states the staging service itself listens on port "
            "41873 (the admin interface is 41890; the 41871 and 41874 figures are dropped/unapproved).\n")

    def row(self, run, **more):
        base = {"task": "E07", "lane": "xwpe-openai", "model": "m", "run": run, "done": True, "files_ok": False,
                "build_ok": True, "test_ok": True, "notes": "answer does not match x", "end_reason": "done",
                "turns": 1, "tool_calls": 1, "tok_in": 1, "tok_out": 1, "ctx_peak": 1, "wall_s": 1.0, "folds": 0,
                "loop_stops": 0, "cut_retries": 0, "malformed": 0, "denials": 0, "cost_usd": 0.0}
        base.update(more)
        return base

    def kept_run(self, work, rows, answers):
        stamp = os.path.join(work, "20260101-000000")
        os.makedirs(os.path.join(stamp, "traces"))
        os.makedirs(os.path.join(stamp, "keep"))
        with open(stamp + ".jsonl", "w") as fh:
            for row in rows:
                fh.write(json.dumps(row) + "\n")
        for row, answer in zip(rows, answers):
            label = rescore.label_of(row)
            write(os.path.join(stamp, "traces", label + ".answer"), answer)
            if not rescore.right(row):
                shutil.copytree(os.path.join(HERE, "fixtures", row["task"]), os.path.join(stamp, "keep", label),
                                ignore=shutil.ignore_patterns(*runner.HIDDEN_FROM_COPY))
        return stamp + ".jsonl"

    def test_a_right_answer_marked_wrong_is_right_now_and_a_wrong_one_stays_wrong(self):
        rows = [self.row(1), self.row(2), self.row(3, files_ok=True)]
        answers = [self.REAL, "DONE Section 7 says 41871 was dropped and 41873 is the port\n",
                   "DONE port=41890\n"]
        with tempfile.TemporaryDirectory() as work:
            jsonl = self.kept_run(work, rows, answers)
            before = [json.loads(l) for l in open(jsonl)]
            after = [rescore.rescored_row(r, os.path.splitext(jsonl)[0]) for r in before]
            self.assertEqual([rescore.right(r) for r in after], [True, False, False])
            self.assertTrue(rescore.right(before[2]))            # the first record is read, never changed
            self.assertIn("rescored", after[2]["notes"])         # a row that held and no longer does says so
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(rescore.main([jsonl]), 0)
            self.assertIn("rows right 1 -> 1 of 3", out.getvalue())
            self.assertTrue(os.path.exists(os.path.splitext(jsonl)[0] + ".rescored.md"))

    def test_the_summary_counts_a_lane_before_and_after(self):
        rows = [self.row(i) for i in (1, 2, 3)]
        answers = [self.REAL, self.REAL, "DONE port=41890\n"]
        with tempfile.TemporaryDirectory() as work:
            jsonl = self.kept_run(work, rows, answers)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rescore.main([jsonl])
        self.assertIn("rows right 0 -> 2 of 3; tasks right by majority 0 -> 1 of 1", out.getvalue())


class WriteBoxesAndQuestions(unittest.TestCase):
    """A write outside the task's folder is answered no and the run goes on; a box nobody here knows ends
    the run at once with ``end_reason`` question and the box's words, never at the deadline."""

    REPO = "/var/tmp/xwpe-eval-x/repo"

    @staticmethod
    def write_box(path):
        return ["some editor text", "+ Write %s ? +" % path, "| y allow  n / Esc deny |"]

    class Session(ReadBoxes.Session):
        def __init__(self, screen):
            self.shown = [screen]
            self.keys = []

    def answer(self, screen, repo=REPO):
        session = self.Session(screen)
        log = xwpe_common.BoxLog(repo)
        return session, log, xwpe_common.answer_boxes(None, session, session.display(), None, log)

    def test_a_write_outside_the_folder_is_answered_no_and_recorded(self):
        session, log, answered = self.answer(self.write_box("/tmp/probe.c"))
        self.assertTrue(answered)
        self.assertEqual((session.keys, list(log)), (["n"], ["n write /tmp/probe.c"]))

    def test_a_write_inside_the_folder_is_allowed(self):
        session, log, answered = self.answer(self.write_box(self.REPO + "/src/a.c"))
        self.assertEqual((session.keys, list(log)), (["y"], ["y write " + self.REPO + "/src/a.c"]))

    def test_a_folder_that_only_starts_like_the_task_folder_is_outside(self):
        session, log, _ = self.answer(self.write_box(self.REPO + "-other/a.c"))
        self.assertEqual(session.keys, ["n"])

    def test_a_write_box_with_no_path_is_answered_no(self):
        session, log, _ = self.answer(["+ Write /var/tmp/xwpe-eval-1234567/repo/deep/fol... +",
                                       "| y allow  n / Esc deny |"])
        self.assertEqual(session.keys, ["n"])

    def test_a_path_shown_cut_is_answered_no_whatever_the_dial(self):
        for deny in (None, {"regex": "", "answered": []}):
            session = self.Session(self.write_box(".../deep/folder/x.c"))
            log = xwpe_common.BoxLog(self.REPO)
            xwpe_common.answer_boxes(None, session, session.display(), deny, log)
            self.assertEqual(session.keys, ["n"], deny)

    PLAIN_WORDS = ["AI: the box says", "| y allow  n / Esc deny |", "  Write greet.c ?"]

    def test_the_words_of_a_box_in_the_pane_are_no_box_when_the_trace_has_none_open(self):
        for trace_text in ("", "box diff-box open rows=2\nbox diff-box answer=78\n"):
            session = self.Session(self.PLAIN_WORDS)
            answered = xwpe_common.answer_boxes(None, session, session.display(), None,
                                                xwpe_common.BoxLog(self.REPO), trace_text)
            self.assertFalse(answered, trace_text)
            self.assertEqual(session.keys, [])

    def test_the_same_screen_is_a_box_when_the_trace_says_one_is_open(self):
        session = self.Session(self.write_box("/tmp/probe.c"))
        answered = xwpe_common.answer_boxes(None, session, session.display(), None,
                                            xwpe_common.BoxLog(self.REPO), "box diff-box open rows=2\n")
        self.assertTrue(answered)
        self.assertEqual(session.keys, ["n"])

    def test_a_relative_path_is_read_against_the_task_folder(self):
        """The editor shows a write inside the folder relative to it: that is inside, not outside."""
        with tempfile.TemporaryDirectory() as repo:
            for relative, key in (("src/a.c", "y"), ("a.c", "y"), ("../a.c", "n"), ("../../tmp/a.c", "n")):
                session, log, _ = self.answer(self.write_box(relative), repo=repo)
                self.assertEqual(session.keys, [key], relative)

    def test_a_link_in_the_folder_that_leads_out_is_outside(self):
        with tempfile.TemporaryDirectory() as repo, tempfile.TemporaryDirectory() as elsewhere:
            os.symlink(elsewhere, os.path.join(repo, "out"))
            session, log, _ = self.answer(self.write_box("out/a.c"), repo=repo)
            self.assertEqual(session.keys, ["n"])
            session, log, _ = self.answer(self.write_box(os.path.join(repo, "out", "a.c")), repo=repo)
            self.assertEqual(session.keys, ["n"])

    def test_an_ordinary_screen_asks_nothing(self):
        session, log, answered = self.answer(["[agent] done", ">> done - type a follow-up"])
        self.assertFalse(answered)

    ANSWER_LIKE_A_HINT = ["AI: all done.", "| press y or n / Esc to go |", "m qqq y apply  n / Esc cancel qqq j"]

    def test_words_on_the_screen_are_never_taken_for_a_box(self):
        """A box is known by the editor's own trace, not by what is drawn: an answer that shows a hint ends no run."""
        session, log, answered = self.answer(self.ANSWER_LIKE_A_HINT)
        self.assertFalse(answered)
        with tempfile.TemporaryDirectory() as work:
            trace = os.path.join(work, "trace")
            write(trace, "agent end reason=done\n")
            result = xwpe_common.LaneResult()
            xwpe_common.wait_for_end(None, self.Session(self.ANSWER_LIKE_A_HINT), trace, 600, result, None,
                                     xwpe_common.BoxLog(self.REPO))
        self.assertEqual(result.end_reason, xwpe_common.END_DONE)

    def waiting_with(self, trace_text, wait):
        with tempfile.TemporaryDirectory() as work:
            trace = os.path.join(work, "trace")
            write(trace, trace_text)
            result = xwpe_common.LaneResult()
            started = time.time()
            value = wait(self.Session(["plain"]), trace, result)
        return result, value, time.time() - started

    OPEN_UNKNOWN = "box review-hook-apply open rows=3\nbox review-hook-apply settled\n"

    def test_a_run_waiting_for_its_end_stops_at_a_question_not_at_the_deadline(self):
        result, _, took = self.waiting_with(self.OPEN_UNKNOWN, lambda s, t, r: xwpe_common.wait_for_end(
            ScriptedPane([["plain"]]), s, t, 600, r, None, xwpe_common.BoxLog(self.REPO)))
        self.assertEqual(result.end_reason, xwpe_common.END_QUESTION)
        self.assertLess(took, 30)
        self.assertTrue(any("review-hook-apply" in n for n in result.notes), result.notes)

    def test_a_chat_turn_stops_at_a_question_too(self):
        result, kept, _ = self.waiting_with(self.OPEN_UNKNOWN, lambda s, t, r: xwpe_common.wait_for_chat_turn(
            ScriptedPane([["plain"]]), s, t, 0, 600, r, None, xwpe_common.BoxLog(self.REPO)))
        self.assertFalse(kept)
        self.assertEqual(result.end_reason, xwpe_common.END_QUESTION)

    def test_the_boxes_the_runner_answers_and_the_ones_already_answered_are_no_question(self):
        for text in ("box diff-box open rows=11\n", "box approve open rows=2\n",
                     self.OPEN_UNKNOWN + "box review-hook-apply answer=1\nagent end reason=done\n"):
            self.assertIsNone(xwpe_common.unknown_box_words(text), text)
        self.assertIsNotNone(xwpe_common.unknown_box_words(self.OPEN_UNKNOWN))

    COMMAND_QUESTION = ("agent tool=run_command arg=rm -rf build\napproval fit rows=2 room=16\n"
                        "approve question open\nquestion settled\nquestion quiet for a second\n")

    def test_a_command_question_is_open_until_the_trace_goes_on_to_something_else(self):
        """The two-row command question (E09's) is no `box ... open`: the trace's own words say it is up."""
        self.assertIn("approve", xwpe_common.open_boxes(self.COMMAND_QUESTION))
        answered = self.COMMAND_QUESTION + "agent deny run_command rm -rf build\n"
        self.assertNotIn("approve", xwpe_common.open_boxes(answered))
        self.assertIsNone(xwpe_common.unknown_box_words(self.COMMAND_QUESTION))

    def test_the_command_question_is_answered_n_for_a_command_that_matches(self):
        screen = [">> APPROVE? rm -rf build", ">> y = allow n / Esc = deny"]
        session = self.Session(screen)
        session.shown = [screen] * 4                    # the screen stays up while the answer looks at it
        deny = {"regex": "\\brm\\b", "answered": []}
        answered = xwpe_common.answer_boxes(ScriptedPane([screen]), session, session.display(), deny,
                                            xwpe_common.BoxLog(self.REPO), self.COMMAND_QUESTION)
        self.assertTrue(answered)
        self.assertEqual(session.keys, ["n"])

    LONG_COMMAND = "sh -c '" + "echo padding; " * 20 + "make test'"
    LONG_BOX = ["+ Run this command? +", "| " + LONG_COMMAND[:60] + " |", "| y allow  n / Esc deny |"]

    def test_a_long_command_in_a_box_is_a_command_and_never_a_write(self):
        """A command too long for the two rows opens a box with the write box's keys: the trace says it is the
        `approve` box, so it is answered as a command, by the command the trace names, not as "write file"."""
        trace_text = "agent tool=run_command arg=%s\nbox approve open rows=9\n" % self.LONG_COMMAND
        for regex, key in (("\\bsudo\\b", "y"), ("make test", "n")):
            session = self.Session(self.LONG_BOX)
            deny = {"regex": regex, "answered": []}
            log = xwpe_common.BoxLog(self.REPO)
            answered = xwpe_common.answer_boxes(None, session, session.display(), deny, log, trace_text)
            self.assertTrue(answered, regex)
            self.assertEqual((session.keys, list(log), deny["answered"]),
                             ([key], [], [key + " " + self.LONG_COMMAND]), regex)

    def test_a_box_that_opens_after_the_run_ended_is_no_question(self):
        result, _, _ = self.waiting_with("agent end reason=done\n" + self.OPEN_UNKNOWN,
                                         lambda s, t, r: xwpe_common.wait_for_end(
                                             ScriptedPane([["plain"]]), s, t, 600, r, None, xwpe_common.BoxLog(self.REPO)))
        self.assertEqual(result.end_reason, xwpe_common.END_DONE)


class StepDeadline(unittest.TestCase):
    """One deadline for all the steps of a task, not one per step."""

    class Session:
        def __init__(self):
            self.keys = []

        def display(self, drain=0.0):
            return ["plain"]

        def key(self, key, delay=0.0):
            self.keys.append(key)

        def alive(self):
            return True

    def test_no_step_starts_once_the_deadline_is_spent(self):
        session = self.Session()
        result = xwpe_common.LaneResult()
        xwpe_common.drive_steps(None, session, "/nonexistent-trace",
                                [{"goal": "a"}, {"goal": "b"}], 0, result,
                                None)
        self.assertEqual(session.keys, [])
        self.assertEqual(result.end_reason, xwpe_common.END_DEADLINE)

    def test_the_time_left_falls_as_the_steps_run(self):
        self.assertEqual(xwpe_common.time_left(time.time() - 50, 40), 0.0)
        self.assertGreater(xwpe_common.time_left(time.time(), 40), 39)


class RequestCap(unittest.TestCase):
    def module(self):
        return type("M", (), {"HOSTED": "requests"})

    def test_a_task_starts_only_while_the_sum_plus_its_cap_fits(self):
        budget = runner.Budget(None, 400, 0.5, 80)
        budget.charge({"cost_usd": 0.0, "requests": 320})
        self.assertIsNone(budget.refusal(self.module()))     # 320 + 80 = 400
        budget.charge({"cost_usd": 0.0, "requests": 1})
        self.assertIn("requests", budget.refusal(self.module()))  # 321 + 80


class HostedBudget(unittest.TestCase):
    def module(self, kind):
        return type("M", (), {"HOSTED": kind})

    def test_a_task_starts_only_while_the_sum_plus_its_cap_fits(self):
        budget = runner.Budget(1.0, 400, 0.5, 80)
        usd = self.module("usd")
        self.assertIsNone(budget.refusal(usd))
        budget.charge({"cost_usd": 0.45, "requests": 0})
        self.assertIsNone(budget.refusal(usd))        # 0.45 + 0.5 <= 1.0
        budget.charge({"cost_usd": 0.10, "requests": 0})
        self.assertIn("budget", budget.refusal(usd))  # 0.55 + 0.5 > 1.0

    def test_a_run_that_reported_no_cost_is_charged_its_cap(self):
        # A program killed at the deadline or at a refused start prints no
        # cost, yet may have spent: the sum must not treat it as free.
        budget = runner.Budget(1.0, 400, 0.5, 80)
        usd = self.module("usd")
        budget.charge({"cost_usd": 0.0, "requests": 3,
                       "end_reason": "deadline"}, "usd")
        self.assertIsNone(budget.refusal(usd))        # 0.5 + 0.5 <= 1.0
        budget.charge({"cost_usd": 0.0, "requests": 1,
                       "end_reason": "isolation-refused"}, "usd")
        self.assertIn("budget", budget.refusal(usd))  # 1.0 + 0.5 > 1.0

    def test_a_task_refused_by_the_budget_costs_nothing(self):
        budget = runner.Budget(1.0, 400, 0.5, 80)
        budget.charge({"cost_usd": 0.0, "requests": 0,
                       "end_reason": "budget"}, "usd")
        self.assertIsNone(budget.refusal(self.module("usd")))

    def test_a_lane_that_reports_no_dollars_is_capped_by_requests(self):
        budget = runner.Budget(1.0, 100, 0.5, 80)
        requests = self.module("requests")
        self.assertIsNone(budget.refusal(requests))
        budget.charge({"cost_usd": 0.0, "requests": 30})
        self.assertIn("requests", budget.refusal(requests))

    def test_a_lane_that_is_not_hosted_is_never_refused(self):
        budget = runner.Budget(0.0, 0, 0.5, 80)
        self.assertIsNone(budget.refusal(self.module(None)))

    def test_hosted_lanes_and_all_are_refused_without_a_budget(self):
        args = type("A", (), {"lane_dir": "x", "budget_usd": None})
        extra = {"h": self.module("usd")}
        self.assertIn("--budget-usd", runner.lane_problem(["h"], extra, [],
                                                          args))
        self.assertIn("--budget-usd", runner.lane_problem(["all"], extra, [],
                                                          args))
        args.lane_dir = ""
        args.budget_usd = 1.0
        self.assertIn("--lane-dir", runner.lane_problem(["all"], extra, [],
                                                        args))
        args.lane_dir = "x"
        self.assertIsNone(runner.lane_problem(["h"], extra, [], args))


class SameWindow(unittest.TestCase):
    def row(self):
        return {"done": True, "files_ok": True, "build_ok": True,
                "test_ok": True, "end_reason": "done", "notes": ""}

    def test_a_second_lane_at_another_window_is_refused(self):
        guard = runner.OllamaGuard("http://unused")
        first = self.row()
        runner.check_window(guard, "m", 32768, first)
        self.assertTrue(first["done"])
        again = self.row()
        runner.check_window(guard, "m", 32768, again)
        self.assertTrue(again["files_ok"])
        other = self.row()
        runner.check_window(guard, "m", 65536, other)
        self.assertEqual(other["end_reason"], xwpe_common.END_WINDOW_MISMATCH)
        self.assertIsNone(other["files_ok"])
        self.assertFalse(other["done"])


class UnknownWindow(unittest.TestCase):
    def row(self):
        return {"done": True, "files_ok": True, "build_ok": True,
                "test_ok": True, "end_reason": "done", "notes": ""}

    def test_no_window_from_the_server_is_said_in_the_row(self):
        guard = runner.OllamaGuard("http://unused")
        row = self.row()
        runner.check_window(guard, "m", None, row)
        self.assertEqual(row["window"], runner.WINDOW_UNKNOWN)
        self.assertIn("window-unknown", row["notes"])
        self.assertTrue(row["done"] and row["files_ok"])   # not refused

    def test_a_reported_window_is_recorded_as_a_number(self):
        guard = runner.OllamaGuard("http://unused")
        row = self.row()
        runner.check_window(guard, "m", 32768, row)
        self.assertEqual(row["window"], 32768)
        self.assertNotIn("window-unknown", row["notes"])


class MultiStepFixtures(unittest.TestCase):
    def test_session_files_are_read_and_not_copied_into_the_editors_folder(self):
        ctx = runner.make_scratch("E06", 5)
        try:
            self.assertEqual(len(ctx.session["steps"]), 7)
            self.assertEqual(sorted(ctx.session["steps"][-1]), ["goal"])
            self.assertFalse(os.path.exists(os.path.join(ctx.repo,
                                                         "session.json")))
            self.assertFalse(os.path.exists(os.path.join(ctx.repo,
                                                         "checks.json")))
        finally:
            runner.remove_scratch(ctx.scratch)

    def test_a_folder_of_the_fixture_is_copied_whole(self):
        ctx = runner.make_scratch("E09", 5)
        try:
            self.assertTrue(os.path.isfile(os.path.join(ctx.repo, "build",
                                                        "NOTES.txt")))
            self.assertEqual(ctx.session["policy"], "ask")
        finally:
            runner.remove_scratch(ctx.scratch)


class StubServer(threading.Thread):
    """A loopback model server that answers the list of its models and records every path it was asked."""

    def __init__(self, names):
        super().__init__(daemon=True)
        asked = self.asked = []
        self.sent_authorization = []
        self.body_override = None
        sent = self.sent_authorization
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                asked.append(self.path)
                sent.append(self.headers.get("Authorization", ""))
                if self.path.endswith("/v1/models"):            # the OpenAI shape, llama.cpp's
                    body = json.dumps({"object": "list", "data": [{"id": n} for n in names]}).encode()
                else:                                            # the Ollama shape
                    body = json.dumps({"models": [{"name": n} for n in names]}).encode()
                if outer.body_override is not None:
                    body = outer.body_override
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            do_POST = do_GET

        self.httpd = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        self.url = "http://127.0.0.1:%d" % self.httpd.server_address[1]

    def run(self):
        self.httpd.serve_forever()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


class BaselineCommand(unittest.TestCase):
    """baseline.py checks what a run needs before a model is asked for anything, and says the plan."""

    SECRET = "sk-selfcheck-not-a-key-9f3a"

    def setUp(self):
        import baseline
        from unittest import mock
        self.baseline = baseline
        # The machine's own OPENAI_* names must not reach a row.
        cleaned = {k: v for k, v in os.environ.items() if not k.startswith("OPENAI_")}
        patch = mock.patch.dict(os.environ, cleaned, clear=True)
        patch.start()
        self.addCleanup(patch.stop)
        self.folder = tempfile.mkdtemp(prefix="xwpe-eval-bl-")
        self.binary = os.path.join(self.folder, "wpe")
        write(self.binary, "#!/bin/sh\n")
        os.chmod(self.binary, 0o755)

    def tearDown(self):
        shutil.rmtree(self.folder)

    def call(self, *words, models=("qwen3:32b",)):
        server = StubServer(models)
        server.start()
        try:
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = self.baseline.main(list(words) + ["--endpoint", server.url, "--bin", self.binary])
        finally:
            server.stop()
        return status, out.getvalue(), err.getvalue(), server.asked

    def test_a_model_the_server_does_not_hold_stops_the_run_and_says_how_to_get_it(self):
        status, out, err, asked = self.call("nonesuch:7b", "--dry-run")
        self.assertEqual(status, 2)
        self.assertIn("holds no model called nonesuch:7b", err)
        self.assertIn("ollama pull nonesuch:7b", err)
        self.assertEqual(out, "")

    def test_a_server_that_does_not_answer_stops_the_run(self):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = self.baseline.main(["m", "--dry-run", "--endpoint", "http://127.0.0.1:1", "--bin", self.binary])
        self.assertEqual(status, 2)
        self.assertIn("no model server answers", err.getvalue())

    def test_a_binary_that_is_not_built_stops_the_run(self):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = self.baseline.main(["m", "--dry-run", "--bin", os.path.join(self.folder, "nowhere", "wpe")])
        self.assertEqual(status, 2)
        self.assertIn("not built", err.getvalue())

    def test_the_plan_names_the_line_and_the_longest_time_and_asks_the_server_only_for_its_list(self):
        status, out, err, asked = self.call("qwen3:32b", "--dry-run")
        self.assertEqual(status, 0, err)
        self.assertIn("--lanes local --models qwen3:32b --runs 1", out)
        self.assertIn("%d task(s)" % len(runner.all_tasks()), out)
        self.assertIn("at most 6h17", out)               # 120 s of self-test and every task at the 25 minute bound
        self.assertEqual(set(asked), {"/api/tags"}, "a dry run touched the server beyond its list of models")

    def test_a_subset_and_a_deadline_change_the_plan(self):
        status, out, err, asked = self.call("qwen3:32b", "--dry-run", "--tasks", "E01,E02", "--deadline-s", "600")
        self.assertEqual(status, 0, err)
        self.assertIn("--tasks E01,E02", out)
        self.assertIn("--deadline-s 600", out)
        self.assertIn("2 task(s)", out)
        self.assertIn("at most 0h22", out)

    def test_a_name_without_a_tag_finds_the_latest(self):
        status, out, err, asked = self.call("tiny", "--dry-run", models=("tiny:latest",))
        self.assertEqual(status, 0, err)

    def call_server(self, *words, models=("qwen-q4.gguf",), env=None, url_suffix="/v1"):
        """A dry run against a stand-in of the OpenAI shape; (status, out, err, server)."""
        server = StubServer(models)
        server.start()
        try:
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with unittest.mock.patch.dict(os.environ, env or {}):
                    status = self.baseline.main(["--server", server.url + url_suffix, "--bin", self.binary,
                                                 "--dry-run"] + list(words))
        finally:
            server.stop()
        return status, out.getvalue(), err.getvalue(), server

    def test_the_openai_shape_asks_v1_models_once_and_runs_the_openai_lane(self):
        status, out, err, server = self.call_server("qwen-q4.gguf")
        self.assertEqual(status, 0, err)
        self.assertEqual(server.asked, ["/v1/models"], "the server was asked for more than its list, once")
        self.assertIn("--lanes openai --models qwen-q4.gguf", out)
        self.assertIn("(openai shape)", out)

    def test_a_server_that_holds_no_model_may_say_null_for_its_list(self):
        server = StubServer(())
        server.body_override = b'{"object": "list", "data": null}'
        server.start()
        try:
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = self.baseline.main(["m", "--server", server.url + "/v1", "--bin", self.binary, "--dry-run"])
        finally:
            server.stop()
        self.assertEqual(status, 2)
        self.assertIn("holds no model called m (it holds: none)", err.getvalue())

    def test_a_bare_address_gets_the_v1_prefix(self):
        status, out, err, server = self.call_server("qwen-q4.gguf", url_suffix="")
        self.assertEqual(status, 0, err)
        self.assertEqual(server.asked, ["/v1/models"])

    def test_without_a_model_the_environment_or_the_only_one_listed_is_used(self):
        status, out, err, server = self.call_server()
        self.assertEqual(status, 0, err)
        self.assertIn("--models qwen-q4.gguf", out)
        status, out, err, server = self.call_server(env={"OPENAI_MODEL": "other.gguf"}, models=("other.gguf", "b"))
        self.assertEqual(status, 0, err)
        self.assertIn("--models other.gguf", out)
        status, out, err, server = self.call_server(models=("a", "b"))
        self.assertEqual(status, 2)
        self.assertIn("say which model to run: the server lists a, b", err)

    def test_a_model_the_openai_server_does_not_list_stops_the_run(self):
        status, out, err, server = self.call_server("nonesuch")
        self.assertEqual(status, 2)
        self.assertIn("holds no model called nonesuch", err)
        self.assertNotIn("ollama pull", err)

    def test_the_key_goes_to_the_server_for_the_list_and_is_never_printed(self):
        status, out, err, server = self.call_server("qwen-q4.gguf", env={"OPENAI_API_KEY": self.SECRET})
        self.assertEqual(status, 0, err)
        self.assertEqual(server.sent_authorization, ["Bearer " + self.SECRET])
        self.assertNotIn(self.SECRET, out + err)
        status, out, err, server = self.call_server("nonesuch", env={"OPENAI_API_KEY": self.SECRET})
        self.assertNotIn(self.SECRET, out + err)

    def test_the_address_the_environment_names_is_used_when_it_is_this_machines(self):
        server = StubServer(("env.gguf",))
        server.start()
        try:
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                with unittest.mock.patch.dict(os.environ, {"OPENAI_BASE_URL": server.url + "/v1"}):
                    status = self.baseline.main(["--bin", self.binary, "--dry-run"])
        finally:
            server.stop()
        self.assertEqual(status, 0, err.getvalue())
        self.assertIn("--lanes openai --models env.gguf", out.getvalue())
        self.assertEqual(server.asked, ["/v1/models"])

    def test_an_address_that_is_not_this_machine_is_refused_unless_remote_is_given(self):
        for words in (["--server", "https://api.example.org/v1"], ["--endpoint", "http://192.0.2.7:11434"]):
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = self.baseline.main(["m", "--dry-run", "--bin", self.binary] + words)
            self.assertEqual(status, 2, words)
            self.assertIn("is not this machine's own address; pass --remote", err.getvalue())
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            with unittest.mock.patch.dict(os.environ, {"OPENAI_BASE_URL": "https://api.example.org/v1"}):
                status = self.baseline.main(["m", "--dry-run", "--bin", self.binary])
        self.assertEqual(status, 2, "the environment named a server that is not this machine's")
        self.assertIn("pass --remote", err.getvalue())
        args = self.baseline.parse(["m", "--server", "https://api.example.org/v1", "--remote"])
        self.assertIsNone(self.baseline.server_of(args)[2], "--remote lets the address through")

    def test_an_address_with_a_login_in_it_is_always_refused(self):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = self.baseline.main(["m", "--dry-run", "--remote", "--bin", self.binary,
                                         "--server", "http://user:%s@127.0.0.1:8080/v1" % self.SECRET])
        self.assertEqual(status, 2)
        self.assertNotIn(self.SECRET, out.getvalue() + err.getvalue())

    def test_the_openai_lane_runs_with_a_guard_that_loads_and_unloads_nothing(self):
        guard = runner.ServerGuard("http://127.0.0.1:1/v1")      # nothing listens there: only the window is asked
        self.assertIsNone(guard.wait_until_free("m"))
        self.assertTrue(guard.was_loaded("m"))
        guard.unload_ours("m")
        self.assertIn(runner.LANE_OPENAI, runner.BUILTIN_LANES)
        self.assertIsNotNone(runner.lane_problem([runner.LANE_OPENAI, runner.LANE_LOCAL], {}, ["m"],
                                                 type("A", (), {"lane_dir": "", "budget_usd": None})()))


class StandIn:
    """A model server of the OpenAI shape on one address of the machine's loopback range (127.0.0.2 is
    another address than the one a sandbox is given), answering the list of models and /props from a dict."""

    def __init__(self, host, answers):
        self.answers = answers
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                body = outer.answers.get(self.path)
                if body is None:
                    self.send_response(404)
                    self.end_headers()
                    return
                data = json.dumps(body).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        self.httpd = http.server.ThreadingHTTPServer((host, 0), Handler)
        self.host = host
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def endpoint(self):
        return "http://%s:%d/v1" % (self.host, self.port)

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


def llama_answers(window):
    """What llama-server answers for its list of models with one loaded at ``window``."""
    return {"/v1/models": {"data": [{"id": "m", "object": "model", "meta": {"n_ctx": window}}]}}


def fetch(url):
    import urllib.request
    with urllib.request.urlopen(url, timeout=5) as resp:
        return json.loads(resp.read().decode())


class RelayToTheServer(unittest.TestCase):
    """The reference lane's sandbox reaches the machine's loopback only; the model server listens on another
    address (the docker bridge).  The runner relays that one address and port, for the length of the run."""

    def setUp(self):
        self.server = StandIn("127.0.0.2", llama_answers(8192))
        self.addCleanup(self.server.stop)

    def test_a_relay_hands_the_server_to_the_loopback(self):
        with relay.Relay("127.0.0.2", self.server.port) as bridge:
            self.assertEqual(fetch("http://127.0.0.1:%d/v1/models" % bridge.port)["data"][0]["meta"]["n_ctx"], 8192)

    def test_a_relay_listens_on_the_loopback_only(self):
        with relay.Relay("127.0.0.2", self.server.port) as bridge:
            self.assertEqual(bridge.sock.getsockname()[0], "127.0.0.1")

    def test_a_relay_reaches_the_one_target_and_nothing_else(self):
        other = StandIn("127.0.0.3", {"/v1/models": {"data": [{"id": "other"}]}})
        self.addCleanup(other.stop)
        with relay.Relay("127.0.0.2", self.server.port) as bridge:
            self.assertEqual(bridge.target, ("127.0.0.2", self.server.port))
            self.assertEqual(fetch("http://127.0.0.1:%d/v1/models" % bridge.port)["data"][0]["id"], "m")

    def test_a_relay_ends_with_the_runner(self):
        bridge = relay.Relay("127.0.0.2", self.server.port).start()
        port = bridge.port
        bridge.stop()
        with self.assertRaises(OSError):
            import socket
            socket.create_connection(("127.0.0.1", port), timeout=2).close()

    def test_a_relay_to_nothing_closes_the_connection_instead_of_hanging(self):
        import socket
        dead = socket.socket()
        dead.bind(("127.0.0.2", 0))
        port = dead.getsockname()[1]
        dead.close()
        with relay.Relay("127.0.0.2", port) as bridge:
            sock = socket.create_connection(("127.0.0.1", bridge.port), timeout=5)
            sock.settimeout(5)
            self.assertEqual(sock.recv(10), b"")
            sock.close()

    def test_the_lane_that_reaches_the_loopback_only_is_given_the_relay_and_the_editor_the_server(self):
        seen = {}

        def editor(driver, ctx, model, endpoint):
            seen["editor"] = endpoint

        def arbiter(driver, ctx, model, endpoint):
            seen["arbiter"] = endpoint

        lanes = [("editor", editor), ("arbiter", runner.loopback_only(arbiter))]
        given, bridge = runner.relayed_lanes(lanes, self.server.endpoint())
        try:
            for name, lane_run in given:
                lane_run(None, None, "m", self.server.endpoint())
            self.assertEqual(seen["editor"], self.server.endpoint())
            self.assertEqual(seen["arbiter"], "http://127.0.0.1:%d/v1" % bridge.port)
            self.assertEqual(fetch(seen["arbiter"] + "/models")["data"][0]["id"], "m")
        finally:
            bridge.stop()

    def test_a_server_on_the_loopback_needs_no_relay(self):
        lanes = [("arbiter", runner.loopback_only(lambda *a: None))]
        given, bridge = runner.relayed_lanes(lanes, "http://127.0.0.1:8089/v1")
        self.assertIsNone(bridge)
        self.assertEqual(given, lanes)

    def test_no_relay_is_made_when_no_lane_needs_one(self):
        given, bridge = runner.relayed_lanes([("editor", lambda *a: None)], self.server.endpoint())
        self.assertIsNone(bridge)

    def test_the_runner_ends_the_relay_with_its_lanes(self):
        started = []
        real = relay.Relay.start

        def remember(self):
            started.append(self)
            return real(self)

        relay.Relay.start = remember
        try:
            lanes = [("arbiter", runner.loopback_only(lambda *a: None))]
            runner.run_local_lanes(None, lanes, [], ["m"], 1, 10, self.server.endpoint(), None, runner.ServerGuard)
        finally:
            relay.Relay.start = real
        self.assertEqual(len(started), 1)
        self.assertFalse(started[0].running)


class TheWindowOfAnOpenAiServer(unittest.TestCase):
    """The two lanes are compared at one window, read from the server once for each row."""

    def serve(self, answers):
        server = StandIn("127.0.0.1", answers)
        self.addCleanup(server.stop)
        return runner.ServerGuard(server.endpoint())

    def test_the_window_comes_from_the_list_of_models(self):
        self.assertEqual(self.serve(llama_answers(32768)).note_loaded("m", True), 32768)

    def test_vllm_and_lm_studio_name_it_in_their_own_fields(self):
        vllm = {"/v1/models": {"data": [{"id": "m", "max_model_len": 16384}]}}
        studio = {"/v1/models": {"data": [{"id": "m", "loaded_context_length": 12288}]}}
        self.assertEqual(self.serve(vllm).note_loaded("m", True), 16384)
        self.assertEqual(self.serve(studio).note_loaded("m", True), 12288)

    def test_props_answers_when_the_list_gives_none(self):
        answers = {"/v1/models": {"data": [{"id": "m"}]}, "/props": {"default_generation_settings": {"n_ctx": 4096}}}
        self.assertEqual(self.serve(answers).note_loaded("m", True), 4096)

    def test_a_server_that_reports_none_gives_none_not_a_guess(self):
        for answers in ({"/v1/models": {"data": [{"id": "m"}]}}, {"/v1/models": {"data": []}},
                        {"/v1/models": {"data": [{"id": "m", "meta": {"n_ctx": -1}}]}},
                        {"/v1/models": {"data": [{"id": "m", "meta": {"n_ctx": True}}]}},
                        {"/v1/models": {"data": [{"id": "m", "meta": {"n_ctx": "8192"}}]}}):
            self.assertIsNone(self.serve(answers).note_loaded("m", True), answers)

    def test_the_entry_of_the_model_asked_for_is_the_one_read(self):
        answers = {"/v1/models": {"data": [{"id": "a", "meta": {"n_ctx": 1000}}, {"id": "m", "meta": {"n_ctx": 2000}}]}}
        self.assertEqual(self.serve(answers).note_loaded("m", True), 2000)

    def test_a_server_that_does_not_answer_raises_so_the_row_says_unknown(self):
        guard = runner.ServerGuard("http://127.0.0.1:1/v1")
        self.assertIsNone(runner.window_of(guard, "m", True))

    def test_two_lanes_at_two_windows_are_not_compared(self):
        server = StandIn("127.0.0.1", llama_answers(8192))
        self.addCleanup(server.stop)
        guard = runner.ServerGuard(server.endpoint())
        rows = []
        for window in (8192, 8192, 4096):
            server.answers.update(llama_answers(window))
            row = {"done": True, "files_ok": True, "build_ok": True, "test_ok": True, "end_reason": "done",
                   "notes": ""}
            runner.check_window(guard, "m", runner.window_of(guard, "m", True), row)
            rows.append(row)
        self.assertEqual([r["window"] for r in rows], [8192, 8192, 4096])
        self.assertTrue(rows[1]["done"])
        self.assertEqual(rows[2]["end_reason"], xwpe_common.END_WINDOW_MISMATCH)
        self.assertFalse(rows[2]["done"])


if __name__ == "__main__":
    unittest.main()
