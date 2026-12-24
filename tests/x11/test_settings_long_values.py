"""A loader line of 2000 letters survives Project-Options, in the graphical editor.

Twin of tests/test_settings_long_values.py: one row, for the field's scrolling
and its End key on this road.  The wayland twin runs this same body.
"""
import pytest

LOADER = " ".join("-llib%04d" % i for i in range(200))          # 1999 letters


@pytest.fixture
def project_with_a_long_loader_line(tmp_path):
    prj = tmp_path / "p.prj"
    prj.write_text("#\n# xwpe - project-file: p.prj\nCMP=\tgcc\nCMPFLAGS=\t-g\nLDFLAGS=\t%s\n"
                   "EXENAME=\tp\nCMPSWTCH=\tgnu\n\nFILES=\tt.c \n" % LOADER)
    (tmp_path / "xwperc").write_text("[Programming]\nProject : p.prj\n")
    return prj


# @scenario SC-settings-long-06x
def test_a_letter_added_to_a_long_loader_line_is_all_that_changes(project_with_a_long_loader_line, xwpe):
    xwpe.menu("p", "o", delay=1.5)
    xwpe.key("alt+l", delay=0.6)
    xwpe.key("End", delay=0.6)
    xwpe.key("z", delay=0.6)
    xwpe.key("alt+s", delay=2.0)
    assert xwpe.proc.poll() is None, "xwpe died at Project-Options Save"
    saved = [line.split("=", 1)[1].strip() for line in project_with_a_long_loader_line.read_text().splitlines()
             if line.startswith("LDFLAGS=")]
    assert saved == [LOADER + "z"]
