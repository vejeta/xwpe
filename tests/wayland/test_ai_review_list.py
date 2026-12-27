"""The list of a review longer than its window, under native Wayland.  The rows live in the X11 module:

tests/x11/test_ai_review_list.py.
"""
from conftest import run_x11_module

run_x11_module(__name__, "test_ai_review_list")
