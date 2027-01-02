# xwpe Test Suite

Automated terminal UI tests using [pyte](https://github.com/selectel/pyte)
(VT100 terminal emulator) and [pytest](https://pytest.org/).

## Running everything (recommended)

`tests/run-tests.sh` is the single entry point -- the local equivalent of
the Debian autopkgtest (the autopkgtest calls this same script):

```bash
./configure && make            # build xwpe first
tests/run-tests.sh             # EVERYTHING: C unit + pyte (./wpe) + X11 (./xwpe)
tests/run-tests.sh --asan      # build we-asan and run the pyte suite under it
tests/run-tests.sh --x11       # ONLY the headless X11 GUI suite (./xwpe)
tests/run-tests.sh --wayland   # ONLY the native Wayland GUI suite (./xwpe)
tests/run-tests.sh --help
```

The default run executes all three layers.  Its X11 step self-skips when the
headless X stack (see below) or Pillow is missing, so the default stays green
on a text-only buildd; `--x11` runs just that layer.

The python is `PY=/path/to/python` when set (it must import pyte and pytest,
or the run stops with status 2), else an existing `tests/.venv`, else a
system pyte/pytest (e.g. `python3-pyte`, `python3-pytest`).  With none of
these the run stops with status 2 and names the packages.  It reaches the
network only when you run it with `XWPE_TEST_BOOTSTRAP=1`, which creates
`tests/.venv` and installs pyte, pytest and hypothesis (and Pillow for
`--x11` and `--wayland`).  `--asan-build`, `--asan-units` and `--asan-check`
run no pytest and need no python.

## Dependencies (Debian/Ubuntu package names)

Building xwpe and the C unit tests (`make check`) needs the normal build
toolchain -- see the top-level README and `debian/control` Build-Depends.
The two functional layers add the following; a test for a tool that is
absent **skips** rather than fails, so you only need what you want to cover.

**pyte layer** (`./wpe`, ncurses):
- `python3-pyte`, `python3-pytest` -- else `run-tests.sh` stops, unless run
  with `XWPE_TEST_BOOTSTRAP=1`, which bootstraps a venv
- compilers/debuggers the F9 / Ctrl-F10 tests drive: `gcc`, `g++`,
  `gfortran`, `fp-compiler` (Pascal), `gdb`

**sanitizer runs** (`--asan`, `--asan-build`):
- `rsync`, plus the autotools this tree was bootstrapped with -- the sanitizer
  binary is built in `.asan-build/` from a copy of the sources, so `./we` stays
  the normal binary and the tree keeps working while the build runs

**X11 GUI layer** (`./xwpe`, Xft -- see the table below):
- `xvfb`, `xfonts-base`, `matchbox-window-manager`, `xdotool`, `x11-utils`,
  `imagemagick`, `python3-pil`

Install every test extra in one go:

```bash
sudo apt-get install -y \
  python3-pyte python3-pytest gcc g++ gfortran fp-compiler gdb \
  xvfb xfonts-base matchbox-window-manager xdotool x11-utils imagemagick python3-pil
```

On **macOS** (no apt) install the same coverage via Homebrew / coursier; a test
still **skips** when its tool is absent:

| Tool | Install (macOS) | Enables |
|------|-----------------|---------|
| clangd | `brew install llvm` (keg-only) | `test_lsp_clangd` + pyte clangd tests |
| gopls + go | `brew install gopls go` | `test_lsp_gopls` |
| rust-analyzer + rust | `brew install rust-analyzer rust` | `test_lsp_rust`, `test_dap_lldb` |
| pyright | `brew install pyright` | `test_lsp_python` |
| metals + scala-cli + JDK | `brew install coursier openjdk@21 && cs install metals scala-cli` | `test_lsp_scala`, `test_dap_scala` |
| dlv | `go install github.com/go-delve/delve/cmd/dlv@latest` | `test_dap_dlv` |

`gdb` is not practical on macOS, so `test_dap_gdb` **skips there by design** --
xwpe uses `lldb-dap` for Rust on macOS instead.  Scala tests pin the build JVM
(`//> using jvm temurin:21`) so a too-new system JDK does not break them.

### How a row says which tool it needs (`needs()`)

A row declares the host tools it needs and one resolver turns the declaration
into a skip.  `tests/host_tools.py` owns the declaration, and
`tests/conftest.py` is the only place that turns a `needs()` mark into a skip.
No row decides on its own whether a tool is usable.  The two helpers that skip
inside a running row, `require()` and `require_absent()` below, call
`pytest.skip` themselves.

```python
from host_tools import needs

pytestmark = needs("git")        # every row of the module

needs_gdb = needs("gcc", "gdb")  # a mark a row or a class carries

@needs("clangd")                 # one row
def test_the_diagnostics_arrive(tmp_path):
    ...
```

A tool is usable when it is on `PATH` **and** it runs.  `shutil.which` alone
takes a rustup shim, a macOS stub or a launcher with no toolchain behind it for
an installed tool, and the row then starts and fails with a toolchain error
instead of skipping.  `host_tools.PROBES` gives each tool whose version flag is
not `--version` its own (`javac -version`, `fpc -iV`), and a tool that starts a
server or a window when run bare is checked by presence alone.  One name may
list alternatives: `needs("pyright-langserver|pylsp")` is met when either is
usable.

`needs()` also declares a fact of the host that is not a program:
`needs("git", "fact:namespaces")`.  The facts a row may declare are the keys of
`host_tools.DECLARABLE` (`namespaces`: the editor's bubblewrap starts here;
`open-network`: pasta and ip are installed; `plain-userns`; `bind-mount`: a bind
mount made in own mounts (`unshare -Urm`) and a command run as the user afterwards;
`address-space-limit`: a limit set with setrlimit(RLIMIT_AS) is
enforced, measured by mapping past it; `ld-preload`: a program started with
`LD_PRELOAD` loads the library, measured with one that speaks when loaded (the
rows that put a library in front of the editor, as tests/x11/test_macos_resize.py
does, skip on macOS, whose loader asks for another variable); `sanitizers`: gcc
builds and runs a program with the address and undefined-behaviour checkers; `long-program-name`: the
system's cc writes a program named by 252 bytes; `one-name-disk`: the temporary folder's disk takes
two spellings of a name for one, as macOS does; `stub-host`; `file-holders`: /proc or
lsof can say which processes hold a file open; `read-count`: /proc/<pid>/io
counts the read calls of a process; `make-names-its-line`: make
writes `[Makefile:2: all]`, which GNU make 3.81 on macOS does not;
`gdb-kill-is-the-end`: gdb reports a SIGKILL at once as the program's end, which
FreeBSD's reports first as a stop; `gdb-safe-path`: gdb is 7.5 or later, which
OpenBSD's own 6.3 is not; `gdb-python`: gdb runs Python scripts, which NetBSD's
own does not; `gdb-gets-the-interrupt`: Pause sends the interrupt to gdb, where on
NetBSD the program is sent it; `qsort-nests`: two finishes or more lead out of a
large sort's comparator, where NetBSD's library needs one; `python-xlib`: the
system's own Python, /usr/bin/python3, loads python-xlib (`python3-xlib` on Debian),
which the stand-in programs of tests/x11/test_clipboard_incr.py need).  The
skip reads `fact:namespaces: this host gives no namespaces: <why>`, a job
switches a fact off with `XWPE_TEST_TOOLS_OFF=fact:namespaces`, and
`python3 tests/host_tools.py --facts` prints every fact of the machine.  A row
never asks the machine itself: `tests/check-host-assumptions.sh` names a skip
decided by hand (a helper such as `must_have_sandbox`), a read of the account,
of a user namespace switch or of `/etc/resolv.conf`, and a `fact:` the harness
supplies or only reports.  Code that builds something from the answer asks
`host_tools.fact_holds("namespaces")`, never to decide a skip.

The two skips both name the tool, and they say which of the two happened:

```
no gdb on this host                 it is missing, or on PATH and does not run
gdb: not exercised by this job      this job switched it off
```

**One owner of how long a wait lasts.** `XWPE_TEST_WAIT_SCALE` stretches every
wait, and it is read in one place (`gui_owner.wait_scale()`). A row gives
`wpe_driver.wait_screen(s, needle, seconds)` (or `wait_until`, or takes its end
from `wait_deadline(seconds)`) the seconds it needs on an idle machine and never
multiplies them itself: the owner does, so a mock reply delayed by
`5000 * WAIT_SCALE` ms is not waited for a flat 10 s. `tests/check-test-waits.sh`
fails on a file that reads the variable, runs a wait loop of its own, or hands
the owner a time it already stretched.

**Run one part of a long file** with `XWPE_TEST_ROWS_PART=K/N`: every Nth row
from the Kth on. The N parts together are the whole file, each row once. The BSD
job runs its longest file so, side by side with the others
(`contrib/bsd-test/rows-side-by-side.sh`).

**Switch a tool off on purpose** with `XWPE_TEST_TOOLS_OFF`, a blank-separated
list of names.  That is how a job keeps a slow or flaky server out, and how you
check that a row skips by name instead of failing:

```bash
XWPE_TEST_TOOLS_OFF=gdb tests/run-tests.sh
XWPE_TEST_TOOLS_OFF="gcc gdb" WPE_BIN=$PWD/wpe \
    tests/.venv/bin/python -m pytest -q tests/test_startplan_gdb_apart.py
```

A job that sets the variable gets it printed in the pytest header
(`host_tools.report_line()`, which returns nothing while every tool is on), and
the two macOS jobs also echo it in their own log.  So a run that stopped
exercising a capability says so where it can be read.  In the scenario harness
such a skip is the `NOT_EXERCISED` verdict, and the report fails on it: a
capability nobody checked never reads green.

Three more shapes live in `tests/host_tools.py`:

- `require("dlv")` skips the running row, for the few rows that learn their tool
  only while running (a tool chosen by a parameter or by a helper's argument).
- `require_absent("gdb")` skips the row when the tool **is** installed, for a row
  about the debugger the editor must name and cannot start.
- `usable(*tools)` answers a question about the host for a row that builds its
  own data from what is installed.  It never decides a skip.

The display gates of `tests/x11/conftest.py`, `tests/wayland/conftest.py` and
`tests/console/conftest.py` (Xvfb, weston, a window manager, qemu) are the one
named exception.  They decide once whether a whole graphical or console layer
can run at all, which is a layer gate and not the skip of a row.

**Function keys are not special on macOS in the harness.**  The harness writes
the bytes of every key into a pseudo-terminal.  No macOS keyboard layer sits
between it and the editor, so a row sends `F2` or `F9` exactly as on Linux.  The
top row belongs to the system on a real Mac (see
[docs/install/macos.md](../docs/install/macos.md)), and that is a fact about a
keyboard and a terminal emulator, not about the harness.  Do not route a
function key through a menu to work around it.  Checking the menu route as well
is fine, and `tests/test_macos_smoke.py` and `tests/test_esc_key.py` do: a row
that covers both also covers the way a user whose system keeps the top row
reaches the same action.  What is not fine is a row that means to press `F9` and
sends only menu strokes.

### Running chosen ids on the macOS workflow

macOS CI never runs on a push.  `.github/workflows/macos.yml` is
`workflow_dispatch` only, on the GitHub mirror, and one dispatch runs both
architectures (`macos-26` for Apple Silicon, `macos-26-intel` for Intel).  Its
`tests` input names the ids the UI step runs alone:

```bash
gh workflow run macos.yml --repo vejeta/xwpe
gh workflow run macos.yml --repo vejeta/xwpe -f tests=tests/test_modern_keys.py
gh workflow run macos.yml --repo vejeta/xwpe \
    -f tests='tests/test_modern_keys.py::test_the_key_reaches_its_action[F2] tests/test_esc_key.py'
```

**Write the ids without quotes.**  The quotes in the last example belong to your
shell, which strips them, and they protect the `[F2]` from your own glob.  The
step splits `$SELECTED_TESTS` on blanks under `set -f` and passes it to pytest
unquoted, so a `"` character that reaches the input becomes part of the id.
pytest then stops with `ERROR: file or directory not found: ...` or
`ERROR: not found: ...`, exits with status 4, no test runs, and the step fails.
Several ids go in one value, separated by spaces.

With the input set, that step runs the ids in one pass with full tracebacks and
no reruns, prints the facts of the runner the rows depend on first
(`getconf PATH_MAX /`, `getconf NAME_MAX /`, `infocmp -1 xterm-256color`,
`cc --version`), and unsets `XWPE_TEST_TOOLS_OFF`, so an id that needs `gdb`
runs.  The ids run in the `macos` job; the `assistant` job prints that they do
and exits.  Leave the input empty for the whole suite.

## X11 GUI tests (xwpe)

`pyte` emulates a VT100 text terminal, so it covers `wpe` (ncurses) but
**cannot** exercise `xwpe`'s real Xft rendering or its X11 keyboard/mouse
path.  The `tests/x11/` suite fills that gap by driving a real `xwpe` under a
headless X server and asserting on screenshots.

```bash
tests/run-tests.sh --x11                 # via the single entry point
# or directly:
XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/
```

Requirements (Debian package names) -- the suite **skips cleanly** if any are
absent, so the default `run-tests.sh` is unaffected on a headless buildd:

| Tool | Debian package | Why |
|------|----------------|-----|
| `Xvfb` | `xvfb` | headless X server |
| `matchbox-window-manager` | `matchbox-window-manager` | **required** WM -- see below |
| `xdotool` | `xdotool` | synthetic key/mouse (function keys by keycode -- see below) |
| `xwd` | `x11-utils` | capture the root window |
| `convert` | `imagemagick` | xwd -> PNG |
| Pillow | `python3-pil` | load PNG, assert on pixels |
| `xclip` (or `xsel`) | `xclip` | exercise `test_clipboard.py` (X selection owner) |
| libvterm | `libvterm-dev` (build-time) | exercise `test_user_screen.py` (Alt-F5) |

On **macOS** (XQuartz) the same coverage uses a different chain (no apt;
`matchbox-window-manager` is not packaged for Homebrew; ImageMagick 7
dropped both the legacy `convert` binary and its XWD decode delegate; `ldd`
does not exist).  `conftest.py` probes each side and picks the first one
that works -- the table below shows what to install for the macOS side; a
test that needs a missing tool **skips** rather than fails:

| Tool | Install (macOS) | Replaces (vs Debian) |
|------|-----------------|----------------------|
| `Xvfb`, `xwd`, `twm` | `brew install --cask xquartz` | XQuartz ships all three under `/opt/X11/bin` |
| `xdotool` | `brew install xdotool` | same name |
| `magick` + `xwdtopnm` | `brew install imagemagick netpbm` | replaces `convert` (IM7 has no XWD codec; netpbm bridges xwd -> ppm -> magick) |
| `xclip` | `brew install xclip` | same name (enables `test_clipboard.py`) |
| `libvterm` | `brew install libvterm` (build-time) | enables `test_user_screen.py` (Alt-F5) |
| Pillow | `pip install pillow` (or via `tests/.venv`) | replaces `python3-pil` |

A window manager is **not optional**: without one, `xwpe`'s X11 size handling
oscillates into an unrecoverable resize feedback loop under bare Xvfb (`xwpe`
never calls `XResizeWindow` itself -- a WM owns the geometry).  `matchbox`
maximises the single window and the loop never starts.  On macOS the fallback
is **`twm`** (shipped by XQuartz), launched with a minimal `RandomPlacement +
NoGrabServer + NoTitle` `twmrc` the fixture writes to `/tmp` -- twm has no
Alt-`<letter>` bindings in that config, so xwpe's menu hotkeys reach the
application unmodified.  The fixture also pins the xwpe window to `+0+0
1024x768` after launch via `xdotool windowmove`/`windowsize` so coordinate-
based pixel scans match across both window managers (matchbox honours the
geometry hint, twm's `RandomPlacement` offsets it).

matchbox is started with an **empty `-kbdconfig`** (`tests/x11/matchbox-kbdconfig`):
its default config grabs `<Alt>n` (next), `<Alt>p` (prev), `<Alt>c` (close),
`<Alt>d`, `<Alt>Tab` ... at the X root.  Those Alt-`<letter>` combos are
exactly the dialog/menu hotkeys `xwpe` uses, so the default config makes the WM
swallow them before they reach `xwpe` -- which looks like an "Alt-hotkey
broken" bug but is not.  The empty config binds nothing.

#### Function keys are injected by keycode (xdotool bug #491)

`xdotool key F3` does **not** reliably send a bare F3.  xdotool resolves a
keysym to a keycode *plus* the modifiers needed to reach the level that keysym
sits on, and on `xkeyboard-config` >= 2.46 that resolver is wrong for the
function-key rows (it picks a modifier-bearing mapping): the event arrives as
**Alt+F3** instead of F3.  See xdotool issue
[#491](https://github.com/jordansissel/xdotool/issues/491) and fix
[#493](https://github.com/jordansissel/xdotool/pull/493).

This bit xwpe specifically: `we_xterm.c` decodes Alt+F3 as `AF3` -- a *different*
key from `F3` -- so every bare/Ctrl function-key accelerator (Save F2, Open F3,
Find F4, Make F9, Run ^F9 ...) silently did nothing in the harness while
working fine for a human at a real keyboard.  Letter and Alt/Ctrl-`<letter>`
combos are unaffected (their level-1 mapping is explicit).

The fix lives in `conftest.py`: `session.key()` routes every token through
`_to_keycodes()`, which rewrites any `F<n>` token (bare or inside a combo like
`ctrl+F9`) to its raw X keycode -- read live from `xmodmap -pke` -- so xdotool
skips the broken resolver and the true function key reaches xwpe.  Tests just
write `xwpe.key("F2")` or `xwpe.key("ctrl+F9")` as usual.

#### Alt is forced to Mod1 (macOS / XQuartz)

The macOS `xwpe` build defaults the Alt modifier to **Mod4** (Cmd on real
XQuartz), but `xdotool` under `Xvfb` -- which the harness uses on every
platform -- delivers `Alt_L` on **Mod1**.  Without an override, `Alt+<letter>`
menu accelerators and `Alt+F5` (User Screen) reach the editor stripped of
their modifier, so `Alt+F5` looks like a bare `F5` (Zoom) and the test diff
matches the editor's syntax highlighting rather than the User Screen.  Each
xwpe fixture writes a per-session `~/.Xdefaults` containing
`xwpe.altMask: mod1` (read by `WeXterm.c::WpeXDefaults` when
`RESOURCE_MANAGER` is unset; the fixture sets `HOME=tmp_path`), which puts
the modifier back where xdotool emits it.  The override is a no-op on
Debian where Alt is already Mod1.  The editor now also finds Alt from the
server's modifier map; `tests/x11/test_alt_mask.py` runs without the
resource (`XWPE_TEST_ALT_RESOURCE` in the fixture's param, "" for none).

The X11 tests honour **`$XWPE_BIN`** (default `../xwpe`), mirroring `$WPE_BIN`.

## Native Wayland GUI tests (xwpe)

`xwpe` also has a native `wl_surface` backend (`we_wayland.c`) that runs on a
Wayland compositor with no X server.  The `tests/wayland/` suite is the Wayland
counterpart to `tests/x11/`: the same SCREENCELL grid and Cairo renderer, but
driven over `wl_keyboard`/`wl_pointer` instead of Xlib, so a regression in the
Wayland input/render path is caught.  It mirrors the X11 modules (a shared
`run_x11_module` helper runs the X11 test bodies under the Wayland fixture, so
the two cannot drift) and adds Wayland-specific tests: resize/relayout, a
`wl_pointer` scrollbar drag, and `wl_data_device` clipboard interop.

```bash
tests/run-tests.sh --wayland             # via the single entry point
# or directly:
XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/wayland/
```

Requirements (Debian package names) -- the suite **skips cleanly** if any are
absent:

| Tool | Debian package | Why |
|------|----------------|-----|
| `Xvfb` | `xvfb` | headless X server (weston takes its input from it) |
| `weston` | `weston` | a real Wayland compositor (x11-backend + kiosk-shell) |
| `xdotool` | `xdotool` | synthetic key/mouse (delivered to weston's X seat) |
| `wl-copy` / `wl-paste` | `wl-clipboard` | external clipboard interop in `test_clipboard.py` |
| Pillow | `python3-pil` | load the frame PPM dumps, assert on pixels |

The pipeline: `Xvfb` gives weston (its **x11-backend**) a seat whose
keyboard/pointer come from the X server, so `xdotool`'s XTEST events arrive as
`wl_keyboard`/`wl_pointer` events; `xwpe` mirrors each painted frame to a PPM
via `XWPE_WL_DUMP` (a race-free screenshot of the `wl_shm` buffer, since
weston-x11 renders through GL that `xwd` cannot read); Pillow asserts on it.
Most tests assert on the file written to disk (ground truth); a few assert on
the dumped pixels.  The suite honours **`$XWPE_BIN`** (default `../xwpe`).

### Running pytest directly

```bash
python3 -m venv tests/.venv
tests/.venv/bin/pip install pyte==0.8.1 pytest
tests/.venv/bin/python -m pytest -v tests/
```

The tests run the binary named by **`$WPE_BIN`** (default `../wpe`).  Point
it elsewhere to run the same scenarios against another build -- the
AddressSanitizer build, a valgrind wrapper, or an installed `/usr/bin/wpe`:

```bash
WPE_BIN=$PWD/we-asan tests/.venv/bin/python -m pytest -q tests/
```

### Memory-safety runs

A heap-buffer-overflow or use-after-free is silent on a normal build (the
process survives with corrupted memory), so the functional pyte assertions
cannot see it.  Run the suite under a sanitizer to catch that class -- this
is how the X11-repaint use-after-free and the Ctrl-K V block-move overflow
were found.  `tests/run-tests.sh --asan` does it for you; see HACKING.md
("Debugging crashes and memory bugs") for valgrind and the `we-asan` recipe.

### Parent against candidate (`tests/frames_compare.py`)

A change that must not alter what the editor draws is proved by identical
output.  Pixels depend on the installed fonts, so no frame is stored in the
repository: build the parent commit and the candidate on this host, then

```bash
tests/.venv/bin/python tests/frames_compare.py PARENT_BUILD CANDIDATE_BUILD \
    [--sessions x11,wayland,pyte] [--out DIR] [--keep]
```

A build is a folder with the built `xwpe` and `wpe` and the data files beside
them.  The script builds nothing.  It replays the same four steps (start, the
File menu, Escape, typed text) under each tree: on a private Xvfb with
matchbox (the editor's `XWPE_X_DUMP` frame), on a private weston (its
`XWPE_WL_DUMP` frame), and under a pty (pyte's screen text plus every cell's
colours).  A frame is taken only when it has stopped changing for a whole
quiet period, never after a fixed sleep, and a session whose menu step left
the frame as it was is refused, so two blank windows cannot compare equal.
The servers belong to the `gui_owner.py` owner and use displays of their own.

Exit 0 means every frame is byte-identical.  Exit 1 names the first differing
step with its first differing pixel or cell.  The frames and logs go to a
scratch folder, removed when every frame is identical unless `--keep` or
`--out DIR` was given; an `--out` inside the repository is refused.

## Maintainability (`tests/check-maintainability.sh`)

`make check` also runs `tests/check-maintainability.sh`, which measures the
preprocessed sources with the build's own flags (`tests/maintainability.py`).
It fails on a `f()` declaration, an `extern` of a header's symbol, or a
`getenv("XWPE_...")` outside its owners beyond the counts in
`tests/maintainability.allow` (counts only fall), and when the console mouse
symbols leave `we_term.c`.  A count above its line fails in every build; a
line above the measurement (stale) fails only in the reference configuration,
the `reference` line of the allow file, compared with the `built with:` words
of `we --version`.  Other builds compile less (`--without-x`, no assistant,
macOS, the BSDs), so there a stale line is reported and a line for a file of a
missing feature is reported as not built here.  The per-file and tree
ceilings are printed, not enforced yet.  `--selftest` plants one offence per
row; `--list` prints the allow lines, and the reference line, of this build.

## The scenario harness (`tests/harness/`)

Some areas of the editor are covered scenario by scenario instead of file by
file. Each area has a manifest, `tests/harness/<capability>/manifest.json`,
which names the test for every scenario id and the layer that test runs in. A
comment line above the test repeats the id, so `grep -rn '@scenario SC-' tests/`
finds them.

Run one area's scenarios and get a verdict per id:

```bash
PY=tests/.venv/bin/python tests/harness/run.sh dialog-engine ncurses
```

The verdicts land in `tests/harness/out/<capability>-<layer>-<timestamp>.json`
as `PASS`, `FAIL`, `BLOCKED`, `KNOWN`, `NOT_EXERCISED` or `MISSING`. A test that
did not run is `MISSING`. A skipped test counts as `FAIL` unless one of these
holds, and they are tried in this order: the manifest marks the scenario
`blocked` (then `BLOCKED`), its layer is `live` (also `BLOCKED`), the skip says
`not exercised by this job` (then `NOT_EXERCISED`, which is a job that switched
the row's tool off with `XWPE_TEST_TOOLS_OFF`, so the capability went unchecked
on purpose and not for want of a tool), the row declares a tool in `"needs"`
that the job installed (listed in `XWPE_TEST_TOOLS_EXPECTED`) and the skip
names it (then `FAIL`, "installed by this job but not usable": on that job the
tool is meant to be there), the manifest row carries `"known"` text that every
skip message contains (then `KNOWN`), or the manifest row lists the tools in
`"needs"` and every skip message of the test names one of them (then
`BLOCKED`). The `"needs"` check reads the `"needs"` field of the manifest row,
not the `needs()` mark of the test; `harness.py check` fails when a row's code
declares a tool its manifest row lacks, except the tools every host has (kind
`base` in `tests/ci-tools.txt`). The not-exercised check runs before them, so
a tool a job switched off is never read as a tool that is missing.

`"known"` records a row that does not run clean and is not waiting for a tool:
`INCOHERENCE: ...` for an incoherence (`wpe_driver.incoherence()`, an xfail that
only a failed assertion counts for; the junit type must be `pytest.xfail`, so a
row that did not run is not one), or the approval text of an unapproved golden
(a `pytest.skip`). A text the manifest does not declare is a `FAIL`. The report
prints each `KNOWN` scenario and its text on stderr.

A scenario several rows pin takes the worst of their verdicts, never the last
one listed. The exit status is non-zero if any scenario is not `PASS`,
`BLOCKED` or `KNOWN`, so a job that stops exercising a capability cannot read
green, and the script can still gate a build.

`tests/ci-tools.txt` records, per host tool a row needs, the Ubuntu package and
the kind (installed by the Linux job, a display layer's tool, on every host, on
the runner image, absent, or not a program). `tests/check-ci-tools.sh` keeps
it equal to the manifests' `"needs"` and to `.github/workflows/linux.yml` (the
apt-get list, the `locale-gen` of the German locale, and the job's
`XWPE_TEST_TOOLS_EXPECTED`). A display layer (`tests/x11`, `tests/wayland`)
whose tool is in that list and missing stops the session with exit status 6
instead of skipping the whole layer.

Layers `run.sh` runs: `ncurses`, `asan`, `x11`, `wayland`, `console`,
`c-unit`, `macos` and `macos-gui` (the last two are described in the section
"The macos and macos-gui layers" below). A manifest row may also say `config-file` (a pyte test that seeds
`xwperc` before launch) or `live` (a real provider, never a gate); the
`config-file` rows run with the `ncurses` and `asan` layers. Tests
that press a terminal function key run in `ncurses` with the rest: the hosted
CI runner's pseudo-terminal delivers both the SS3 and the CSI sequences
(measured 2026-10-19, twelve of thirteen such tests passed there and the
thirteenth fails for another reason), so the separate layer that once kept
them out of the gate is gone.

`tests/.venv/bin/python tests/harness/harness.py check` is the drift guard. It
reports a manifest id whose test no longer collects,
a `tests/**/test_ai_*.py` file that is in no manifest
and not listed in `tests/harness/UNMAPPED.txt`, and a scenario tag of a row
file (a Python row, a C unit or a shell checker) that no manifest claims and
whose file is not counted in `tests/harness/UNCLAIMED.txt`, where a count may
only fall.

One scenario id names one scenario of one capability. An id that two
capabilities hold is an error, with no allowance. Several rows may share an id
inside a capability when they are cases of one requirement (the same scenario
on another layer, or one case each of a list), and their texts may then differ.
A machine cannot tell that from the words, so the check counts, per capability,
the ids whose rows have different texts, against `tests/harness/SPLIT-TEXTS.txt`:
a count may only fall, and a line the tree no longer needs is a problem. A new
row that reuses an id takes the words of the oldest row, or a new id (in the
manifest and in the `@scenario` tag of its test) when it is another scenario.

Run it with the interpreter the
suite uses, because a `python3` without pyte collects nothing and every row then
reads as drift.

What gates a run. Every X11 row gates it. A Wayland row gates it only when it is
of the resize and relayout gates; any other Wayland row is shown: the gate prints
`SHOWN: <id>: FAIL (the plan shows this row, it does not gate the run on it)` and
the run stays green, so that a shared runner's timing cannot fail a run for a
layer that is not the one users depend on. The rule is `gates()` in
`tests/harness/suite_plan.py`; read the `SHOWN:` lines of a run, a red Wayland
row there is a real failure that does not turn the run red.

The asan layer (rows whose manifest `layer` is `asan`) runs on `wpe-asan` in the
four `asan-rows` jobs of `.github/workflows/linux.yml`. Each takes its share from
`python3 tests/harness/harness.py layer-nodes asan K 4`, which divides the rows of
the layer's files by the recorded seconds of each row, so a row added to the
layer runs by itself and the shares stay near the same time.

## The macos and macos-gui layers

Two layers of `tests/harness/run.sh` belong to the `macos-platform`
capability (`tests/harness/macos-platform/manifest.json`, one row per
scenario `SC-macos-01` to `SC-macos-29`). They run a standalone smoke script
in a subprocess, not pytest, because the pytest and pyte harness has a
macOS-only pty race. The script prints `[PASS]`, `[FAIL]` or `[SKIP]` and a
check name; `tests/harness/macos_junit.py` turns each line into a junit case
named by the check's text (lower case, other characters turned into one
hyphen) and the manifest row names the same case. A renamed check turns its
row MISSING.

| layer | command | hardware | script | rows |
|---|---|---|---|---|
| `ncurses`, `asan`, `x11`, `wayland`, `c-unit` | `tests/harness/run.sh macos-platform <layer>` | this Linux host | the pytest rows of `tests/test_macos_platform.py` and the others the manifest names | the rows that need no Mac (`SC-macos-03`, `06` to `11`, `14`, `15`, `18`, `26`) |
| `macos` | `tests/harness/run.sh macos-platform macos` | a Mac, terminal only, no XQuartz | `tests/test_macos_smoke.py` (or the script `MACOS_SMOKE` names) | `SC-macos-01` to `04`, `09`, `12`, `14`, `15` |
| `macos-gui` | `tests/harness/run.sh macos-platform macos-gui <variant>` | a Mac with a window server session | `tests/macos_gui_smoke.py <variant>` (or `MACOS_GUI_SMOKE`), against the `xwpe` named by `XWPE_BIN` | `SC-macos-28`, one row per variant |

The variant is `libx11-compat` (the shim build, configured with
`--with-libx11-compat`) or `xquartz` (the build against XQuartz). Each variant
is a separate run with its own `xwpe` and its own junit file, and a manifest
row says which variant it binds in its `variant` field: `libx11-compat` or
`xquartz` for one, `all` or `gui` for a row of every run. The rows
`SC-macos-13`, `17` and `19` to `25` are graphical rows of the shim build that
need a person, a display or a monitor setup: they stay `blocked` in the
manifest, with what was measured by hand and when, and no run marks one
passed. `SC-macos-13` and `19` have rows with a stand-in for the shim too,
which run on Xvfb here, as do `SC-macos-18` and `26` (variant `xquartz`).
`SC-macos-27` waits for an XQuartz run of the suite that passes. `SC-macos-05`, `16` and
`29` are documentation or process rows, read in review.

A skip is never a pass.

- On a host that is not Darwin both layers run no smoke. They write one
  skipped junit case for every row they would have run, each saying "needs a
  Darwin host", and the rows read `BLOCKED` (they declare `"needs":
  ["darwin"]`), never `PASS`.
- On a Mac a `[SKIP]` line from the smoke is a skipped case whose message does
  not name the host, so its row reads `FAIL`. A missing `xwpe` for a variant is
  a `FAIL` line.
- The graphical smoke types into the window through System Events
  (`osascript`), so the terminal that runs it needs Accessibility (System
  Settings > Privacy & Security); without it the line is a `[SKIP]` that
  says so. The XQuartz variant also needs `xdotool`, which gives the X window
  the keyboard (XQuartz shows its windows to no accessibility client). What
  the editor holds is read from its state dump (`XWPE_TEST_DUMP_FD`) and what
  it saved from the disk; `MACOS_GUI_SHOTS=<folder>` keeps a picture of each
  window for a report.
- A smoke that dies before its `totals:` line fails `SC-macos-14` (the smoke
  ran to completion) and leaves the checks it never printed `MISSING`.
- `tests/check-macos-layer.sh` (part of `make check`) proves the three cases
  above with scratch smokes, and that a planted `FAIL` line turns its row red.

### Runner contract

The Mac needs no Darwin-specific reader on the host side. A run writes, into
`$HARNESS_OUT` (default `tests/harness/out/`):

    macos-platform-macos-<stamp>.{xml,json,smoke.log}
    macos-platform-macos-gui-<variant>-<stamp>.{xml,json,smoke.log}

`.xml` is junit (classname `tests.test_macos_smoke` or
`tests.macos_gui_smoke`, case names as above, a graphical name ending in
`[<variant>]`), `.json` is the verdict object `harness.py report` printed, and
`.smoke.log` is the script's own output. To read the Mac's result anywhere:
copy the `.xml` files back and run

    tests/.venv/bin/python tests/harness/harness.py report macos-platform macos <file>.xml
    tests/.venv/bin/python tests/harness/harness.py report macos-platform macos-gui <x>.xml,<y>.xml

`report` takes several junit files, comma separated, so the two variants read
together. `--variant <name>` (anywhere on the line) limits a report to the rows
of that variant plus the rows of every variant; without it every row is read,
and a variant that was not run reads `MISSING`. `harness.py check` and the
spec drift tools read the manifests only, so they need nothing from Darwin.

## Test files

Coverage is being organised **one module per menu section** (`test_menu_<x>.py`
for wpe, `tests/x11/test_menu_<x>.py` where X11 rendering/input differs), built
on the shared `tests/wpe_driver.py` (a pyte `WpeSession` that seeds a file,
drives menus, saves, and reads back the file as ground truth).

**Incoherence flagging.**  Each test encodes the behaviour we believe *should*
hold.  When coverage turns up a behaviour that is wrong but not yet fixed, the
test is marked `@incoherence("...")` (from `wpe_driver`), which records it as an
xfail.  `pytest -rxX` then prints every `INCOHERENCE:` as a manual-review queue;
once the behaviour is fixed the test flips to XPASS and the marker is removed.

**Shortcut double-coverage (#159).**  Each menu item is exercised BOTH through
the menu and through its advertised keyboard accelerator -- a separate decode
path (`e_prog_switch` / `e_tst_dfkt` for the terminal, `we_xterm.c` for X11)
where mapping bugs hide (an item can work from the menu while its accelerator is
dead).  `test_*_via_<key>` / `test_chord_*` functions cover Save F2, Open F3, Find F4,
Make F9, Run ^F9/Alt-U, Help F1, Cut/Copy/Paste/Undo/Redo, Show Buffer Alt-Y,
Go to Line (Search menu), Toggle Breakpoint ^G B, Zoom/Next/List/Close, and the WordStar
Block chords ^K X/^K Y/^K I/^K U.  Function-key accelerators work in the X11
suite only because of the keycode injection above (xdotool #491).

The System (#), Options and Project menus carry NO advertised accelerators in
`we_menue.c` (every item is reachable by the menu only -- there is no key hint
in any label and no global key binding for their handlers), so there is no
shortcut path to double-cover there; they are exercised through the menu alone.

Menu sections (`test_menu_<x>.py`, Alt-`<x>`) -- one per environment:
- `test_menu_edit.py` (wpe) + `x11/test_menu_edit.py` (xwpe) -- Edit (Alt-E):
  Cut, Copy/Paste, Cut+Paste round trip, Undo, Redo -- asserted on the saved
  file.  Run in BOTH front-ends because the X11 key/menu path decodes input
  separately, so behaviour can diverge (as the keyboard ^K B bug showed)
- `test_menu_search.py` (wpe) + `x11/test_menu_search.py` (xwpe) -- Search
  (Alt-S): Go to Line, Find (cursor move verified by typing a marker), and
  Replace + Change All (Alt-N / Alt-P / Alt-A choreography).  Both front-ends
  pass identically.  (While writing this the X11 run first looked like an
  Alt-hotkey divergence; it was matchbox grabbing `<Alt>n/p` -- see the
  matchbox-kbdconfig note below.  xwpe was correct.)
- `test_menu_file.py` (wpe) + `x11/test_menu_file.py` (xwpe) -- File (Alt-F):
  Save and Save aLl persist an edit; Save As drives the File-Manager dialog
  (type a Name, Alt-S) and writes a new file; New opens a fresh buffer
  (verified by typing into it and Saving As).  Both front-ends pass
- `test_menu_system.py` (wpe) + `x11/test_menu_system.py` (xwpe) -- System
  (Alt-#): About WE shows the program name + authors, System Info reports the
  current file, Clear Desktop closes the window.  wpe checks the rendered
  screen; xwpe checks a screenshot diff (a dialog appeared).  The '#' menu has
  no Alt-letter, so the X11 twin opens it with xwpe's ESC meta-prefix
  (`esc_menu`) -- the X11 equivalent of the terminal's Alt encoding
- `test_menu_help.py` (wpe) + `x11/test_menu_help.py` (xwpe) -- Help (Alt-H):
  Editor opens the manual viewer, Topic Search opens a prompt

Rendering / input:
- `test_utf8_border.py` -- UTF-8 display, border alignment, emoji/wide chars
  (also provides the shared SafeScreen helper)
- `test_scrollbar.py` -- scrollbar during scroll, end-of-file, PageDown/PageUp
- `test_dialog_resize.py` -- dialog redraw across terminal resize
- `test_compile.py` -- F9 compile cycle, error navigation, menu close, popup cleanup
- `test_esc_key.py` -- a lone Esc registers on the first press; Alt-<key> still
  opens menus (#141)
- `test_mouse_tracking.py` -- xterm motion tracking re-armed (in order) after an
  F9 compile, so window drag/resize keeps working
- `test_maxcol_paste.py` -- small Max Columns + cut/paste/typing does not crash
  (Payne-era #87, fixed by the SCREENCELL migration)
- `test_user_screen.py` -- the Borland "User Screen" (Alt-F5): after a Ctrl-F9
  Run it replays the program's COMPUTED output full-screen with a return prompt,
  and a key returns to the editor.  Locks in the console input path (Ctrl-F9 Run
  and the Alt-F5 shortcut via the Esc meta prefix)

Borland-style project management:
- `test_project_windows.py` -- picker/project window titles, white-on-white
  guard (fg!=bg), compact status bar, "No project open" guard, New vs Open
  Project, Delete of the last member, long-LIBNAME overflow guard
- `test_project_persist.py` -- a file added to a project is written to the .prj
  immediately (not only on window close)

Window backing-store (PIC view) double-free guards:
- `test_window_views.py` -- the three bulk view-release paths
  (open project + F9, Window > Tile, Window > Cascade, and them repeated)
  stay alive; a double-free aborts with SIGABRT.  Guards the e_free_view()
  helper introduced with the 1.6.3 leak fix

Window menu (Alt-W) operations:
- `test_window_menu.py` (wpe) + `x11/test_menu_window.py` (xwpe) -- Zoom
  maximises the active window, Next cycles the active window, Close closes the
  active window, List All opens the "Windows" chooser; the X11 twin also covers
  Tile and Cascade via screenshot diffs (a second window is opened first)

Block menu (Alt-B) operations:
- `test_block.py` -- Mark Whole + Delete empties the buffer, Move to
  Right/Left indents/unindents the block, indent+unindent round-trips.
  Asserts on the saved file (ground truth), not the live screen.  Each is
  driven BOTH through the Alt-B menu and through the WordStar `^K` chord
  (`^K X` Mark Whole, `^K Y` Delete, `^K I`/`^K U` indent/unindent) -- the #159
  double-coverage, since the chord is a separate decode from the menu
- `test_block_asan.py` -- block Copy/Move under AddressSanitizer: asserts
  the `we-asan` build produces no ASan report (a heap-buffer-overflow is
  silent on the normal build, so it needs a sanitizer).  Skips if `we-asan`
  is not built.  Guards the Ctrl-K V line-buffer overflow fix

X11 GUI tests (xwpe under Xvfb, `tests/x11/`):
- `conftest.py` -- Xvfb + matchbox + xwpe session fixtures, xdotool input
  helpers (`key`/`type`/`click`/`drag`/`wheel` -- function keys injected by
  keycode, see above), and a Pillow screenshot helper
- `test_mouse_scroll.py` -- real mouse scrolling: the wheel (button 4/5 ->
  WPE_SCROLL_UP/DOWN) and the fluid scrollbar-thumb DRAG, vertical and
  horizontal (e_scroll_drag_v/h -- the X11 button/motion path).  The drag pulls
  the cursor into the new viewport, so a typed marker lands far down / far right
  -- ground truth stronger than a screenshot diff.  Exercises the code guarded
  for --without-x
- `test_mouse_menu.py` -- mouse menu access: clicking a menu-bar label drops
  its menu (Escape closes it), and clicking a dropdown item invokes it
  (File > New opens a buffer) -- the e_mouse menu-bar hit path, not Alt-key
- `test_editor_options.py` -- the Options > Editor dialog opens, and toggling
  a checkbox (Alt-K) renders a visible `[X]` mark that clears on a second
  toggle.  Guards the X11-only regression where NEWSTYLE drew check/radio
  marks as a near-invisible 3D bevel, so Space/mouse/Alt-K appeared to do
  nothing in xwpe (the value flipped but nothing was drawn)
- `test_block_marking.py` -- Begin Mark (^K B) honours the "WordStar block"
  mode: modern (default) clears the previous block on re-mark, WordStar keeps
  the end marker so a block stays highlighted.  Guards the regression where
  the keyboard ^K B bypassed e_blck_begin, so the mode flag had no effect and
  both modes behaved identically.  Also the #159 chord twins (`^K X` + `^K Y`
  Delete, `^K X` + `^K I` indent) asserted on the saved file in the X11 path

C-source tests built by `make check`:
- `test_checkheader.c`, `test_syntax_def.c`
- `test_fdloop.c` -- the fd loop, its timers, `wpe_fd_readable_now` and
  `wpe_fd_wait_for`.
- `check-one-owner.sh` (a `TESTS` script, not a C program) -- the editor has
  one owner of input and of waiting.  It reads the undefined symbols of the
  editor's own objects with `$(NM)` (found by `configure`) and fails when code
  outside `we_fdloop.o` calls `poll`, `select`, `usleep` or the like, outside
  `we_term.o` calls `getch`, outside `we_xterm.o` reads X events, outside
  `we_wayland.o` dispatches Wayland events; a source scan adds fd 0 and the
  display's key slots (`e_u_key_take`, the key taken without waiting, is
  read only by the displays and the screen owner's hook in `we_edit.c`); a
  "screen" section counts the key loops that still read `e_getch` outside
  the screen owner's bracket.  The offenders still to go are in
  `tests/one-owner.allow` (`object symbol count pass`; the count may only
  fall and a line that matches nothing fails).  `tests/check-one-owner.sh
  --strict` ignores that file except its `keep` lines (the two permanent
  exceptions, neither of which reads) and is expected to fail until the last pass;
  `--list` prints what it finds.  It fails, rather than passes, when it
  cannot see `poll` in `we_fdloop.o` or `wgetch` in `we_term.o` (LTO objects,
  a wrong `nm`).

## What the tests verify

- Right border aligned on all lines regardless of UTF-8 content
- Accented characters (Latin, Cyrillic) display correctly
- No @C@3 escaping or M-C garbling
- No null byte gaps in visible area
- Emoji and CJK wide characters don't break borders
- Borders present after PageDown, PageUp, and at end of file
- No stale content after scrolling
- Terminal resize produces visible content
- File opens and content is displayed
- F9 compiles a valid C program (creates .o and .e files)
- F9 on invalid code shows errors in Messages window
- Alt-T navigates to the error location
- Compile popup dismissed cleanly (no artefacts)
- Menus (Run, Debug, Options) open and close without display corruption
- Multiple menu open/close cycles cause no progressive degradation
- Compile then menu open/close leaves editor intact

## Writing tests: pyte harness gotchas

Hard-won facts about driving `wpe`/`xwpe` headlessly. Read these before adding
or debugging a pyte test -- they are easy to relearn the slow way.

- **Use `SafeScreen` (from `test_utf8_border.py`), never a bare `pyte.Screen`.**
  xwpe emits margin / private-mode escapes that crash stock pyte
  (`Screen.set_margins() got an unexpected keyword argument 'private'`). The
  `_Wpe` helper in `test_lsp_menu.py` already wraps `SafeScreen`.

- **The binary is `../wpe`** (a symlink to `we`, the X11 build); run with no
  `DISPLAY` in a pty and it falls back to ncurses. `make` rebuilds it. Rebuild
  before re-running or you are testing a stale binary -- a very common time sink.

- **Key encodings.** Alt-`x` = `"\033x"`. Editor cursor keys accept the normal
  `"\033[B"` / `"\033[C"`. Function keys use the application form: **F2 (Save) =
  `"\033OQ"`** (see `test_menu_file.py`). Esc may need repeating on the console.

- **After an action that rewrites the buffer, verify on DISK, not the screen.**
  When an action closes a modal/picker and rebuilds the buffer, the headless
  screen capture is unreliable (the picker-close + window relayout can leave a
  transitional frame; the editor window may even look collapsed to one row).
  Press F2 (`"\033OQ"`) to save and read the file back from the workdir -- the
  saved buffer is solid even when the screen looks wrong.

- **`e_opt_kst` radio dialogs (the LSP picker, Options groups) ARE driven to a
  NON-default entry by keyboard from a headless pty.** The arrows used to be
  lost in a modal dialog (the raw `ESC [ B` slipped through ncurses
  un-assembled and was read as an Alt combo); `e_t_csi_key` in `we_term.c`
  decodes them now, see `tests/docs/picker-keyboard-investigation.md`. The
  reliable sequences: Tab to the group, Down/Up (`"\033[B"` / `"\033[A"`) to
  the option, then Space to select it (focus stays) or Enter, which selects
  the focused option AND confirms the dialog; for a checkbox, Space toggles
  and Enter confirms. Focus is reverse video, invisible in pyte's plain
  `.display`, so do not assert on it: assert the outcome on the trace
  (`XWPE_AI_TRACE`, the `options backend=...` line) or on disk, as
  `test_ai_options.py::test_ai_options_keyboard_navigation` does. A radio
  can still be pre-set through `xwperc` (the config-file route) when a test
  needs a non-default starting state rather than a keyboard move.

- **Live-Metals tests cost ~3 min each** (cold JVM index ~150 s) and must pin
  the toolchain: a `project.scala` with `//> using jvm temurin:21` (newer JDKs
  crash the Scala 3 presentation compiler). Gate them with
  `@pytest.mark.skipif(shutil.which("metals") is None ...)`.

- **Trace the LSP wire** with `env XWPE_LSP_TRACE=/path/to/log` -- every
  JSON-RPC SEND/RESP is appended, which is the fastest way to answer "did the
  request fire and what did the server return?".

- **A terminal resize only reaches wpe through its controlling tty.** The
  kernel raises `SIGWINCH` from `TIOCSWINSZ` towards the foreground process
  group of the pty's *controlling* terminal; a child that merely `setsid()`s
  has none and never hears about the resize (ncurses then never produces
  `KEY_RESIZE`, and the editor never relayouts). `WpeSession` therefore makes
  the child adopt the pty with `TIOCSCTTY` right after `setsid()`
  (`adopt_pty_as_controlling_tty`). A hand-rolled spawn with
  `preexec_fn=os.setsid` alone will pass every resize test without any resize
  happening -- that is how `test_resize_ncurses.py` and
  `test_dialog_resize.py` stayed green for months while asserting nothing.

- **Never put `LINES` / `COLUMNS` in the child's environment.** ncurses
  prefers them over the pty size (`use_env(TRUE)` is the default) for the
  initial screen AND for every relayout, so with them set a resize re-lays-out
  to the OLD size. The driver sizes the pty with `TIOCSWINSZ` before the spawn
  (the slave inherits it) and strips both variables from the environment,
  including from `env_extra`.

- **`WpeSession.resize(cols, rows)` is the one sanctioned way to drive
  `KEY_RESIZE`.** It sets the pty size (which is the `SIGWINCH`), resizes the
  pyte screen and drains the repaint. Do not add an `os.kill(pid, SIGWINCH)`
  on top: the ioctl already raised one, and a second `KEY_RESIZE` doubles the
  relayout, which hides ordering bugs. A resize test must assert something
  that is only true after the relayout (the status line on the new last row,
  a frame corner on the new last column, a dialog re-centred), never just
  `alive()`; prove it fails against a build whose `KEY_RESIZE` case is a
  no-op before trusting it.

- **Ask the system how long a path it holds.** `procinfo.path_max(base)` is
  4096 on Linux and 1024 on macOS and the BSDs, so a folder that is deep on one
  host is refused by `os.makedirs` on another before the row reaches the editor.
  `tests/deep_folder.py` owns "a folder of a given length":
  `folder_of_length(base, total)` makes it, `held(base, total)` skips the row by
  name where this system holds no path that long, `over_the_limit(base)` is a
  length this system refuses, and `as_deep_as_allowed(base, wanted)` and
  `under_the_limit(base, room)` give a row that only needs "far over an old,
  smaller buffer" the deepest folder this host can make. A row about the
  editor's own old cut at N bytes calls `held()` first, because a system that
  holds no path of N+1 bytes cannot have the defect. Do not write a byte count
  of your own and do not `os.makedirs` a `"d" * N` path.

- **A pty is not called `/dev/pts/N` everywhere.** `procinfo.is_pty_path(path)`
  knows each system's slave names: `/dev/pts/N` on Linux and FreeBSD,
  `/dev/ttysNNN` on macOS, `/dev/tty[p-z]N` and `/dev/tty[PQRT]N` on NetBSD and
  OpenBSD. The `S` is left out on purpose, so `/dev/ttyS0`, a serial line, is
  not taken for a pty. A row that shows a program was given a terminal of its
  own asks it of the name the editor passed, instead of comparing that name
  with a literal.

- **`/proc` is Linux's.** Read a child through `procinfo`:
  `open_descriptors(pid)` (the `/proc` table, else `lsof -p`, else the BSDs'
  `fstat -p`, else `None`, and the row then skips "needs a descriptor table:
  /proc, lsof or fstat"), `cpu_seconds(pid)`, `run_state(pid)`,
  `command_run(pid)`, and `sigstate_program(tmp_path)` for the signals a child
  ignores or blocks. The `sigstate` helper asks `sigaction` and `sigprocmask`
  and prints `IGNORED:` and `BLOCKED:` lines of names; the `SigIgn` line of
  `/proc/<pid>/status` exists on Linux only.

- **A zombie is not alive, and `kill(pid, 0)` finds it.** A row that asks
  whether a process has ended or has been reaped reads the process table, in
  one owner per language: `tests/child_state.h` in C (`child_ended`,
  `child_reaped`, and `child_watch` to record the start time at first sight, so
  a reused pid is told apart; `/proc` on Linux, `sysctl` `KERN_PROC` on FreeBSD
  and OpenBSD, `KERN_PROC2` on NetBSD, and it never waits, so it cannot take
  the status of a child the editor is meant to reap) and
  `gui_owner.process_running` / `group_running` in Python. A system with no
  reader answers `CHILD_UNKNOWN` and the row says SKIP by the system's name.
  `tests/check-child-state.sh` fails a test that calls `kill` or `killpg` with
  the signal 0 outside them; `test_child_state` is the canary that makes a
  child run, end unwaited, and be waited for, on every system.

- **A freed inode number is given back per kind, per system.** FreeBSD soft
  updates gave a file's number back 20 times in 20 and a link's or folder's 0
  in 20. A reuse row asks `tests/seen_rows.h` (`seen_rows_reuse_or_skip`): it
  walks first, and only after a missed walk probes the file system with the
  same kind of object, then prints SKIP with what was measured, or FAIL.
  `XWPE_TEST_REUSE_PROBE=never:link,gives:file` plays the probe's answer for a
  kind; `tests/check-seen-rows.sh` fails a row that decides on its own.

- **One terminfo database for the editor and for the row.** macOS has two:
  Homebrew's ncurses carries its own, newer entries than the system's, so a row
  that compares what the editor wrote with the host's `tput` compares two
  databases and fails on neither of them. `tests/terminfo.py` gives the row one
  database: `private_database(tmp_path)` copies the host's entry with `infocmp`
  and compiles it with `tic` into the row's folder, `environment(database)` is
  the `env_extra` that makes the editor read it, and
  `string(cap, database=database)` asks the same one for the bytes to compare
  with. `has_entry(term)` asks first for a terminal the host may not know, and
  the row then skips "no rxvt-unicode terminfo entry here".

- **Make `openpty` fail on purpose.** `XWPE_TEST_FAULT=openpty:1` makes the
  editor's one `openpty` return `ENOENT`, so a row shows what the user sees when
  the system has no terminal to give a program: the output still reaches
  Messages and the exit code is still reported. It is a row of the test seam
  owner (`we_testseam.h`, honoured only with the guard the harness sets), read
  in the child owner (`we_child.c`), and it behaves the same on every system, so
  no row needs `LD_PRELOAD`, a `DYLD_` interposition section, or a library built
  for the occasion. `NO_PTY_ENV` in `tests/test_short_commands.py` is the
  environment to pass.

- **Every step a test makes fail is a row of the seam owner.** The former
  `XWPE_TEST_FAIL` words (`openpty`, `contain-wrapper`, `fileop-*`, `restore`,
  `seen-no-birth`, `no-passwd-home`, `ai-*` and the rest) are rows of
  `WPE_TEST_FAULTS` in `we_testseam.h`, armed as `XWPE_TEST_FAULT=<word>:1`, several
  at once separated by commas, and only when the harness also sets
  `XWPE_TEST_SEAMS=1`. No product source reads a fault from the environment
  itself (`tests/check-test-seams.sh`, rule 7), so a copy of an old variable in a
  user's shell changes nothing. A C unit test arms them with
  `wpe_test_seams_begin_from` (see `tests/seam_arm.h`).
