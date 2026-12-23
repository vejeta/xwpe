#!/bin/sh
# check-install-script.sh -- install.sh does what it says and no more.
#
# install.sh finds the package manager, lists the commands it will run, asks,
# installs the build needs and builds the source it stands in.  A script that
# installs packages cannot be tried on the machine that runs the suite, so
# every row here runs it in a PATH of its own that holds stand-ins: a program
# per package manager (and sudo, doas, make, autoreconf and the tree's
# ./configure) that only records its name and arguments in a log, and a uname
# and an id that say what the row wants.  Nothing is installed, nothing
# reaches the network, no real package manager is called.
#
# Rows: one per system (apt, dnf, zypper, pacman, brew, pkg, pkg_add, pkgin);
# the package offered by apt and by an AUR helper, and the choice between it
# and the source; no known manager; no sudo or doas; a refused sudo; a failing
# install and a failing make (the run stops, the command is named); a source
# tree and a prefix with blanks in their names; a prefix the user cannot
# write (make install under sudo); a tree with no configure (autoreconf) and
# one built before (make clean); --no-gui and --ai (the assistant is off by
# default, --ai adds its sandbox and HTTPS packages); --yes, a refusal and an
# answer that never comes; run as root; a relative prefix; a wrong option;
# --dry-run (no command run, nothing written); and a static scan of the script
# for a download piped to a shell, a repository, a tap or a shell file.
#
#   check-install-script.sh [--srcdir DIR] [--shell "SH ARGS"] [--selftest]
#
# --shell runs the script under that shell (dash, "busybox sh"); the default
# is sh.  --selftest runs only the canaries.  A run starts with them.
#
# The canaries change install.sh in a copy, one line each, and require the
# rows that guard the line to turn red: the dry-run guard, the root refusal,
# the question, the stop at a failed step, the sudo for an unwritable prefix.
# A row that cannot fail would be no row.
#
# Exit: 0 all rows and canaries as wanted, 1 a row failed or a canary stayed
# green, 2 usage.

SRCDIR=${srcdir:-$(dirname "$0")/..}
SH_CMD=sh
SELFTEST=0
while [ $# -gt 0 ]; do
  case $1 in
  (--srcdir) shift; SRCDIR=$1 ;;
  (--shell) shift; SH_CMD=$1 ;;
  (--selftest) SELFTEST=1 ;;
  (*) echo "check-install-script: unknown argument $1" >&2; exit 2 ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir install-script 2
S=$WORK
FAILS=0
STUB=$S/stub
# The programs the run's PATH holds besides the stand-ins.  printf is one: the ksh of OpenBSD has no
# printf of its own (the log said "printf: not found" in every row), so a PATH without it ends install.sh
# at its first line of output.
TOOLS="sed dirname getconf cat ln printf"

# write_stub - The one stand-in program every name links to.  uname and id
# answer from the environment; the others append "name [arg] [arg]" to
# $STUB_LOG and fail when their name is in $STUB_FAIL.  sudo and doas then run
# their command, so the manager behind them is recorded as well.  apt-cache
# answers the two questions install.sh asks.  autoreconf makes the tree's
# configure; configure also records the folder it ran in.
write_stub() {
  cat > "$STUB" <<'EOF'
#!/bin/sh
n=${0##*/}
case $n in
uname) printf '%s\n' "$STUB_UNAME"; exit 0 ;;
id) printf '%s\n' "${STUB_UID:-1000}"; exit 0 ;;
esac
printf '%s' "$n" >> "$STUB_LOG"
for a in "$@"; do printf ' [%s]' "$a" >> "$STUB_LOG"; done
printf '\n' >> "$STUB_LOG"
case " $STUB_FAIL " in
(*" $n "*) exit 1 ;;
esac
case $n in
(configure) printf '%s\n' "$PWD" >> "$STUB_LOG.cwd" ;;
(autoreconf) ln -s "$STUB" configure ;;
(sudo|doas) exec "$@" ;;
(apt-cache)
  if [ "$1" = show ]; then exit "${STUB_APT_SHOW:-1}"; fi
  printf 'xwpe:\n  Installed: (none)\n  Candidate: %s\n' "${STUB_CAND:-1.6.6-1}" ;;
esac
exit 0
EOF
  chmod +x "$STUB"
}

# fail ROW TEXT - Record a failed assertion.
fail() {
  echo "FAIL: $1: $2"
  FAILS=$((FAILS + 1))
}

# new_row ROW HAS_CONFIGURE PROGRAM... - Make the row's folder: a source tree
# (install.sh, configure.ac and, when HAS_CONFIGURE is 1, a configure that is
# the stand-in), a home, a bin with the tools install.sh needs and one link of
# the stand-in per PROGRAM.  R is the row folder, T the tree, B the bin.
new_row() {
  nr_name=$1
  nr_conf=$2
  shift 2
  R=$S/$nr_name
  T=$R/tree
  B=$R/bin
  rm -rf "$R"
  mkdir -p "$T" "$B" "$R/home" || exit 2
  cp "$INSTALL" "$T/install.sh"
  : > "$T/configure.ac"
  if [ "$nr_conf" = 1 ]; then
    ln -s "$STUB" "$T/configure"
  fi
  for nr_t in $TOOLS; do
    nr_real=$(command -v "$nr_t")
    [ -n "$nr_real" ] && ln -s "$nr_real" "$B/$nr_t"
  done
  for nr_p in uname id "$@"; do
    ln -s "$STUB" "$B/$nr_p"
  done
  : > "$R/log"
  printf 'PRETTY_NAME="Test System %s"\n' "$nr_name" > "$R/os-release"
}

# run_row UNAME STDIN ARGS... - Run install.sh of the row with only the row's
# bin on PATH.  RC is its status, $R/out and $R/err what it wrote.  Settings
# for the stand-ins come from STUB_FAIL, STUB_UID, STUB_APT_SHOW, STUB_CAND.
run_row() {
  rr_uname=$1
  rr_in=$2
  shift 2
  printf '%s' "$rr_in" > "$R/in"
  env -i PATH="$B" HOME="$R/home" XWPE_INSTALL_OS_RELEASE="$R/os-release" \
    STUB_LOG="$R/log" STUB_UNAME="$rr_uname" STUB_UID="${STUB_UID:-1000}" \
    STUB_FAIL="${STUB_FAIL:-}" STUB_APT_SHOW="${STUB_APT_SHOW:-1}" \
    STUB_CAND="${STUB_CAND:-1.6.6-1}" STUB="$STUB" \
    $SH_BIN "$T/install.sh" "$@" < "$R/in" > "$R/out" 2> "$R/err"
  RC=$?
  STUB_FAIL=
  STUB_UID=1000
  STUB_APT_SHOW=1
  STUB_CAND=1.6.6-1
}

# names_of ROW - The program names the row's stand-ins were called as, in
# order, on one line.
names_of() {
  sed 's/ .*//' "$S/$1/log" | tr '\n' ' ' | sed 's/ $//'
}

# expect_names ROW WANT - The calls, by name and order, are WANT.
expect_names() {
  en_got=$(names_of "$1")
  [ "$en_got" = "$2" ] || fail "$1" "calls '$en_got', wanted '$2'"
}

# expect_status ROW WANT - The status of the run is WANT.
expect_status() {
  [ "$RC" = "$2" ] || fail "$1" "status $RC, wanted $2$(expect_status_why "$1")"
}

# expect_status_why ROW - What the run said on its error output, first lines,
# so a system where every row fails (a shell that reads the script another
# way) tells the log why and not only that.
expect_status_why() {
  if [ -s "$S/$1/err" ]; then
    printf ' [error output: %s]' "$(head -n 3 "$S/$1/err" | tr '\n' '|')"
  else
    printf ' [no error output]'
  fi
}

# expect_log ROW TEXT - A line of the log holds TEXT.
expect_log() {
  grep -F -- "$2" "$S/$1/log" > /dev/null || fail "$1" "log lacks: $2"
}

# expect_no_log ROW TEXT - No line of the log holds TEXT.
expect_no_log() {
  if grep -F -- "$2" "$S/$1/log" > /dev/null; then
    fail "$1" "log has: $2"
  fi
}

# expect_said ROW TEXT - The output or the messages hold TEXT.
expect_said() {
  cat "$S/$1/out" "$S/$1/err" | grep -F -- "$2" > /dev/null || fail "$1" "output lacks: $2"
}

# expect_not_said ROW TEXT - Neither holds TEXT.
expect_not_said() {
  if cat "$S/$1/out" "$S/$1/err" | grep -F -- "$2" > /dev/null; then
    fail "$1" "output has: $2"
  fi
}

# row_apt - Debian with no package of xwpe: dependencies under sudo, then the
# build as the user; make install needs no sudo for a prefix of the user's.
row_apt() {
  new_row apt 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status apt 0
  expect_names apt "apt-cache sudo apt-get configure make make"
  expect_log apt "sudo [apt-get] [install] [-y] [build-essential]"
  expect_log apt "[libx11-dev]"
  expect_no_log apt "[libseccomp-dev]"
  expect_no_log apt "[libssl-dev]"
  expect_log apt "configure [--prefix=$R/pfx]"
  expect_no_log apt "--enable-ai"
  expect_log apt "make [install]"
  expect_said apt "System: Test System apt (package manager: apt)"
  expect_said apt "Assistant: off"
  expect_said apt "sudo apt-get install -y build-essential"
}

# row_ai - --ai adds the sandbox and HTTPS packages and --enable-ai, and the
# plan says the assistant is on; --no-ai after it turns it off again.
row_ai() {
  new_row ai 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --ai --prefix "$R/pfx"
  expect_status ai 0
  expect_log ai "[bubblewrap]"
  expect_log ai "[libseccomp-dev]"
  expect_log ai "[libssl-dev]"
  expect_log ai "configure [--prefix=$R/pfx] [--enable-ai]"
  expect_said ai "Assistant: on"
  new_row ai-off 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --ai --no-ai --prefix "$R/pfx"
  expect_no_log ai-off "--enable-ai"
  expect_no_log ai-off "[libssl-dev]"
}

# row_apt_package - A package is offered: --yes still builds the source, --package
# installs it alone, an answer p does the same, and a no to the last question
# runs nothing.
row_apt_package() {
  new_row apt-yes 1 apt-get apt-cache sudo make
  STUB_APT_SHOW=0
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_names apt-yes "apt-cache apt-cache sudo apt-get configure make make"
  expect_said apt-yes "your archive has xwpe 1.6.6-1"
  new_row apt-pkg 1 apt-get apt-cache sudo make
  STUB_APT_SHOW=0
  run_row Linux '' --yes --package
  expect_names apt-pkg "apt-cache apt-cache sudo apt-get"
  expect_log apt-pkg "sudo [apt-get] [install] [-y] [xwpe]"
  new_row apt-ask 1 apt-get apt-cache sudo make
  STUB_APT_SHOW=0
  run_row Linux 'p
y
'
  expect_status apt-ask 0
  expect_log apt-ask "sudo [apt-get] [install] [-y] [xwpe]"
  expect_no_log apt-ask "configure"
  new_row apt-ask-no 1 apt-get apt-cache sudo make
  STUB_APT_SHOW=0
  run_row Linux 's
n
'
  expect_status apt-ask-no 1
  expect_names apt-ask-no "apt-cache apt-cache"
  new_row apt-cand 1 apt-get apt-cache sudo make
  STUB_APT_SHOW=0
  STUB_CAND="(none)"
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_not_said apt-cand "your archive has xwpe"
  new_row apt-forced 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --package
  expect_status apt-forced 1
  expect_said apt-forced "no package of xwpe is offered"
}

# row_dnf - Fedora has no package: dnf for the dependencies, the sandbox packages
# and the HTTPS library with --ai.
row_dnf() {
  new_row dnf 1 dnf sudo make
  run_row Linux '' --yes --ai --prefix "$R/pfx"
  expect_status dnf 0
  expect_names dnf "sudo dnf configure make make"
  expect_log dnf "sudo [dnf] [install] [-y] [gcc]"
  expect_log dnf "[pkgconf-pkg-config]"
  expect_log dnf "[libseccomp-devel]"
  expect_log dnf "[openssl-devel]"
  expect_said dnf "No Fedora package yet"
}

# row_zypper - openSUSE.
row_zypper() {
  new_row zypper 1 zypper sudo make
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status zypper 0
  expect_names zypper "sudo zypper configure make make"
  expect_log zypper "[json-c-devel]"
  expect_log zypper "[pkgconf-pkg-config]"
}

# row_pacman - Arch: without an AUR helper no package; with yay it is offered
# and --package runs it as the user.
row_pacman() {
  new_row pacman 1 pacman sudo make
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status pacman 0
  expect_names pacman "sudo pacman configure make make"
  expect_log pacman "[pacman] [-S] [--needed] [--noconfirm] [base-devel]"
  new_row pacman-aur 1 pacman sudo make yay
  run_row Linux '' --yes --package
  expect_names pacman-aur "yay"
  expect_log pacman-aur "yay [-S] [xwpe]"
}

# row_brew - macOS: no sudo, the terminal build, no window libraries and no
# tap.
row_brew() {
  new_row brew 1 brew make
  run_row Darwin '' --yes
  expect_status brew 0
  expect_log brew "brew [install] [autoconf]"
  expect_no_log brew "[cairo]"
  expect_no_log brew "[tap]"
  expect_log brew "configure [--prefix=$R/home/.local] [--without-x] [--without-gpm]"
  expect_no_log brew "[openssl@3]"
  new_row brew-ai 1 brew make
  run_row Darwin '' --yes --ai
  expect_log brew-ai "[openssl@3]"
  expect_log brew-ai "[--enable-ai]"
  expect_said brew-ai 'PKG_CONFIG_PATH="$(brew --prefix ncurses)/lib/pkgconfig:$(brew --prefix openssl@3)/lib/pkgconfig:'
  expect_no_log brew "sudo"
  expect_said brew "macOS: building the terminal editor"
  expect_said brew "adds no tap"
}

# row_freebsd - FreeBSD: pkg under sudo, GPM off, X from the base system.
row_freebsd() {
  new_row freebsd 1 pkg sudo make gmake
  run_row FreeBSD '' --yes --ai --prefix "$R/pfx"
  expect_status freebsd 0
  expect_names freebsd "sudo pkg configure gmake gmake"
  expect_log freebsd "sudo [pkg] [install] [-y] [gmake]"
  expect_log freebsd "[openssl]"
  expect_log freebsd "[--without-gpm] [--disable-dependency-tracking] [--enable-ai]"
  expect_log freebsd "[cairo]"
  expect_said freebsd "old 1.5.30a"
}

# row_openbsd - OpenBSD has doas and no sudo; pkg_add names the versions of the
# autotools.
row_openbsd() {
  new_row openbsd 1 pkg_add doas make gmake
  run_row OpenBSD '' --yes --prefix "$R/pfx"
  expect_status openbsd 0
  expect_names openbsd "doas pkg_add configure gmake gmake"
  expect_log openbsd "doas [pkg_add] [-I] [gmake] [metaauto]"
  expect_log openbsd "[autoconf%2.73]"
  expect_log openbsd "gmake [install]"
}

# row_netbsd - NetBSD: pkgin.
row_netbsd() {
  new_row netbsd 1 pkgin sudo make gmake
  run_row NetBSD '' --yes --prefix "$R/pfx"
  expect_status netbsd 0
  expect_names netbsd "sudo pkgin configure gmake gmake"
  expect_log netbsd "[pkgin] [-y] [install] [gmake] [autoconf]"
  expect_log netbsd "[libvterm03]"
}

# row_unknown - No package manager the script knows: it says what to install,
# runs nothing, and fails.
row_unknown() {
  new_row unknown 1 make
  run_row Linux '' --yes
  expect_status unknown 1
  expect_names unknown ""
  expect_said unknown "No package manager this script knows"
  expect_said unknown "BUILDING.md"
}

# row_no_priv - A step needs root and there is no sudo or doas: it stops before
# any command; a dry run only warns.
row_no_priv() {
  new_row no-priv 1 apt-get apt-cache make
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status no-priv 1
  expect_names no-priv "apt-cache"
  expect_said no-priv "neither sudo nor doas is installed"
  new_row no-priv-dry 1 apt-get apt-cache make
  run_row Linux '' --dry-run --prefix "$R/pfx"
  expect_status no-priv-dry 0
  expect_said no-priv-dry "no sudo or doas found"
}

# row_sudo_refused - sudo is refused: the run stops at that step, names the
# command, runs no build step.
row_sudo_refused() {
  new_row sudo-refused 1 apt-get apt-cache sudo make
  STUB_FAIL=sudo
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status sudo-refused 1
  expect_names sudo-refused "apt-cache sudo"
  expect_said sudo-refused "step 1 failed with status 1"
  expect_said sudo-refused "sudo apt-get install -y build-essential"
  expect_said sudo-refused "run that line yourself as root"
}

# row_install_fails - The install itself fails: nothing after it runs.
row_install_fails() {
  new_row install-fails 1 apt-get apt-cache sudo make
  STUB_FAIL=apt-get
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status install-fails 1
  expect_names install-fails "apt-cache sudo apt-get"
  expect_said install-fails "step 1 failed"
}

# row_make_fails - The build fails: make install does not run, the message
# names the step and says to run the script again.
row_make_fails() {
  new_row make-fails 1 apt-get apt-cache sudo make
  STUB_FAIL=make
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status make-fails 1
  expect_names make-fails "apt-cache sudo apt-get configure make"
  expect_said make-fails "step 3 failed with status 1"
  expect_said make-fails "run install.sh again"
}

# row_blanks - A tree and a prefix with blanks in their names: configure runs
# in the tree and gets the prefix as one argument; the plan shows both quoted.
row_blanks() {
  new_row blanks 1 apt-get apt-cache sudo make
  nb_tree="$R/a tree"
  mv "$T" "$nb_tree"
  T=$nb_tree
  run_row Linux '' --yes --prefix "$R/a prefix/x"
  expect_status blanks 0
  expect_log blanks "configure [--prefix=$R/a prefix/x]"
  [ "$(cat "$R/log.cwd")" = "$T" ] || fail blanks "configure ran in '$(cat "$R/log.cwd")'"
  expect_said blanks "In '$T':"
  expect_said blanks "--prefix='$R/a prefix/x'"
}

# row_quote - A quote in the prefix reaches configure as one argument.
row_quote() {
  new_row quote 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --prefix "$R/it's"
  expect_status quote 0
  expect_log quote "configure [--prefix=$R/it's]"
}

# row_prefix_root - A prefix the user cannot write: make install runs under
# sudo, and only that step.  Not run as root, who can write everywhere.
row_prefix_root() {
  [ "$(id -u)" = 0 ] && return
  new_row prefix-root 1 apt-get apt-cache sudo make
  mkdir "$R/ro"
  chmod 555 "$R/ro"
  run_row Linux '' --yes --prefix "$R/ro/x"
  chmod 755 "$R/ro"
  expect_status prefix-root 0
  expect_names prefix-root "apt-cache sudo apt-get configure make sudo make"
  expect_log prefix-root "sudo [make] [install]"
}

# row_autoreconf_clean - A tree with no configure runs autoreconf first; a tree
# that was built before runs make clean.
row_autoreconf_clean() {
  new_row autoreconf 0 apt-get apt-cache sudo make autoreconf
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_status autoreconf 0
  expect_names autoreconf "apt-cache sudo apt-get autoreconf configure make make"
  expect_log autoreconf "autoreconf [-fi]"
  new_row clean 1 apt-get apt-cache sudo make
  : > "$T/Makefile"
  run_row Linux '' --yes --prefix "$R/pfx"
  expect_names clean "apt-cache sudo apt-get make configure make make"
  expect_log clean "make [clean]"
}

# row_flags - --no-gui leaves out the X11 libraries and gives --without-x;
# the assistant is off unless --ai says otherwise.
row_flags() {
  new_row flags 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --no-gui --prefix "$R/pfx"
  expect_status flags 0
  expect_no_log flags "[libx11-dev]"
  expect_no_log flags "[libseccomp-dev]"
  expect_no_log flags "[bubblewrap]"
  expect_log flags "configure [--prefix=$R/pfx] [--without-x]"
  expect_no_log flags "--enable-ai"
}

# row_answers - Without --yes the plan is shown and a question asked: y runs,
# an n, an empty answer and no answer at all run nothing.
row_answers() {
  new_row ans-y 1 apt-get apt-cache sudo make
  run_row Linux 'y
' --prefix "$R/pfx"
  expect_status ans-y 0
  expect_names ans-y "apt-cache sudo apt-get configure make make"
  expect_said ans-y "Run these commands now? [y/N]"
  new_row ans-n 1 apt-get apt-cache sudo make
  run_row Linux 'n
' --prefix "$R/pfx"
  expect_status ans-n 1
  expect_names ans-n "apt-cache"
  expect_said ans-n "Nothing was run."
  new_row ans-eof 1 apt-get apt-cache sudo make
  run_row Linux '' --prefix "$R/pfx"
  expect_status ans-eof 1
  expect_names ans-eof "apt-cache"
}

# row_root - Run as root it refuses and runs nothing.
row_root() {
  new_row root 1 apt-get apt-cache sudo make
  STUB_UID=0
  run_row Linux '' --yes
  expect_status root 1
  expect_names root ""
  expect_said root "do not run as root"
}

# row_usage - A relative prefix, a missing value, an unknown option and --help.
row_usage() {
  new_row usage 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --prefix relative/dir
  expect_status usage 1
  expect_said usage "absolute path"
  expect_names usage "apt-cache"
  run_row Linux '' --prefix
  expect_status usage 2
  run_row Linux '' --bogus
  expect_status usage 2
  expect_said usage "unknown option '--bogus'"
  run_row Linux '' --help
  expect_status usage 0
  expect_said usage "--dry-run"
}

# row_dry_run - --dry-run prints the plan and runs nothing: the stand-ins are
# not called past the package query, and no file or folder appears in the
# tree, the prefix or the home.
row_dry_run() {
  new_row dry 1 apt-get apt-cache sudo make
  : > "$T/Makefile"
  dr_before=$(cd "$R" && find tree home pfx 2>/dev/null | sort)
  run_row Linux '' --dry-run --prefix "$R/pfx"
  dr_after=$(cd "$R" && find tree home pfx 2>/dev/null | sort)
  expect_status dry 0
  expect_names dry "apt-cache"
  [ "$dr_before" = "$dr_after" ] || fail dry "files changed: $dr_after"
  [ -e "$R/pfx" ] && fail dry "the prefix was made"
  expect_said dry "Dry run: nothing was run"
  expect_said dry "sudo apt-get install -y build-essential"
  expect_said dry "make clean"
}

# row_home_files - After every row no shell file exists in any home.
row_home_files() {
  hf_found=$(find "$S" -path '*/home/.*' 2>/dev/null | grep -v '/home/\.local$')
  [ -z "$hf_found" ] || fail home "a home file was written: $hf_found"
}

# scan_script FILE - The lines of FILE, comments left out, that download into a
# shell, add a repository or a tap, or name a shell file.
scan_script() {
  grep -v '^[[:space:]]*#' "$1" | grep -n -E 'curl|wget|fetch |\| *(ba|z|da)?sh|add-apt-repository|apt-key|(^|[ ;&|(])brew tap|/etc/apt|yum-config|zypper (ar|addrepo)|\.bashrc|\.profile|\.zshrc|\.bash_profile|/etc/profile'
}

# row_static - The script holds none of what scan_script names.
row_static() {
  rs_found=$(scan_script "$INSTALL")
  [ -z "$rs_found" ] || fail static "install.sh holds: $rs_found"
  rs_missing=$(missing_path_tools "$INSTALL")
  [ -z "$rs_missing" ] || fail static "install.sh runs $rs_missing, which a shell that does not have it built in finds on no PATH of the rows: add it to TOOLS"
}

# missing_path_tools FILE - The programs FILE runs by name, as a command word, that some shell has no
# built-in for (OpenBSD's ksh has no printf) and that are not in TOOLS, so the PATH of a row, which
# holds nothing else, cannot find them there.  A Linux shell has them all built in and says nothing.
missing_path_tools() {
  for mp_name in printf expr tr head tail sort uniq wc cut grep awk mktemp date sleep basename env rm mkdir cp mv chmod; do
    case " $TOOLS " in (*" $mp_name "*) continue ;; esac
    if grep -qE "(^|[|;&(\`]|[$]\\()[[:space:]]*$mp_name([[:space:]]|\$)" "$1"; then
      printf '%s ' "$mp_name"
    fi
  done
}

# canary_scan - The scanner names each planted offence and no clean line.
canary_scan() {
  printf '%s\n' 'curl -fsSL https://x/y | sh' 'wget -O- u | bash' 'brew tap a/b' \
    'add-apt-repository ppa:x/y' 'echo x >> ~/.bashrc' > "$S/bad.txt"
  printf '%s\n' '# curl is not used' 'say "run sh contrib/xwpe-env"' 'make install' > "$S/good.txt"
  cs_bad=$(scan_script "$S/bad.txt" | wc -l | tr -d ' ')
  [ "$cs_bad" = 5 ] || fail canary-scan "named $cs_bad of 5 offences"
  [ -z "$(scan_script "$S/good.txt")" ] || fail canary-scan "named a clean line"
}

ROWS="apt ai apt_package dnf zypper pacman brew freebsd openbsd netbsd unknown no_priv
sudo_refused install_fails make_fails blanks quote prefix_root autoreconf_clean
flags answers root usage dry_run"

# run_rows INSTALL ROW... - Run the named rows against that copy of install.sh.
run_rows() {
  INSTALL=$1
  shift
  for rr_row in "$@"; do
    "row_$rr_row"
  done
}

# mutant NAME LINE_REGEX REPLACEMENT ROW... - Change the one line of install.sh
# in a copy and require a named row to fail on it: the line is guarded by it.
mutant() {
  mu_name=$1
  mu_re=$2
  mu_new=$3
  shift 3
  mu_file=$S/mutant-$mu_name.sh
  sed "s#$mu_re#$mu_new#" "$SRCDIR/install.sh" > "$mu_file"
  if cmp -s "$SRCDIR/install.sh" "$mu_file"; then
    fail "canary-$mu_name" "the line to change is not in install.sh"
    return
  fi
  mu_before=$FAILS
  run_rows "$mu_file" "$@" > "$S/mutant-$mu_name.out"
  if [ "$FAILS" = "$mu_before" ]; then
    FAILS=$((FAILS + 1))
    echo "FAIL: canary-$mu_name: the rows stayed green on a changed install.sh"
  else
    FAILS=$mu_before
  fi
}

# canaries - The mutants and the scanner.
canaries() {
  canary_scan
  mutant dry '^  if \[ "\$OPT_DRY" = 1 \]; then$' '  if false; then' dry_run
  mutant root '^  if \[ "\$(id -u 2>/dev/null)" = 0 \]; then$' '  if false; then' root
  mutant ask '^    (y|Y|yes|YES) ;;$' '    (*) ;;' answers
  mutant stop '^      exit 1$' '      :' install_fails make_fails sudo_refused
  mutant sudo '^    add_step S "\$(make_command) install"$' '    add_step U "$(make_command) install"' prefix_root
  mutant ai '^OPT_AI=0$' 'OPT_AI=1' apt flags
  mutant gmake "^  (pkg|pkg_add|pkgin) printf 'gmake' ;;\$" "  (pkg|pkg_add|pkgin) printf 'make' ;;" freebsd netbsd
  mutant gui '^  if \[ "\$WITH_GUI" = 1 \]; then$' '  if true; then' flags
  mutant quote "^  cf_flags=\"--prefix=\$(quote \"\$PREFIX\")\"\$" '  cf_flags="--prefix=$PREFIX"' blanks
}

SH_BIN=$(command -v "${SH_CMD%% *}")
case $SH_CMD in
(*" "*) SH_BIN="$SH_BIN ${SH_CMD#* }" ;;
esac
write_stub
REAL=$SRCDIR/install.sh
INSTALL=$REAL

if [ ! -f "$REAL" ]; then
  echo "check-install-script: SKIP, no install.sh in $SRCDIR"
  exit 77
fi

sh -n "$REAL" || fail syntax "sh -n refuses install.sh"

# probe_first - One plain run, traced (the shell's -x), before anything else.  When it does not end as
# a plain run of install.sh does, its last lines are printed, so a shell that reads the script another
# way (the pdksh of OpenBSD, where every row failed with a status and no call) tells the log where.
probe_first() {
  pf_sh=$SH_BIN
  SH_BIN="$SH_BIN -x"
  INSTALL=$REAL
  new_row probe 1 apt-get apt-cache sudo make
  run_row Linux '' --yes --dry-run --prefix "$R/pfx"
  SH_BIN=$pf_sh
  if [ "$RC" != 0 ] || ! grep -q "System: Test System probe" "$R/out"; then
    echo "PROBE: a dry run of install.sh ended with status $RC; its output and the last lines of its trace follow"
    sed 's/^/PROBE out: /' "$R/out" | head -n 8
    tail -n 25 "$R/err" | sed 's/^/PROBE trace: /'
  fi
}
if [ "$SELFTEST" = 0 ]; then
  probe_first
fi
canaries
if [ "$SELFTEST" = 0 ]; then
  run_rows "$REAL" $ROWS
  row_home_files
  row_static
fi

if [ "$FAILS" -ne 0 ]; then
  echo "check-install-script: $FAILS failure(s) under $SH_CMD"
  exit 1
fi
echo "check-install-script: OK under $SH_CMD"
exit 0
