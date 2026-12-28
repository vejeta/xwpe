"""The door for keys at the user's own pace (wpe_driver.HisPace): real seconds, whatever the scale of the waits.

The rows about the second of silence of a question press a key inside that second.  The second is the
editor's and lasts the same on every machine, so the pause before the key must not be stretched.

Run: python3 -m pytest -q tests/test_his_pace.py
"""
import pytest

import wpe_driver


class Typist(wpe_driver.HisPace):
    """A session that writes down what it is told to press and how long it lets pass."""

    def __init__(self):
        self.did = []

    def _press_alone(self, key):
        self.did.append(key)

    def _real_time(self, seconds):
        self.did.append(seconds)


def test_every_key_is_followed_by_its_pause_in_real_seconds(monkeypatch):
    monkeypatch.setattr(wpe_driver, "WAIT_SCALE", 5)
    typist = Typist()
    typist.key_at_his_pace("x", "y", pace=0.3)
    assert typist.did == ["x", 0.3, "y", 0.3]


@pytest.mark.parametrize("pace", [1.0, 1.4, -0.1])
def test_a_pause_as_long_as_the_editors_second_is_a_wait_and_is_refused(pace):
    with pytest.raises(ValueError):
        Typist().pause_at_his_pace(pace)


def test_the_terminal_session_reads_its_editor_for_the_real_time(monkeypatch):
    """The scale of the waits does not reach the pause: the session reads for the seconds it is given."""
    monkeypatch.setattr(wpe_driver, "WAIT_SCALE", 5)
    session = wpe_driver.WpeSession.__new__(wpe_driver.WpeSession)
    read_for = []
    monkeypatch.setattr(session, "_read_for", lambda seconds, settle: read_for.append(seconds), raising=False)
    session.pause_at_his_pace(0.3)
    assert read_for == [0.3]
