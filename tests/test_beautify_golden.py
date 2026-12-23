"""What Run > Beautify makes of a text, frozen from the editor as it was before
Beautify moved onto the copy of the text a long work owns (R16 of the design).

The outputs below were made by the editor of the day, with the default tab and
indent, over the whole text; they are the answer the move must give again, byte
for byte: a block end that runs past a string or comment, a `}` too many, tabs
and spaces, #else and a line wider than a row.  One Ctrl-U gives the text back,
as Beautify is one step.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_beautify_golden.py
"""
import pytest

from test_row_readers import _beautified, _beautify, _saved_after
from wpe_driver import WpeSession

LONG = "int f(){ return " + " + ".join("alpha%d" % i for i in range(40)) + "; }\n"
CTRL_U = "\x15"

# name: (the text, what Beautify made of it)
GOLDEN = {
    "plain": ("int main(){\nint a=1;\nif(a){\nreturn 0;\n}\nreturn 1;\n}\n",
              'int main(){\n\t     int a=1;\n\t     if(a){\n\t\t     return 0;\n\t\t  }\n\t     return 1;\n\t  }\n'),
    "tabs": ("int main()\n{\n\tint a;\n\t\tint b;\n  if (a)\n\t{\n\t  b = 1;\n\t}\n}\n",
             'int main()\n{\n   int a;\n   int b;\n   if (a)\n   {\n      b = 1;\n   }\n}\n'),
    "extra_close": ("int f()\n{\nint a;\n}\n}\nint g()\n{\nreturn 0;\n}\n",
                    'int f()\n{\n   int a;\n}\n}\nint g()\n{\nreturn 0;\n}\n'),
    "open_comment": ("int f()\n{\nint a;\n/* never closed\nint b;\n}\n",
                     'int f()\n{\n   int a;\n/* never closed\n      int b;\n      }\n'),
    "else": ("int f()\n{\n#if X\nint a;\n#else\nint b;\n#endif\nreturn 0;\n}\n",
             'int f()\n{\n#if X\n   int a;\n#else\n   int b;\n#endif\n   return 0;\n}\n'),
    "long": (LONG,
             'int f(){  return alpha0 + alpha1 + alpha2 + alpha3 + alpha4 + alpha5 + alpha6 + alpha7 + alpha8 + alpha9 + alpha10 +\t     alpha11 + alpha12 + alpha13 + alpha14 + alpha15 + alpha16 + alpha17 + alpha18 + alpha19 + alpha20 + alpha21 +\t     alpha22 + alpha23 + alpha24 + alpha25 + alpha26 + alpha27 + alpha28 + alpha29 + alpha30 + alpha31 + alpha32 +\t     alpha33 + alpha34 + alpha35 + alpha36 + alpha37 + alpha38 + alpha39;  }\n'),
}


@pytest.mark.parametrize("name", sorted(GOLDEN))
def test_beautify_gives_the_text_it_gave_before_the_move(tmp_path, name):
    seed, golden = GOLDEN[name]
    assert _beautified(str(tmp_path), seed) == golden


@pytest.mark.parametrize("name", ["plain", "else"])
def test_one_ctrl_u_takes_a_beautify_back(tmp_path, name):
    seed, golden = GOLDEN[name]
    with WpeSession(str(tmp_path), seed, filename="t.c") as s:
        _beautify(s)
        assert _saved_after(s) == golden
        s.key(CTRL_U, delay=0.8)
        assert s.saved_text() == seed, "one Ctrl-U gives the text back"
