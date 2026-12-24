"""The File Manager's own options come back after a Save As window, whichever way it was left.

File > Save As opens the File Manager in save mode.  While it runs, the editor's file options are the save
mode's (hidden files shown, overwrite, no wastebasket); they are put back when it is left.  Whatever way it
is left by, a plain File Manager opened after it removes a file into the wastebasket and does not delete it
at once, and the editor's options are not left as the save mode had them.

Rows by effect: Alt-R in the plain File Manager (File > File-Manager, Alt-F for the list, Alt-R to remove)
moves victim.txt into $HOME/.wastebasket.
"""
import os

import pytest
from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n"
VICTIM = "victim.txt"
WAYS_OUT = [
    ("never opened", []),
    ("Esc", ["\033"]),
    ("Alt-1, the first window", ["\0331"]),
    ("F3, the window list", ["\033OR"]),
    ("a name no folder has, then the error and Esc", ["/no/such/dir/x", "\r", "\r", "\033"]),
]


@pytest.mark.parametrize("name,keys", WAYS_OUT, ids=[w[0] for w in WAYS_OUT])
def test_a_file_removed_after_a_save_as_window_goes_to_the_wastebasket(tmp_path, name, keys):
    victim = tmp_path / VICTIM
    victim.write_text("keep me\n")
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=80, rows=24, env_extra={"HOME": str(tmp_path)}) as s:
        if name != "never opened":
            s.key("\033f", delay=0.5)
            s.key("a", delay=1.2)                  # File > Save As: the File Manager in save mode
            for key in keys:
                s.key(key, delay=1.0)
        s.key("\033f", delay=0.5)
        s.key("m", delay=1.2)                      # a plain File Manager
        s.key("\033f", delay=0.8)                  # Alt-F: the Files list
        s.key("\033[B", delay=0.4)                 # t.c, then victim.txt
        s.key("\033r", delay=1.5)                  # Alt-R: Remove
    basket = tmp_path / ".wastebasket"
    assert not victim.exists(), "the file was not removed:\n"
    assert basket.is_dir() and VICTIM in os.listdir(basket), \
        "the file is gone and is not in the wastebasket (%s)" % (os.listdir(basket) if basket.is_dir() else None)
