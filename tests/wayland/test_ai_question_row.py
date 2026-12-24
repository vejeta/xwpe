"""Native-Wayland twin of tests/x11/test_ai_question_row.py.

The bodies are the X11 module's, run here under this directory's native-wl_surface `xwpe` fixture
(conftest.py), so the row that says a question waits says the same on both displays.  Single source of
truth, see run_x11_module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_question_row")
