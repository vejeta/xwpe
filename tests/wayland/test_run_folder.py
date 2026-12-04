"""Native-Wayland twin of tests/x11/test_run_folder.py: the window editor
makes its temporary folder below TMPDIR, says where, and removes it on a
quit.  The test body is shared with the X11 module."""
from conftest import run_x11_module

run_x11_module(__name__, "test_run_folder")
