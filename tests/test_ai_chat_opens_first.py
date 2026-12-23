"""The chat he asked for opens at once, before the server has answered.

Alt-A A with a real server first checks that it is there and, with no model
set, lists its models.  What the user expects meanwhile is the chat he asked
for: its pane in front with its input row and the line that says it is
reaching the server; what he types is in that row and never in his file; the
send waits for the check; Esc gives the chat up and the letters go with it;
and a check that fails is said in the pane, which keeps what he typed.

The stand-in server lists its models slowly (test_ai_runtime.SlowModelsServer).

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_chat_opens_first.py
"""
import os
import time

from build_config import requires
from test_ai_runtime import (ESC, MODELS_BASE_S, REFUSED_ENDPOINT, SEED, SlowModelsServer,
                             drain_past_models_delay, ollama_no_model_env, screen)
from wpe_driver import ALT, WpeSession, wait_screen, wait_until

pytestmark = requires("enable-ai")

TYPED = "hello"
REACHING = "choosing a model from 127.0.0.1"


def ask_for_the_chat(s):
    """Alt-A A, then the letters he types at once."""
    s.key(ALT.AI, delay=0.3)
    s.key("a", delay=0.3)
    s.key(TYPED, delay=0.3)


def file_text(s):
    """His file as it is on disk: Alt-1 goes to its window, F2 saves it."""
    s.key("\0331", delay=0.4)
    s.save()
    return s.text()


def test_what_he_types_before_the_server_answers_is_in_the_chats_input_row(tmp_path):
    """The pane is in front with the waiting line, the letters are in its input row and the file is
    untouched; after the check Enter sends them to the server."""
    srv = SlowModelsServer(["m1"])
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=ollama_no_model_env(srv.url), filename="t.c") as s:
            t0 = time.time()
            ask_for_the_chat(s)
            waiting = screen(s, 0.3)
            assert wait_until(s, lambda: time.time() - t0 >= MODELS_BASE_S + 1, tmo=MODELS_BASE_S + 6,
                              what="the model listing to run out")
            s.key("\r", delay=1.0)
            after = screen(s, 0.5)
            text = file_text(s)
    finally:
        srv.stop()
    assert "> " + TYPED in waiting, "the letters are not in the chat's input row:\n" + waiting
    assert REACHING in waiting, "the pane does not say it is reaching the server:\n" + waiting
    assert TYPED not in text, "what he typed for the chat went into his file:\n" + text
    assert any(TYPED in c for c in srv.chats), "the send did not wait for the check and go out:\n%r\n%s" % (srv.chats, after)


def test_esc_while_the_server_is_checked_gives_the_chat_up_with_the_letters(tmp_path):
    """Esc at the check closes the chat: the letters are gone and the file is as it was."""
    srv = SlowModelsServer(["m1"])
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=ollama_no_model_env(srv.url), filename="t.c") as s:
            t0 = time.time()
            ask_for_the_chat(s)
            os.write(s.master_fd, ESC.encode())
            drain_past_models_delay(s, t0)
            after = screen(s, 0.5)
            text = file_text(s)
    finally:
        srv.stop()
    assert "> " + TYPED not in after, "the letters stayed after Esc gave the chat up:\n" + after
    assert TYPED not in text, "the letters went into his file:\n" + text
    assert not srv.chats, "something went out after Esc:\n%r" % srv.chats


def test_a_check_that_fails_is_said_in_the_pane_which_keeps_what_he_typed(tmp_path):
    """Nothing listens at the endpoint: the pane says why and the letters are still in its input row."""
    env = ollama_no_model_env(REFUSED_ENDPOINT)
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        ask_for_the_chat(s)
        assert wait_screen(s, "[AI unavailable]", 8), screen(s)
        shown = screen(s, 0.3)
        text = file_text(s)
    assert "> " + TYPED in shown, "the letters are not in the pane's input row:\n" + shown
    assert TYPED not in text, "the letters went into his file:\n" + text
