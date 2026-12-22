#!/bin/sh
# install.sh -- install what xwpe needs, then build and install it from this
# source tree.
#
#   sh install.sh [--yes] [--dry-run] [--prefix DIR] [--no-gui] [--ai]
#                 [--package | --source] [--help]
#
# It finds the system by its package manager and /etc/os-release, tells you in
# full the commands it will run (and which of them need sudo), and asks before
# it runs any.  Where the system has a package of xwpe it offers that too.
#
# It never runs as root by itself (it asks sudo for the steps that need it),
# never pipes anything from the network into a shell, never adds a repository
# and never edits your shell files.  A step that fails stops it, with the
# command and what to do next.
#
# The package names of each system are the table in package_table below; they
# are the names docs/install/*.md give, and tests/check-install-script.sh
# fails when the two drift apart.
#
# For the tests: XWPE_INSTALL_OS_RELEASE names the os-release file to read.

PROG=install.sh
OPT_YES=0
OPT_DRY=0
OPT_PREFIX=
OPT_NO_GUI=0
OPT_AI=0
OPT_ROUTE=ask
NL='
'
STEP_COUNT=0
SYS=
SYS_NAME=
PRIV=
PREFIX=
SRC_DIR=
PKG_KIND=
PKG_CMD=
PKG_NOTE=

say() {
  printf '%s\n' "$*"
}

warn() {
  printf '%s: %s\n' "$PROG" "$*" >&2
}

die() {
  warn "$*"
  exit 1
}

have() {
  command -v "$1" >/dev/null 2>&1
}

usage() {
  cat <<'EOF'
Usage: sh install.sh [options]

Installs what xwpe needs with the system's package manager, then builds and
installs xwpe from this source tree.  It lists every command first (and which
need sudo) and asks before it runs them.

  --yes, -y       do not ask
  --dry-run       print the commands, run nothing, write nothing
  --prefix DIR    install under DIR (absolute path; default /usr/local, or
                  ~/.local on macOS); sudo is used only when DIR is not yours
  --no-gui        build the terminal editor only (no X11 libraries)
  --ai            build the assistant (experimental) with its sandbox and
                  HTTPS packages
  --no-ai         build without the assistant (the default, as a plain
                  configure does)
  --package       use the system's xwpe package when one is offered
  --source        build this source even when a package is offered
  --print-table   print the package table and exit
  --help, -h      this text

On macOS the build is the terminal editor (wpe); the window build is in
docs/install/macos.md.  The script does not touch your shell files: to wire
the Alt-Q tools into your shell, run  sh contrib/xwpe-env --persist.
EOF
}

# parse_args ARGS... - Read the options; a wrong one stops with status 2.
parse_args() {
  while [ $# -gt 0 ]; do
    case $1 in
    (--yes|-y) OPT_YES=1 ;;
    (--dry-run) OPT_DRY=1 ;;
    (--no-gui) OPT_NO_GUI=1 ;;
    (--ai) OPT_AI=1 ;;
    (--no-ai) OPT_AI=0 ;;
    (--package) OPT_ROUTE=package ;;
    (--source) OPT_ROUTE=source ;;
    (--prefix)
      [ $# -ge 2 ] || { warn "--prefix needs a directory"; exit 2; }
      OPT_PREFIX=$2
      shift ;;
    (--prefix=*) OPT_PREFIX=${1#--prefix=} ;;
    (--print-table) package_table; exit 0 ;;
    (--help|-h) usage; exit 0 ;;
    (*) warn "unknown option '$1' (try --help)"; exit 2 ;;
    esac
    shift
  done
}

# package_table - One line per system and role: SYSTEM|ROLE|PACKAGES.
# core: the compiler, the build tools and the libraries every build links.
# gui: the X11 libraries of the window build (left out by --no-gui).
# ai: what holds the assistant's commands in a sandbox (only with --ai).
# tls: the library the assistant's HTTPS backends link, which configure finds
# as libtls or openssl (only with --ai; OpenBSD has libtls in base).
package_table() {
  cat <<'EOF'
apt|core|build-essential autoconf automake pkg-config texinfo libncurses-dev libvterm-dev libjson-c-dev libpcre2-dev libgpm-dev zlib1g-dev librsvg2-bin
apt|gui|libx11-dev libxft-dev libcairo2-dev libpango1.0-dev
apt|ai|bubblewrap passt libseccomp-dev
apt|tls|libssl-dev
dnf|core|gcc make autoconf automake pkgconf-pkg-config texinfo ncurses-devel libvterm-devel json-c-devel pcre2-devel gpm-devel zlib-devel
dnf|gui|libX11-devel libXft-devel cairo-devel pango-devel
dnf|ai|bubblewrap passt libseccomp-devel
dnf|tls|openssl-devel
zypper|core|gcc make autoconf automake pkgconf-pkg-config texinfo ncurses-devel libvterm-devel json-c-devel pcre2-devel gpm-devel zlib-devel
zypper|gui|libX11-devel libXft-devel cairo-devel pango-devel
zypper|ai|bubblewrap passt libseccomp-devel
zypper|tls|libopenssl-devel
pacman|core|base-devel autoconf automake pkgconf texinfo ncurses libvterm json-c pcre2 gpm zlib
pacman|gui|libx11 libxft cairo pango
pacman|ai|bubblewrap passt libseccomp
pacman|tls|openssl
brew|core|autoconf automake pkg-config ncurses libvterm json-c pcre2 texinfo
brew|tls|openssl@3
pkg|core|gmake autoconf automake pkgconf json-c pcre2 libvterm
pkg|gui|cairo pango
pkg|tls|openssl
pkg_add|core|gmake metaauto autoconf%2.73 automake%1.19 json-c pcre2 libvterm
pkg_add|gui|cairo pango
pkgin|core|gmake autoconf automake pkgconf json-c pcre2 libvterm03 ncurses
pkgin|gui|cairo pango
pkgin|tls|openssl
EOF
}

# table_get SYSTEM ROLE - The packages of that row, or nothing.
table_get() {
  package_table | while IFS='|' read -r tg_sys tg_role tg_names; do
    if [ "$tg_sys" = "$1" ] && [ "$tg_role" = "$2" ]; then
      printf '%s' "$tg_names"
    fi
  done
}

# quote WORD - WORD as one shell word, safe to show and to eval.
quote() {
  q_word=$1
  case $q_word in
  (*"'"*) q_word=$(printf '%s' "$q_word" | sed "s/'/'\\\\''/g") ;;
  esac
  printf "'%s'" "$q_word"
}

# system_name - The distribution's own name from os-release, else uname.
system_name() {
  sn_file=${XWPE_INSTALL_OS_RELEASE:-/etc/os-release}
  case $sn_file in
  (/*) ;;
  (*) sn_file=./$sn_file ;;
  esac
  sn_name=
  if [ -r "$sn_file" ]; then
    sn_name=$( . "$sn_file" >/dev/null 2>&1; printf '%s' "${PRETTY_NAME:-${NAME:-}}" )
  fi
  if [ -z "$sn_name" ]; then
    sn_name=$(uname -s 2>/dev/null)
  fi
  printf '%s' "$sn_name"
}

# detect_system - Set SYS to the key of the package table, empty when the
# system has no manager this script knows.
detect_system() {
  os=$(uname -s 2>/dev/null)
  SYS=
  case $os in
  (Darwin) have brew && SYS=brew ;;
  (FreeBSD) have pkg && SYS=pkg ;;
  (OpenBSD) have pkg_add && SYS=pkg_add ;;
  (NetBSD) have pkgin && SYS=pkgin ;;
  (Linux)
    if have apt-get; then
      SYS=apt
    elif have dnf; then
      SYS=dnf
    elif have zypper; then
      SYS=zypper
    elif have pacman; then
      SYS=pacman
    fi ;;
  esac
  SYS_NAME=$(system_name)
}

# say_unknown_system - What to do by hand when no manager was found.
say_unknown_system() {
  say "No package manager this script knows was found (apt, dnf, zypper,"
  say "pacman, brew, pkg, pkg_add, pkgin) on '$SYS_NAME'."
  say "Install a C compiler, make, autoconf, automake, pkg-config, texinfo and"
  say "the development files of ncursesw, PCRE2 (10.42 or later), json-c,"
  say "libvterm and zlib, then build as BUILDING.md says."
}

# find_source_dir - SRC_DIR is the folder of this script; it must hold the
# source, because the script never downloads it.
find_source_dir() {
  SRC_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || die "cannot find the folder of $0"
  if [ ! -f "$SRC_DIR/configure.ac" ]; then
    die "no configure.ac in $SRC_DIR: run install.sh from an xwpe source tree"
  fi
}

# choose_prefix - Fix PREFIX from --prefix or the system's usual place.
choose_prefix() {
  PREFIX=$OPT_PREFIX
  if [ -z "$PREFIX" ]; then
    if [ "$SYS" = brew ]; then
      [ -n "${HOME:-}" ] || die "HOME is not set: give --prefix"
      PREFIX=$HOME/.local
    else
      PREFIX=/usr/local
    fi
  fi
  case $PREFIX in
  (/*) ;;
  (*) die "--prefix needs an absolute path, not '$PREFIX'" ;;
  esac
  case $PREFIX in
  (*"$NL"*) die "--prefix may not hold a new line" ;;
  esac
}

# prefix_needs_priv - True when the prefix, or the folder that would hold it,
# is not writable by this user.
prefix_needs_priv() {
  pnp_dir=$PREFIX
  while [ ! -d "$pnp_dir" ]; do
    pnp_dir=$(dirname -- "$pnp_dir")
  done
  [ ! -w "$pnp_dir" ]
}

# find_priv - PRIV is sudo, else doas, else empty.
find_priv() {
  PRIV=
  if have sudo; then
    PRIV=sudo
  elif have doas; then
    PRIV=doas
  fi
}

# add_step WHO COMMAND - Append a step; WHO is U (you) or S (needs sudo).
add_step() {
  STEP_COUNT=$((STEP_COUNT + 1))
  eval "STEP_WHO_$STEP_COUNT=\$1"
  eval "STEP_CMD_$STEP_COUNT=\$2"
}

# step_text N - The step as it is shown and run, with sudo where it needs it.
step_text() {
  eval "st_who=\$STEP_WHO_$1"
  eval "st_cmd=\$STEP_CMD_$1"
  if [ "$st_who" = S ]; then
    printf '%s %s' "${PRIV:-sudo}" "$st_cmd"
  else
    printf '%s' "$st_cmd"
  fi
}

# step_needs_priv - True when any step needs sudo.
step_needs_priv() {
  snp_i=1
  while [ "$snp_i" -le "$STEP_COUNT" ]; do
    eval "snp_who=\$STEP_WHO_$snp_i"
    [ "$snp_who" = S ] && return 0
    snp_i=$((snp_i + 1))
  done
  return 1
}

# cpu_count - The number of processors, 1 when the system does not say.
cpu_count() {
  j_n=$(getconf _NPROCESSORS_ONLN 2>/dev/null)
  case $j_n in
  (''|*[!0-9]*|0) j_n=1 ;;
  esac
  printf '%s' "$j_n"
}

# make_command - gmake on the BSDs (the automake files use GNU make syntax
# their own make cannot read), make elsewhere.
make_command() {
  case $SYS in
  (pkg|pkg_add|pkgin) printf 'gmake' ;;
  (*) printf 'make' ;;
  esac
}

# install_verb - The package manager's install command for the dependencies.
install_verb() {
  case $SYS in
  (apt) printf 'apt-get install -y' ;;
  (dnf) printf 'dnf install -y' ;;
  (zypper) printf 'zypper install -y' ;;
  (pacman) printf 'pacman -S --needed --noconfirm' ;;
  (brew) printf 'brew install' ;;
  (pkg) printf 'pkg install -y' ;;
  (pkg_add) printf 'pkg_add -I' ;;
  (pkgin) printf 'pkgin -y install' ;;
  esac
}

# dependency_names - The packages to install: core, the window libraries
# unless the build has no window, the sandbox packages unless no assistant.
dependency_names() {
  dn_list=$(table_get "$SYS" core)
  if [ "$WITH_GUI" = 1 ]; then
    dn_list="$dn_list $(table_get "$SYS" gui)"
  fi
  if [ "$OPT_AI" = 1 ]; then
    dn_list="$dn_list $(table_get "$SYS" ai) $(table_get "$SYS" tls)"
  fi
  printf '%s' "$dn_list"
}

# configure_flags - The configure options for this system and the choices.
configure_flags() {
  cf_flags="--prefix=$(quote "$PREFIX")"
  if [ "$WITH_GUI" = 0 ]; then
    cf_flags="$cf_flags --without-x"
  fi
  case $SYS in
  (brew) cf_flags="$cf_flags --without-gpm" ;;
  (pkg|pkg_add|pkgin) cf_flags="$cf_flags --without-gpm --disable-dependency-tracking" ;;
  esac
  if [ "$OPT_AI" = 1 ]; then
    cf_flags="$cf_flags --enable-ai"
  fi
  printf '%s' "$cf_flags"
}

# plan_source_steps - Dependencies, then configure, make and make install.
plan_source_steps() {
  ps_deps=$(dependency_names)
  ps_who=S
  if [ "$SYS" = brew ]; then
    ps_who=U
  fi
  # The names come from the table, never from the user: no quoting needed.
  add_step "$ps_who" "$(install_verb) $ps_deps"
  if [ ! -x "$SRC_DIR/configure" ]; then
    add_step U "autoreconf -fi"
  fi
  if [ -f "$SRC_DIR/Makefile" ]; then
    add_step U "$(make_command) clean"
  fi
  ps_conf="./configure $(configure_flags)"
  if [ "$SYS" = brew ]; then
    ps_pc="\$(brew --prefix ncurses)/lib/pkgconfig"
    if [ "$OPT_AI" = 1 ]; then
      ps_pc="$ps_pc:\$(brew --prefix openssl@3)/lib/pkgconfig"
    fi
    ps_conf="PKG_CONFIG_PATH=\"$ps_pc:\${PKG_CONFIG_PATH:-}\" $ps_conf"
  fi
  add_step U "$ps_conf"
  add_step U "$(make_command) -j$(cpu_count)"
  if prefix_needs_priv; then
    add_step S "$(make_command) install"
  else
    add_step U "$(make_command) install"
  fi
}

# find_package - Set PKG_KIND, PKG_CMD and PKG_NOTE when the system's own
# archive (or, on Arch, an AUR helper already installed) has xwpe.
find_package() {
  PKG_KIND=
  PKG_CMD=
  PKG_NOTE=
  case $SYS in
  (apt)
    if have apt-cache && apt-cache show xwpe >/dev/null 2>&1; then
      fp_ver=$(apt-cache policy xwpe 2>/dev/null | sed -n 's/^ *Candidate: //p')
      if [ "$fp_ver" != "(none)" ]; then
        PKG_KIND=S
        PKG_CMD='apt-get install -y xwpe'
        PKG_NOTE="your archive has xwpe ${fp_ver:-(version unknown)}, which may be older than this source"
      fi
    fi ;;
  (pacman)
    for fp_helper in yay paru; do
      if have "$fp_helper"; then
        PKG_KIND=U
        PKG_CMD="$fp_helper -S xwpe"
        PKG_NOTE="xwpe is on the AUR and $fp_helper is installed (it asks sudo itself)"
        break
      fi
    done ;;
  esac
}

# say_no_package - Why no package is offered, from docs/install/.
say_no_package() {
  case $SYS in
  (brew) say "A Homebrew tap has xwpe (docs/install/macos.md); this script adds no tap." ;;
  (dnf) say "No Fedora package yet (docs/install/fedora.md): building from this source." ;;
  (zypper) say "No openSUSE package in your repositories yet (docs/install/opensuse.md): building from this source." ;;
  (pkg|pkg_add|pkgin) say "The BSD ports still carry the old 1.5.30a (docs/install/bsd.md): building from this source." ;;
  (*) say "No xwpe package found for this system: building from this source." ;;
  esac
}

# ask PROMPT - Read one answer line; empty when there is none.
ask() {
  printf '%s ' "$1"
  ask_answer=
  read -r ask_answer || ask_answer=
}

# choose_route - Set ROUTE to package or source.
choose_route() {
  ROUTE=source
  if [ -z "$PKG_CMD" ]; then
    if [ "$OPT_ROUTE" = package ]; then
      die "--package: no package of xwpe is offered on $SYS_NAME"
    fi
    say_no_package
    return
  fi
  say "Package: $PKG_NOTE."
  case $OPT_ROUTE in
  (package) ROUTE=package ;;
  (source) ROUTE=source ;;
  (ask)
    if [ "$OPT_YES" = 1 ] || [ "$OPT_DRY" = 1 ]; then
      say "Building this source (add --package to use the package instead)."
    else
      ask "Install the package (p) or build this source (s)? [s]"
      case $ask_answer in
      (p|P|package) ROUTE=package ;;
      esac
    fi ;;
  esac
}

# print_plan - Every command, in order, and which need sudo.
print_plan() {
  say ""
  if [ "$ROUTE" = source ]; then
    say "In $(quote "$SRC_DIR"):"
  fi
  pp_i=1
  while [ "$pp_i" -le "$STEP_COUNT" ]; do
    say "  $(step_text "$pp_i")"
    pp_i=$((pp_i + 1))
  done
  say ""
  if step_needs_priv; then
    say "The lines that start with ${PRIV:-sudo} run as root; the others run as you."
  else
    say "Every line runs as you; none needs sudo."
  fi
}

# check_priv - Stop when a step needs sudo and the system has neither sudo
# nor doas (a dry run only warns).
check_priv() {
  if step_needs_priv && [ -z "$PRIV" ]; then
    if [ "$OPT_DRY" = 1 ]; then
      warn "no sudo or doas found: the lines marked sudo could not run here"
    else
      die "a step needs root and neither sudo nor doas is installed: install one, or run the sudo lines yourself as root"
    fi
  fi
}

# run_steps - Run each step; the first failure stops with what to do.
run_steps() {
  rs_i=1
  while [ "$rs_i" -le "$STEP_COUNT" ]; do
    eval "rs_who=\$STEP_WHO_$rs_i"
    eval "rs_cmd=\$STEP_CMD_$rs_i"
    say "==> $(step_text "$rs_i")"
    if [ "$rs_who" = S ]; then
      eval "$PRIV $rs_cmd"
    else
      eval "$rs_cmd"
    fi
    rs_status=$?
    if [ "$rs_status" -ne 0 ]; then
      warn "step $rs_i failed with status $rs_status:"
      warn "  $(step_text "$rs_i")"
      if [ "$rs_who" = S ]; then
        warn "Check that $PRIV works for you, or run that line yourself as root, then run install.sh again."
      else
        warn "Read the messages above, fix the cause, then run install.sh again; finished steps are safe to repeat."
      fi
      exit 1
    fi
    rs_i=$((rs_i + 1))
  done
}

# say_done - Where it went and what is left to you.
say_done() {
  say ""
  if [ "$ROUTE" = package ]; then
    say "Done. Run: wpe file.c"
    return
  fi
  say "Done. xwpe is under $PREFIX."
  case ":${PATH:-}:" in
  (*":$PREFIX/bin:"*) ;;
  (*) say "Add $PREFIX/bin to your PATH to run wpe; this script does not edit your shell files." ;;
  esac
  say "Run: wpe file.c"
  say "For the Alt-Q tools in your shell: sh contrib/xwpe-env --persist (edits your profile)."
}

main() {
  parse_args "$@"
  if [ "$(id -u 2>/dev/null)" = 0 ]; then
    die "do not run as root: the script asks sudo for the steps that need it"
  fi
  find_source_dir
  detect_system
  if [ -z "$SYS" ]; then
    say_unknown_system
    exit 1
  fi
  say "System: $SYS_NAME (package manager: $SYS)"
  WITH_GUI=1
  if [ "$OPT_NO_GUI" = 1 ]; then
    WITH_GUI=0
  fi
  if [ "$SYS" = brew ]; then
    WITH_GUI=0
    say "macOS: building the terminal editor (wpe); the window build is in docs/install/macos.md."
  fi
  if [ "$OPT_AI" = 1 ]; then
    say "Assistant: on (experimental; its sandbox and HTTPS packages are included). --no-ai leaves it out."
  else
    say "Assistant: off, as in a plain configure. --ai builds it, with its sandbox and HTTPS packages."
  fi
  find_priv
  find_package
  choose_route
  if [ "$ROUTE" = package ]; then
    if [ -n "$OPT_PREFIX" ] || [ "$OPT_NO_GUI" = 1 ] || [ "$OPT_AI" = 1 ]; then
      warn "the package is installed as the system builds it: --prefix, --no-gui and --ai are ignored"
    fi
    add_step "$PKG_KIND" "$PKG_CMD"
  else
    choose_prefix
    plan_source_steps
  fi
  print_plan
  check_priv
  if [ "$OPT_DRY" = 1 ]; then
    say "Dry run: nothing was run and nothing was written."
    exit 0
  fi
  if [ "$OPT_YES" = 0 ]; then
    ask "Run these commands now? [y/N]"
    case $ask_answer in
    (y|Y|yes|YES) ;;
    (*) say "Nothing was run."; exit 1 ;;
    esac
  fi
  if [ "$ROUTE" = source ]; then
    cd "$SRC_DIR" || die "cannot enter $SRC_DIR"
  fi
  run_steps
  say_done
}

main "$@"
