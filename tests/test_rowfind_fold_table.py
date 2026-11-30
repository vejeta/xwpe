"""The case fold of Find (we_rowfind_fold.h) and the tool that writes it.

What the user gets behind each test: Find with "Case sensitive" off gives the
same hits on every system, because the fold is carried in the source and made
by one tool from the Unicode data.  If the committed table ever differs from
what the tool makes, or the tool accepts a fold that would make Find unsafe,
a row here is red.

The regeneration row needs the Unicode data of the SAME version as the header
(UnicodeData.txt in $UNICODE_DATA_DIR or /usr/share/unicode).  A host with
another version, or none, makes it SKIP and say both versions: an upgrade of
the system's data must never fail a build.
"""
import importlib.util
import os
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
TOOL = ROOT / "tools" / "gen-rowfind-fold.py"
HEADER = ROOT / "we_rowfind_fold.h"
OWNER_HEADER = ROOT / "we_rowfind.h"
DATA_DIR_ENV = "UNICODE_DATA_DIR"
DEFAULT_DATA_DIR = "/usr/share/unicode"
STANDIN_BASE = 0x10FE00

# Fields of a UnicodeData.txt line: the code point, a name, a category, the
# eight columns Find does not read, then the simple upper and lower case.
EMPTY_COLUMNS = ["0", "L", "", "", "", "", "N", "", ""]


def load_tool():
    """Import the generator from its path (its name has a hyphen)."""
    spec = importlib.util.spec_from_file_location("gen_rowfind_fold", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def data_line(cp, upper=None, lower=None):
    """One line of a UnicodeData.txt that says only what the tool reads."""
    cells = ["%04X" % cp, "X", "Lu"] + EMPTY_COLUMNS[:]
    cells += ["" if upper is None else "%04X" % upper,
              "" if lower is None else "%04X" % lower, ""]
    return ";".join(cells)


def write_data(path, lines):
    """Write a small UnicodeData.txt for the tool to read."""
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


class Done:
    """What a run of the generator left: its exit code and its message."""

    def __init__(self, returncode, stderr):
        self.returncode = returncode
        self.stderr = stderr


def run_tool(data, out, capsys, extra=()):
    """Run the generator's main() as the command line does."""
    capsys.readouterr()
    code = load_tool().main([str(data), "-o", str(out),
                             "--unicode-version", "0.0.0"] + list(extra))
    return Done(code, capsys.readouterr().err)


def header_version():
    """The Unicode version the committed header says it was made from."""
    text = HEADER.read_text(encoding="utf-8")
    return re.search(r'WPE_ROWFIND_FOLD_UNICODE_VERSION "([^"]+)"', text).group(1)


def system_data():
    """UnicodeData.txt of this host and its version, or (None, None)."""
    directory = Path(os.environ.get(DATA_DIR_ENV, DEFAULT_DATA_DIR))
    data = directory / "UnicodeData.txt"
    if not data.is_file():
        return None, None
    return data, load_tool().unicode_version_from(str(data))


def test_committed_header_is_what_the_tool_makes(tmp_path, capsys):
    data, version = system_data()
    if data is None:
        pytest.skip("no UnicodeData.txt (set %s); header is Unicode %s"
                    % (DATA_DIR_ENV, header_version()))
    if version != header_version():
        pytest.skip("this host has Unicode %s, the header is Unicode %s"
                    % (version, header_version()))
    out = tmp_path / "we_rowfind_fold.h"
    capsys.readouterr()
    code = load_tool().main([str(data), "-o", str(out)])
    assert code == 0, capsys.readouterr().err
    assert out.read_bytes() == HEADER.read_bytes()


def test_header_says_what_the_design_measured():
    text = HEADER.read_text(encoding="utf-8")
    assert "#define WPE_ROWFIND_FOLD_COUNT 1511\n" in text
    assert "#define WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING 38\n" in text
    assert re.search(r'INPUT_SHA256 "[0-9a-f]{64}"', text)


def test_tool_accepts_a_plain_pair(tmp_path, capsys):
    data = tmp_path / "UnicodeData.txt"
    write_data(data, [data_line(0x100, lower=0x101),
                      data_line(0x101, upper=0x100)])
    done = run_tool(data, tmp_path / "out.h", capsys)
    assert done.returncode == 0, done.stderr
    assert "{0x00100, 0x00101}" in (tmp_path / "out.h").read_text()


def test_tool_refuses_a_fold_that_is_not_idempotent(tmp_path, capsys):
    data = tmp_path / "UnicodeData.txt"
    write_data(data, [data_line(0x100, lower=0x101),
                      data_line(0x101, lower=0x102)])
    done = run_tool(data, tmp_path / "out.h", capsys)
    assert done.returncode == 1
    assert "not idempotent" in done.stderr
    assert not (tmp_path / "out.h").exists()


def test_tool_refuses_an_image_in_the_standin_range(tmp_path, capsys):
    data = tmp_path / "UnicodeData.txt"
    write_data(data, [data_line(0x100, lower=STANDIN_BASE + 1)])
    done = run_tool(data, tmp_path / "out.h", capsys)
    assert done.returncode == 1
    assert "stand-in range" in done.stderr


def test_tool_refuses_an_image_that_is_no_scalar(tmp_path, capsys):
    data = tmp_path / "UnicodeData.txt"
    write_data(data, [data_line(0x100, lower=0xD800)])
    done = run_tool(data, tmp_path / "out.h", capsys)
    assert done.returncode == 1
    assert "no scalar" in done.stderr


def test_tool_refuses_a_stand_in_with_a_case_mapping(tmp_path, capsys):
    data = tmp_path / "UnicodeData.txt"
    write_data(data, [data_line(STANDIN_BASE + 2, lower=0x101)])
    done = run_tool(data, tmp_path / "out.h", capsys)
    assert done.returncode == 1
    assert "stand-in range" in done.stderr


def test_a_case_class_with_two_images_is_refused():
    tool = load_tool()
    with pytest.raises(tool.Refused, match="2 images"):
        tool.check_one_image([0x100, 0x200], {}, {0x100: 0x101, 0x200: 0x201})


def test_dotted_and_dotless_i_stay_with_i(tmp_path):
    data, _ = system_data()
    if data is None:
        pytest.skip("no UnicodeData.txt (set %s)" % DATA_DIR_ENV)
    tool = load_tool()
    upper, lower = tool.read_mappings(str(data))
    for cp in (0x49, 0x130, 0x131):
        assert tool.fold_of(cp, upper, lower) == 0x69


def test_tool_reads_the_standin_range_from_the_owner_header():
    tool = load_tool()
    assert tool.standin_range_from(str(OWNER_HEADER))[0] == STANDIN_BASE
