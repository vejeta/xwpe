"""A Yes/No box the user's own key opened answers at once.

A Yes/No box that opens in a later turn of the key loop than the user's own key
takes a plain key only after a second of silence (e_message_box), and a box his
own key opened in the same turn answers at once.  The assistant's questions
have their own rule since they open only for a user who waits
(tests/test_ai_question_net.py), so no assistant question is a late opener of
this box any more; the late side is exercised by the start question
(tests/test_start_question_net.py), which asks through the same reader.  This
file holds the other side: the box Save opens over a file that was replaced
answers a letter at once.
"""
from wpe_driver import WpeSession, wait_screen

WAIT_WORDS = "Wait a second, then press it again"


def test_a_question_his_own_save_key_opened_answers_at_once(tmp_path):
    """Typed text then F2: the box that Save opens (the file was replaced on
    disk, we_write.c) opens in the turn of his key and answers a letter."""
    with WpeSession(str(tmp_path), "alpha\n") as s:
        s.key("X")
        incoming = tmp_path / "incoming"
        incoming.write_text("theirs\n")
        incoming.rename(tmp_path / "t.c")
        s.key("\033OQ")                               # F2 = Save
        assert wait_screen(s, "was replaced on disk since this window read it"), \
            "\n".join(s.display())
        assert WAIT_WORDS not in "\n".join(s.display())
        s.key("n", delay=0.8)
        assert "was replaced on disk" not in "\n".join(s.display())
