"""Native-Wayland twin of tests/x11/test_cluster_steps.py.

The bodies are the X11 module's, run under this directory's native-wl_surface
`xwpe` fixture (conftest.py): a letter and its accent are one place whichever
display draws them.  Single source of truth: see run_x11_module.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_cluster_steps")
