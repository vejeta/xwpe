#!/bin/sh
# run-tests.sh -- run the xwpe test suite (the local equivalent of the
# Debian autopkgtest).  The Debian autopkgtest is expected to call this same
# script, so the scenarios stay in one place; on the Debian side only the
# test Depends need maintaining.
#
# Usage:
#   tests/run-tests.sh            # C unit + pyte (./wpe) + X11 GUI (./xwpe)
#   tests/run-tests.sh --asan     # build we-asan and run the pyte suite under it
#   tests/run-tests.sh --x11      # ONLY the headless X11 GUI suite (./xwpe)
#   tests/run-tests.sh --wayland  # ONLY the native Wayland GUI suite (./xwpe)
#   tests/run-tests.sh --help
#
# The default run executes everything; its X11 step self-skips when the
# headless X stack is absent, so it stays green on a text-only buildd.
#
# The pyte tests honour $WPE_BIN (default ../wpe), so the same scenarios run
# against the in-tree binary, a sanitizer build, or an installed /usr/bin/wpe.
# The X11 GUI tests honour $XWPE_BIN (default ../xwpe).
#
# Whatever binary runs, its NAME must begin with "wpe": the editor turns its
# programming layer (the Run, Debug and AI menus, Alt-A) on only when the name
# it was started under does, so a build started as "we" or "we-asan" is a
# plain text editor and every programming-mode scenario fails for a reason
# that has nothing to do with the code under test.  The sanitizer build is
# therefore started through the wpe-asan link, never as we-asan.
#
# pyte/pytest: the interpreter is chosen in this order, and nothing is ever
# downloaded unless you ask for it.
#   1. PY=/path/to/python in the environment, used as is.  It must import
#      pyte and pytest; if it does not the run stops with status 2.  An
#      explicit PY is never replaced and never bootstrapped over.
#   2. an existing tests/.venv whose python imports pyte and pytest.
#   3. the system python3 when it imports them (python3-pyte, python3-pytest,
#      e.g. in a Debian autopkgtest with no network).
#   4. XWPE_TEST_BOOTSTRAP=1: create tests/.venv and pip install pyte, pytest
#      and hypothesis into it (and Pillow for --x11/--wayland).  This is the
#      only path that reaches the network.
#   5. otherwise the run stops with status 2 and says what to install.
# The modes that only build a binary or run C units (--asan-build,
# --asan-units, --asan-check) never run pytest and choose no interpreter.
#
# The --x11 suite additionally needs a headless X stack -- on Debian:
#   xvfb matchbox-window-manager xdotool x11-utils imagemagick python3-pil
# A window manager (matchbox) is REQUIRED: without one, xwpe's X11 size
# handling oscillates into a resize feedback loop under bare Xvfb.  The suite
# skips cleanly (not fails) if any of these are absent.
set -e

here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/.." && pwd)
cd "$top"

# --- sanitizer build directory -----------------------------------------------
# The sanitizer binary is built in a directory of its own and copied back as
# ./we-asan.  Building it here would need a make clean and two full makes in
# this tree, and for the minutes that takes ./we and its links ./wpe and ./xwpe
# are missing or hold a sanitizer build: a test run, a make or a second harness
# sharing the tree then fails for a reason that has nothing to do with the code
# under test.
asan_src="$top/.asan-build"
# asan_skip - the paths the copy leaves out.  The binary build needs no tests;
# the full check run (--asan-check) needs them, so it empties the tests part.
asan_skip='^(tests/|docs/demos/)'

# asan_tree_configure_args - the configure options this tree was configured
# with.  The sanitizer binary carries the same features as the tree it tests,
# or a scenario fails because a feature was configured out of it.
asan_tree_configure_args() {
  "$top/config.status" --config
}

# asan_dir_configure_args - the options the build directory was configured with,
# empty when it has not been configured yet.
asan_dir_configure_args() {
  if [ -x "$asan_src/config.status" ]; then
    "$asan_src/config.status" --config
  fi
}

# asan_source_list - the files configure and make read: every tracked file plus
# the untracked ones git does not ignore, minus the test suite and the recorded
# demos.  git already tells a source from a build product, so this list keeps
# working when a source file is added or a new artifact starts being generated,
# which a hand-written list of things to leave out does not.
asan_source_list() {
  if git -C "$top" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    git -C "$top" ls-files -c -o --exclude-standard |
      grep -v -E "$asan_skip"
    return
  fi
  # An unpacked release tarball has no git: list what configure and make read
  # by name, leaving out the build products this tree may already hold.
  (cd "$top" && find . -path ./.asan-build -prune -o -path ./tests -prune \
     -o -path ./docs/demos -prune -o -type f \
     ! -name '*.o' ! -name 'we' ! -name 'we-asan' ! -name 'xwpe-contain' \
     ! -name 'xwpe-contain-asan' ! -name 'config.status' \
     ! -name 'config.log' ! -name 'Makefile' -print | sed -n 's|^\./||p')
}

# asan_copy_sources - refresh the build directory with the sources as they are
# now, uncommitted edits included: the sanitizer tests this tree, not the last
# commit.  Into a directory that has been built, only a file whose text changed
# is written, and it takes the time of the copy: an edit saved while the last
# build compiled is older than that build's object, and with its own time make
# would leave the old object in the binary.  The first copy keeps the times, so
# that a release tarball's configure stays newer than its configure.ac.
asan_copy_sources() {
  mkdir -p "$asan_src"
  asan_copy_how=--times
  if [ -f "$asan_src/configure" ]; then
    asan_copy_how='--no-times --checksum'
  fi
  # shellcheck disable=SC2086 # two options, two words
  asan_source_list | rsync -a $asan_copy_how --files-from=- "$top/" "$asan_src/"
}

# asan_bootstrap - (re)generate the build system in the build directory.
# The build system there is regenerated whenever configure.ac or any
# Makefile.am in .asan-build is newer than .asan-build/configure, or when
# build-aux/config.guess is missing there: make's own rules re-run automake
# on such a change, and they need that file, so without this the sanitizer
# build breaks and nobody notices.  After the regeneration asan_configure
# runs configure again, so the person running the suite gets a build that
# matches the sources.
asan_bootstrap() {
  asan_reconfigure=0
  if [ ! -x "$asan_src/configure" ] ||
     [ ! -f "$asan_src/build-aux/config.guess" ]; then
    asan_reconfigure=1
  elif find "$asan_src" \( -name 'Makefile.am' -o -name 'configure.ac' \) \
         -newer "$asan_src/configure" -print | grep -q .; then
    asan_reconfigure=1
  else
    return 0
  fi
  (cd "$asan_src" && autoreconf -fi >/dev/null)
}

# asan_configure - configure the build directory with this tree's options.
# Skipped when it already carries them and the build system was not
# regenerated: running the checks again costs more than the incremental
# compile that follows.
asan_configure() {
  tree_args=$(asan_tree_configure_args)
  if [ "$asan_reconfigure" = 0 ] &&
     [ "$tree_args" = "$(asan_dir_configure_args)" ]; then
    return 0
  fi
  (cd "$asan_src" && eval "set -- $tree_args" && ./configure "$@" >/dev/null)
}

# build_asan_binary - build ./we-asan from the current sources and expose it as
# ./wpe-asan, the name that turns programming mode on (see the header).  The
# build happens in .asan-build and only ./we-asan is written back here, so this
# tree stays usable, ./we included, for the whole of it.  The build directory is
# kept between runs, so a tree that changed since the last copy costs a partial
# rebuild and not a full one: a stale we-asan tests the editor as it was, and
# the scenario harness calls this whenever a source file is newer than it.
# Undefined behaviour is checked beside addresses and ends the editor, as it
# ends a unit in asan_check: gcc's checker only prints its finding, to the
# terminal the editor paints, where no row would ever see it.  The object of
# tests/sanitizer_defaults.c, linked in, writes it beside the address reports.
# Objects of a build with other flags are cleaned first: make does not know that
# its flags changed.
# Returns 0 on success. On failure: prints the failing step to stderr, does not
# copy we-asan nor touch the wpe-asan/xwpe-asan links, returns non-zero.
build_asan_binary() {
  echo "== building we-asan =="
  if [ ! -x "$top/config.status" ]; then
    echo "run-tests.sh: this tree is not configured, so its options are unknown;" \
         "run ./configure here first" >&2
    return 1
  fi
  asan_copy_sources
  asan_bootstrap || { echo "run-tests.sh: asan_bootstrap failed" >&2; return 1; }
  asan_configure || { echo "run-tests.sh: asan_configure failed" >&2; return 1; }
  build_flags="-fsanitize=address,undefined -fno-sanitize-recover=undefined -g -O1 -fno-omit-frame-pointer"
  # The sandbox helper is found by name beside the editor, where the plain
  # build's helper lies: the sanitized editor looks for a name of its own.
  build_flags="$build_flags -DWPE_CONTAIN_HELPER_NAME=\\\"xwpe-contain-asan\\\""
  if [ "$(cat "$asan_src/build-flags" 2>/dev/null)" != "$build_flags" ]; then
    (cd "$asan_src" && make clean >/dev/null 2>&1) || :
    printf '%s\n' "$build_flags" > "$asan_src/build-flags"
  fi
  (cd "$asan_src" &&
   ${CC:-cc} -std=gnu17 -g -O1 -c -o sanitizer_defaults.o "$top/tests/sanitizer_defaults.c" &&
   make CFLAGS="$build_flags" \
        LDFLAGS="-fsanitize=address,undefined $asan_src/sanitizer_defaults.o" >/dev/null) \
    || { echo "run-tests.sh: make failed" >&2; return 1; }
  cp "$asan_src/we" "$top/we-asan"
  rm -f "$top/xwpe-contain-asan"    # a tree without the assistant builds none
  if [ -x "$asan_src/xwpe-contain" ]; then
    cp "$asan_src/xwpe-contain" "$top/xwpe-contain-asan" || return 1
  fi
  ln -sfn we-asan "$top/wpe-asan"  # the name turns programming mode on (see above)
  ln -sfn we-asan "$top/xwpe-asan" # and the graphical rows need the graphical name
}

# cpu_count - the processors this run may use (its affinity where nproc
# knows it), so a full check runs one unit per processor; one when none can
# tell.
cpu_count() {
  nproc 2>/dev/null || getconf NPROCESSORS_ONLN 2>/dev/null || echo 1  # gnu-ok: nproc first for its affinity, getconf where it is missing
}

# asan_check - run the whole of `make check` (every C unit and every check
# script) on a build made with AddressSanitizer and UBSan, leak detection on,
# in .asan-check, a copy of the sources that is not this tree: this tree is
# configured in place, which a separate build folder cannot be, and the
# default build stays untouched.  A leak, an overflow or undefined behaviour in
# any unit fails that unit instead of passing unseen; UB is made fatal because
# the default only prints it and the unit still passes.  -k so one failing
# unit does not hide the rest; the failures are listed in test-suite.log.
# The units run side by side: one after another they outgrew the forty
# minutes a CI runner gives the step.
asan_check() {
  # The copy lives outside this repository: a build folder inside a git work
  # tree makes the assistant's git-work rule (test_ai_contain) and the shell
  # folder owner's checks see a different surrounding than a real build has.
  # XWPE_ASAN_CHECK_DIR keeps it between runs for an incremental rebuild.
  if [ -n "${XWPE_ASAN_CHECK_DIR:-}" ]; then
    asan_src="$XWPE_ASAN_CHECK_DIR"
  else
    asan_src=$(mktemp -d "${TMPDIR:-/tmp}/xwpe-asan-check.XXXXXX") # workdir: a build folder is kept for its logs, this is no check script
  fi
  echo "== build folder: $asan_src =="
  asan_skip='^docs/demos/'
  echo "== make check under AddressSanitizer and UBSan (leaks on) =="
  asan_copy_sources
  asan_bootstrap || { echo "run-tests.sh: asan_bootstrap failed" >&2; return 1; }
  asan_configure || { echo "run-tests.sh: asan_configure failed" >&2; return 1; }
  (cd "$asan_src" &&
   ASAN_OPTIONS="detect_leaks=1:abort_on_error=0" \
   UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
   XWPE_UNDER_SANITIZER=1 \
   make -k -j"$(cpu_count)" check \
     CFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
     LDFLAGS="-fsanitize=address,undefined") && return 0
  asan_show_failed_logs
  return 1
}

# asan_show_failed_logs - print the tail of the log of every test that failed.
# A runner keeps nothing of the build folder, so without this a failure that
# does not happen on a development machine names the test and nothing else.
asan_show_failed_logs() {
  for asan_trs in $(grep -lE '^:test-result: (FAIL|ERROR)' "$asan_src"/*.trs "$asan_src"/tests/*.trs 2>/dev/null); do
    asan_log="${asan_trs%.trs}.log"
    echo "== $asan_log (last 60 lines) =="
    tail -n 60 "$asan_log"
  done
}

# asan_run_unit NAME CFLAGS LIBS SOURCES... - build one C unit with
# AddressSanitizer and UBSan and run it.  The units that write text into
# storage hold guard bytes after every storage, so a plain build already fails
# them; here a byte written past a size is a sanitizer report as well.
asan_run_unit() {
  unit=$1; flags=$2; libs=$3; shift 3
  # shellcheck disable=SC2086
  ${CC:-cc} -std=gnu17 -g -O1 -fsanitize=address,undefined \
     -fno-omit-frame-pointer -include config.h -I. $flags \
     "$@" -o "$asan_src/$unit-asan" $libs &&
  ASAN_OPTIONS=detect_leaks=1 "$asan_src/$unit-asan"
}

# tsan_run_unit NAME CFLAGS LIBS SOURCES... - build one C unit with
# ThreadSanitizer and run it: a data race between two threads of the editor
# comes with a later change, not with the one that adds the thread.  Skipped
# by name where the compiler has no ThreadSanitizer.
tsan_run_unit() {
  unit=$1; flags=$2; libs=$3; shift 3
  if ! echo 'int main(void) { return 0; }' |
       ${CC:-cc} -fsanitize=thread -x c - -o "$asan_src/tsan-probe" 2>/dev/null; then
    echo "SKIP: $unit under ThreadSanitizer (this compiler has none)"
    return 0
  fi
  # shellcheck disable=SC2086
  ${CC:-cc} -std=gnu17 -g -O1 -fsanitize=thread -fno-omit-frame-pointer \
     -include config.h -I. $flags "$@" -o "$asan_src/$unit-tsan" $libs &&
  "$asan_src/$unit-tsan"
}

# asan_units - the units of the owner of a formatted text, of the assistant's
# HTTP header and of the read owner, under the sanitizers.
asan_units() {
  mkdir -p "$asan_src"
  echo "== C units that need a sanitizer, under AddressSanitizer and UBSan =="
  asan_run_unit test_fmt -DWPE_FMT_HEAP_LIMIT=1000 "" tests/test_fmt.c we_fmt.c
  asan_run_unit test_numtext "" "" tests/test_numtext.c we_fmt.c
  # The egress filter's readers of an authority are held to the HTTP client's
  # in the same unit, and its getaddrinfo hook needs the symbols exported.
  asan_run_unit test_ai_http "" "-lssl -lcrypto -pthread -rdynamic" tests/test_ai_http.c \
     we_ai_http.c we_ai_http_sync.c we_ai_egress.c we_fdloop.c we_fmt.c
  # The read owner's bounded stream owns the bytes it hands a reader, and only
  # the leak sanitizer sees a close callback that stops freeing them.
  asan_run_unit test_read_owner "" "" tests/test_read_owner.c we_testseam.c \
     we_read.c we_seen.c we_path.c we_fmt.c
  # The owner of process identity reads a table's row into storage of its own and parses lines of
  # /proc: planted rows and lines run under the sanitizers, and the journal that asks it with them.
  asan_run_unit test_procid "" "" tests/test_procid.c we_testseam.c we_read.c we_seen.c we_path.c we_fmt.c
  asan_run_unit test_journal "" "-lz" tests/test_journal.c we_testseam.c we_journal.c we_procid.c we_write.c \
     we_winkind.c we_path.c we_places.c we_seen.c we_read.c we_child.c we_fdloop.c we_fmt.c we_runhash.c
  # The owners of dead keys and Compose sequences hold libxkbcommon's Compose
  # state and Xlib's input context; each runs where its display is built.
  if grep -q '^#define HAVE_WAYLAND 1' config.h; then
    asan_run_unit test_wlim "-D_DEFAULT_SOURCE -D_XOPEN_SOURCE=600" \
       "-lxkbcommon -lncursesw -ltinfo" tests/test_wlim.c we_wlim.c we_keymap.c
    # The owner of reading the Wayland socket runs a thread beside the
    # editor's: under the address and undefined sanitizers, and under the
    # thread sanitizer for the races a plain run cannot see.
    asan_run_unit test_wlsock "-DWPE_WLSOCK_TEST_ENTRY" "-lwayland-client -pthread" \
       tests/test_wlsock.c we_wlsock.c we_fdloop.c
    tsan_run_unit test_wlsock "-DWPE_WLSOCK_TEST_ENTRY" "-lwayland-client -pthread" \
       tests/test_wlsock.c we_wlsock.c we_fdloop.c
  fi
  if grep -q '^#define WPE_BUILT_X11 1' config.h; then
    asan_run_unit test_xim "-D_DEFAULT_SOURCE -D_XOPEN_SOURCE=600 $(pkg-config --cflags xft x11)" \
       "-lncursesw -ltinfo" tests/test_xim.c we_xim.c we_keymap.c
  fi
}

mode=functional
case "${1:-}" in
  ""|--functional) mode=functional ;;
  --asan-units)    mode=asan-units ;;
  --asan-check)    mode=asan-check ;;
  --asan)          mode=asan ;;
  --asan-build)    mode=asan-build ;;
  --x11)           mode=x11 ;;
  --wayland)       mode=wayland ;;
  -h|--help)
    echo "Usage: tests/run-tests.sh [--asan|--x11|--wayland]"
    echo "  (no arg)  C unit (make check) + pyte suite (./wpe) + X11 GUI (./xwpe)"
    echo "  --asan    build we-asan and run the pyte suite under AddressSanitizer"
    echo "  --asan-build  only build we-asan (in .asan-build, ./we untouched), for the harness"
    echo "  --asan-units  ONLY the C units that need a sanitizer under ASan+UBSan"
    echo "  --asan-check  ALL of make check (units and check scripts) under ASan+UBSan, leaks on"
    echo "  --x11     ONLY the headless X11 GUI suite (./xwpe under Xvfb+matchbox)"
    echo "  --wayland ONLY the native Wayland GUI suite (./xwpe under Xvfb+weston)"
    echo "The pyte tests honour \$WPE_BIN (default ../wpe); X11/Wayland honour \$XWPE_BIN."
    echo "The default X11 step self-skips when the X stack is missing."
    echo "PY=/path/to/python picks the interpreter (needs pyte and pytest, else status 2)."
    echo "XWPE_TEST_BOOTSTRAP=1 lets the run create tests/.venv from the network."
    exit 0 ;;
  *) echo "run-tests.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
esac

# --- pyte/pytest interpreter -------------------------------------------------
VENV="$here/.venv"

# python_has_pytest PYTHON - Say whether PYTHON can run the terminal rows.
# Lets the runner refuse an interpreter that would report every row as
# uncollectable, instead of finding out one traceback at a time.
python_has_pytest() {
  "$1" -c "import pyte, pytest" >/dev/null 2>&1
}

# bootstrap_venv - Create tests/.venv and install the test packages into it.
# Only for a developer who asked for it with XWPE_TEST_BOOTSTRAP=1: it is the
# one place this script reaches the network.
bootstrap_venv() {
  echo "== bootstrapping tests/.venv (pyte + pytest + hypothesis) =="
  [ -x "$VENV/bin/python" ] || python3 -m venv "$VENV"
  # hypothesis is for the edit model's stateful machine; without it
  # (python3-hypothesis on Debian) that one test skips, nothing else does.
  "$VENV/bin/pip" install --quiet pyte==0.8.2 pytest hypothesis
}

# refuse_no_python - Stop with status 2 and name what to install.
# A run that cannot import pyte and pytest tests nothing, so it says so before
# any build starts.
refuse_no_python() {
  echo "run-tests.sh: no python with pyte and pytest found." >&2
  echo "  install python3-pyte python3-pytest python3-hypothesis" >&2
  echo "  (python3-pil too for --x11 and --wayland), or point PY at a python" >&2
  echo "  that has them, or run once with XWPE_TEST_BOOTSTRAP=1 to create" >&2
  echo "  tests/.venv from the network." >&2
  exit 2
}

# choose_python - Set PY to the interpreter that runs the pytest rows.
# An explicit PY is checked and kept; otherwise an existing tests/.venv, then
# the system python3; the network is used only when XWPE_TEST_BOOTSTRAP=1.
choose_python() {
  if [ -n "${PY:-}" ]; then
    if ! python_has_pytest "$PY"; then
      echo "run-tests.sh: PY=$PY cannot import pyte and pytest" >&2
      exit 2
    fi
    return 0
  fi
  if [ -x "$VENV/bin/python" ] && python_has_pytest "$VENV/bin/python"; then
    PY="$VENV/bin/python"
  elif python_has_pytest python3; then
    PY=python3
  elif [ "${XWPE_TEST_BOOTSTRAP:-}" = 1 ]; then
    bootstrap_venv
    PY="$VENV/bin/python"
  else
    refuse_no_python
  fi
}

# need_pillow MODE - Make sure PY can import Pillow, which the graphical suites
# need to load their test modules.  Installed into a bootstrapped venv only on
# request; otherwise the run says which package to install.
need_pillow() {
  "$PY" -c "import PIL" >/dev/null 2>&1 && return 0
  case "$PY:${XWPE_TEST_BOOTSTRAP:-}" in
    "$VENV/bin/python":1) "$VENV/bin/pip" install --quiet Pillow ;;
    *) echo "run-tests.sh --$1 needs Pillow (Debian: python3-pil)" >&2; exit 2 ;;
  esac
}

case "$mode" in
  asan-build|asan-units|asan-check) ;;
  *) choose_python ;;
esac

# --- run ---------------------------------------------------------------------
case "$mode" in
functional)
  echo "== C unit tests (make check) =="
  make check
  echo "== pyte functional suite (WPE_BIN=./wpe) =="
  [ -x "$top/wpe" ] || make
  WPE_BIN="$top/wpe" "$PY" -m pytest -q "$here" --ignore="$here/x11" \
    --ignore="$here/wayland"
  # X11 GUI suite as part of the default "run everything".  It self-skips when
  # the headless X stack (Xvfb/matchbox/xdotool/xwd/convert) or Pillow is
  # absent, so this stays green on a text-only buildd.  pytest exit 5 = "all
  # skipped / nothing collected" is tolerated; real failures propagate.
  echo "== X11 GUI suite (XWPE_BIN=./xwpe; skips if no X stack) =="
  [ -x "$top/xwpe" ] || make
  XWPE_BIN="$top/xwpe" "$PY" -m pytest -q "$here/x11" \
    || { rc=$?; [ "$rc" = 5 ] && echo "(X11 suite skipped)" || exit "$rc"; }
  ;;

asan-build)
  build_asan_binary || exit $?
  ;;

asan-units)
  asan_units
  ;;

asan-check)
  asan_check || exit $?
  ;;

asan)
  # The AddressSanitizer build catches the silent memory bugs (heap overflow,
  # use-after-free) that the functional run cannot see on a normal build.
  # ASan is ~2x slower, which the existing pyte timeouts tolerate (valgrind's
  # ~20-50x does not -- valgrind stays a targeted, custom-timeout tool; see
  # HACKING.md and the autopkgtest plan).
  build_asan_binary || exit $?
  # The bracket matcher's unit builds rows exactly as the editor does, so
  # under ASan every read outside a row or outside the text is a report.
  echo "== bracket matcher unit under AddressSanitizer =="
  (cd "$top" && ${CC:-cc} -std=gnu17 -g -O1 -fsanitize=address,undefined \
     -fno-omit-frame-pointer -include config.h -I. \
     tests/test_brkmatch.c we_brkmatch.c -o "$asan_src/test_brkmatch-asan" &&
   ASAN_OPTIONS=detect_leaks=0 "$asan_src/test_brkmatch-asan")
  # The readers every walk of a row goes through, in a hostile frame.
  echo "== row readers unit under AddressSanitizer =="
  (cd "$top" && ${CC:-cc} -std=gnu17 -g -O1 -fsanitize=address,undefined \
     -fno-omit-frame-pointer -include config.h -I. \
     tests/test_rowread.c -o "$asan_src/test_rowread-asan" &&
   ASAN_OPTIONS=detect_leaks=0 "$asan_src/test_rowread-asan")
  # The buffer owner's splice unit: its cut of a row reads only the row's
  # bytes, on a heap block of exactly the row's length.
  echo "== buffer splice unit under AddressSanitizer =="
  (cd "$top" && ${CC:-cc} -std=gnu17 -g -O1 -fsanitize=address,undefined \
     -fno-omit-frame-pointer -include config.h -I. -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=600 \
     tests/test_splice.c we_buffer.c we_testseam.c we_fmt.c we_winkind.c \
     tests/stub_write_window.c -o "$asan_src/test_splice-asan" &&
   ASAN_OPTIONS=detect_leaks=0 "$asan_src/test_splice-asan")
  # Typing, Delete and Enter in wrapped lines with memory refused at every
  # allocation in turn.  The unit links the editor's own insert and delete
  # (we_edit.c) and none of what the rest of that file calls, which GNU ld
  # alone leaves open, so it runs on Linux.
  if [ "$(uname -s)" = Linux ]; then
    echo "== typing without memory unit under AddressSanitizer =="
    (cd "$top" && ${CC:-cc} -std=gnu17 -g -O1 -fsanitize=address,undefined \
       -fno-omit-frame-pointer -include config.h -I. -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=600 -w \
       $(pkg-config --cflags json-c ncursesw 2>/dev/null) \
       -no-pie -Wl,--unresolved-symbols=ignore-all -Wl,-z,lazy \
       tests/test_rowroom.c we_edit.c we_buffer.c we_testseam.c we_fmt.c we_winkind.c \
       we_rowfind.c we_traceline.c we_lineend.c -o "$asan_src/test_rowroom-asan" &&
     ASAN_OPTIONS=detect_leaks=0 "$asan_src/test_rowroom-asan")
  fi
  asan_units
  echo "== pyte suite under AddressSanitizer (WPE_BIN=./wpe-asan) =="
  # ASan runs about twice as slow, so stretch every wait unless the caller
  # already chose a scale.
  ASAN_OPTIONS="detect_leaks=0:abort_on_error=1:log_path=$top/asan-run" \
    XWPE_TEST_WAIT_SCALE="${XWPE_TEST_WAIT_SCALE:-2}" \
    WPE_BIN="$top/wpe-asan" XWPE_CONTAIN_BIN="$top/xwpe-contain-asan" \
    "$PY" -m pytest -q "$here" --ignore="$here/x11" \
    --ignore="$here/wayland"
  ;;

x11)
  # Headless X11 GUI suite: drives a real ./xwpe under Xvfb + matchbox and
  # asserts on screenshots (see tests/x11/conftest.py).  The suite itself
  # skips cleanly if Xvfb/matchbox/xdotool/xwd/convert are missing, but we
  # still need Pillow in the interpreter to import the test module.
  need_pillow x11
  [ -x "$top/xwpe" ] || make
  echo "== X11 GUI suite (XWPE_BIN=./xwpe) =="
  XWPE_BIN="$top/xwpe" "$PY" -m pytest -q "$here/x11"
  ;;

wayland)
  # Headless native Wayland GUI suite: drives a real ./xwpe on a wl_surface
  # under Xvfb + weston (x11-backend, kiosk-shell) and asserts on the frame
  # PPM dumps (see tests/wayland/conftest.py).  The suite self-skips if
  # weston / wl-clipboard are missing, but Pillow must be importable to load
  # the test module.
  need_pillow wayland
  [ -x "$top/xwpe" ] || make
  echo "== native Wayland GUI suite (XWPE_BIN=./xwpe) =="
  XWPE_BIN="$top/xwpe" "$PY" -m pytest -q "$here/wayland"
  ;;
esac
