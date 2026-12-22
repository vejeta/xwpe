#!/bin/sh
# check-install-pages.sh -- install.sh and the install pages name the same
# packages.
#
# install.sh holds one table of package names per system (sh install.sh
# --print-table).  docs/install/*.md give the same names in the command a
# reader copies, and README.md repeats the Debian one.  A name changed in one
# place and not the other sends the script and the reader to different
# packages, so this script reads the command out of each page and compares:
#
#   the core and gui rows of a system are, as a set, the packages of that
#     page's from-source command (apt, dnf, zypper, pacman, brew, and the
#     three BSD lines of bsd.md);
#   README.md's Debian command names the apt set;
#   every ai row package is named in its page, as a word of its own;
#   every page, README.md and BUILDING.md name install.sh, and README.md does
#     it before its table of platforms.
#
# A page whose command cannot be found is a finding, never a pass: the page
# was reworded and nothing was compared.
#
#   check-install-pages.sh [--srcdir DIR] [--selftest]
#
# The canaries change a copy of the table and of the pages (a package added,
# a package gone, a command reworded, the install.sh sentence gone, an ai
# package not named) and require the finding each time, and none on the
# unchanged copy.  --selftest runs only them.
#
# Exit: 0 clean, 1 a finding or a blind canary, 77 no install.sh (a tree
# without it has nothing to compare).

SRCDIR=${srcdir:-$(dirname "$0")/..}
SELFTEST=0
while [ $# -gt 0 ]; do
  case $1 in
  (--srcdir) shift; SRCDIR=$1 ;;
  (--selftest) SELFTEST=1 ;;
  (*) echo "check-install-pages: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir install-pages 1
S=$WORK
SYSTEMS="apt dnf zypper pacman brew pkg pkg_add pkgin"

# page_for SYSTEM - The page that gives that system's command.
page_for() {
  case $1 in
  (apt) echo debian.md ;;
  (dnf) echo fedora.md ;;
  (zypper) echo opensuse.md ;;
  (pacman) echo arch.md ;;
  (brew) echo macos.md ;;
  (*) echo bsd.md ;;
  esac
}

# start_for SYSTEM - A regular expression for the first line of its command.
start_for() {
  case $1 in
  (apt) echo '^sudo apt install build-essential' ;;
  (dnf) echo '^sudo dnf install gcc' ;;
  (zypper) echo '^sudo zypper install gcc' ;;
  (pacman) echo '^sudo pacman -S --needed' ;;
  (brew) echo '^brew install autoconf' ;;
  (pkg) echo '^# FreeBSD:' ;;
  (pkg_add) echo '^# OpenBSD:' ;;
  (pkgin) echo '^# NetBSD:' ;;
  esac
}

# command_words FILE START_RE - The package words of the command that starts
# at the first line matching START_RE, sorted, one a line: the words after
# install, -S or pkg_add, without options, up to a "(" comment.  A line that
# ends in a backslash continues.
command_words() {
  awk -v pat="$2" '
    function take(line,   n, w, i, on) {
      n = split(line, w, " ")
      on = 0
      for (i = 1; i <= n; i++) {
        if (substr(w[i], 1, 1) == "(") break
        if (on && substr(w[i], 1, 1) != "-") print w[i]
        if (w[i] == "install" || w[i] == "-S" || w[i] == "pkg_add") on = 1
      }
    }
    BEGIN { collecting = 0; done = 0 }
    done { next }
    {
      line = $0
      cont = (substr(line, length(line), 1) == "\\")
      if (cont) line = substr(line, 1, length(line) - 1)
      if (collecting) { acc = acc " " line }
      else if (line ~ pat) { acc = line; collecting = 1 }
      else next
      if (!cont) { take(acc); done = 1 }
    }' "$1" | sort -u
}

# table_words TABLE SYSTEM - The core and gui packages of the system, sorted.
table_words() {
  awk -F'|' -v s="$2" '$1 == s && ($2 == "core" || $2 == "gui") {
    n = split($3, a, " "); for (i = 1; i <= n; i++) print a[i] }' "$1" | sort -u
}

# ai_words TABLE SYSTEM - The ai and tls packages of the system.
ai_words() {
  awk -F'|' -v s="$2" '$1 == s && ($2 == "ai" || $2 == "tls") {
    n = split($3, a, " "); for (i = 1; i <= n; i++) print a[i] }' "$1"
}

# names_word FILE WORD - True when FILE holds WORD as a word of its own (not
# as part of a longer package name).
names_word() {
  grep -E "(^|[^A-Za-z0-9._+-])$2([^A-Za-z0-9._+-]|\$)" "$1" > /dev/null
}

# compare_sets WHAT TABLE_WORDS PAGE_WORDS - Findings for each name only on
# one side.
compare_sets() {
  printf '%s\n' "$2" > "$S/cs.t"
  printf '%s\n' "$3" > "$S/cs.p"
  comm -23 "$S/cs.t" "$S/cs.p" | while read -r cs_w; do
    echo "$1: '$cs_w' is in install.sh and not in the page"
  done
  comm -13 "$S/cs.t" "$S/cs.p" | while read -r cs_w; do
    echo "$1: '$cs_w' is in the page and not in install.sh"
  done
}

# flavor_findings TABLE CIVERSIONS - The OpenBSD autotools carry the version
# flavors tests/ci-versions.txt records (the ones the BSD CI installs), so a
# version bump there cannot leave the script on an old flavor unseen.
flavor_findings() {
  for ff_tool in autoconf automake; do
    ff_ver=$(awk -F'|' -v k="pkg-openbsd-$ff_tool" '$1 == k { print $2 }' "$2")
    if [ -z "$ff_ver" ]; then
      echo "ci-versions: no pkg-openbsd-$ff_tool line"
      continue
    fi
    table_words "$1" pkg_add | grep -x -F -- "$ff_tool%$ff_ver" > /dev/null \
      || echo "pkg_add: the table lacks $ff_tool%$ff_ver of tests/ci-versions.txt"
  done
}

# findings TABLE DOCS README BUILDING CIVERSIONS - The findings, one a line,
# for the table, the pages folder, the README, BUILDING.md and the version
# record given.
findings() {
  f_table=$1
  f_docs=$2
  f_readme=$3
  f_building=$4
  flavor_findings "$f_table" "$5"
  for f_sys in $SYSTEMS; do
    f_page=$f_docs/$(page_for "$f_sys")
    f_got=$(command_words "$f_page" "$(start_for "$f_sys")")
    if [ -z "$f_got" ]; then
      echo "$f_sys: no install command found in $f_page"
      continue
    fi
    compare_sets "$f_sys" "$(table_words "$f_table" "$f_sys")" "$f_got"
    for f_ai in $(ai_words "$f_table" "$f_sys"); do
      names_word "$f_page" "$f_ai" || echo "$f_sys: ai package '$f_ai' is not named in the page"
    done
    grep -F "install.sh" "$f_page" > /dev/null || echo "$f_sys: the page does not name install.sh"
  done
  f_rd=$(command_words "$f_readme" "$(start_for apt)")
  if [ -z "$f_rd" ]; then
    echo "README: no Debian command found"
  else
    compare_sets "README apt" "$(table_words "$f_table" apt)" "$f_rd"
  fi
  grep -F "install.sh" "$f_building" > /dev/null || echo "BUILDING.md does not name install.sh"
  f_at=$(grep -n -F "install.sh" "$f_readme" | head -n 1 | cut -d: -f1)
  f_tab=$(grep -n -F "| Platform |" "$f_readme" | head -n 1 | cut -d: -f1)
  if [ -z "$f_at" ] || [ -z "$f_tab" ] || [ "$f_at" -gt "$f_tab" ]; then
    echo "README does not name install.sh before its table of platforms"
  fi
}

# plant_copy DIR - Copy the table, the pages, README.md and BUILDING.md of the
# tree to DIR (table.txt, docs/, README.md, BUILDING.md).
plant_copy() {
  mkdir -p "$1/docs" || exit 1
  sh "$SRCDIR/install.sh" --print-table > "$1/table.txt"
  for pc_p in debian fedora opensuse arch macos bsd; do
    cp "$SRCDIR/docs/install/$pc_p.md" "$1/docs/"
  done
  cp "$SRCDIR/README.md" "$SRCDIR/BUILDING.md" "$SRCDIR/tests/ci-versions.txt" "$1/"
}

# run_findings DIR - The findings of a planted copy.
run_findings() {
  findings "$1/table.txt" "$1/docs" "$1/README.md" "$1/BUILDING.md" "$1/ci-versions.txt"
}

# canary NAME WANT - Count the findings of the planted copy NAME, and fail
# unless one holds WANT (an empty WANT: none at all).
canary() {
  c_out=$(run_findings "$S/$1")
  if [ -z "$2" ]; then
    if [ -n "$c_out" ]; then
      echo "FAIL: canary $1: findings on an unchanged copy: $c_out"
      CFAIL=1
    fi
    return
  fi
  if ! printf '%s\n' "$c_out" | grep -F -- "$2" > /dev/null; then
    echo "FAIL: canary $1: no finding with '$2' (got: $c_out)"
    CFAIL=1
  fi
}

# canaries - Each change to a copy must be named; the copy as it is must not.
canaries() {
  CFAIL=0
  plant_copy "$S/same"
  canary same ""
  plant_copy "$S/extra"
  sed 's/^apt|core|build-essential /apt|core|build-essential extra-package /' "$S/extra/table.txt" > "$S/extra/t2"
  cp "$S/extra/t2" "$S/extra/table.txt"
  canary extra "'extra-package' is in install.sh and not in the page"
  plant_copy "$S/gone"
  sed 's/ libpcre2-dev / /' "$S/gone/docs/debian.md" > "$S/gone/d2"
  cp "$S/gone/d2" "$S/gone/docs/debian.md"
  canary gone "'libpcre2-dev' is in install.sh and not in the page"
  plant_copy "$S/readme"
  sed 's/ libvterm-dev / /' "$S/readme/README.md" > "$S/readme/r2"
  cp "$S/readme/r2" "$S/readme/README.md"
  canary readme "README apt: 'libvterm-dev' is in install.sh and not in the page"
  plant_copy "$S/reword"
  sed 's/^sudo dnf install gcc/sudo dnf install -y gcc/' "$S/reword/docs/fedora.md" > "$S/reword/f2"
  cp "$S/reword/f2" "$S/reword/docs/fedora.md"
  canary reword "dnf: no install command found"
  plant_copy "$S/bsd"
  sed 's/ pcre2 / pcre /' "$S/bsd/docs/bsd.md" > "$S/bsd/b2"
  cp "$S/bsd/b2" "$S/bsd/docs/bsd.md"
  canary bsd "pkg: 'pcre' is in the page and not in install.sh"
  plant_copy "$S/sentence"
  sed 's/install\.sh/the script/g' "$S/sentence/docs/arch.md" > "$S/sentence/a2"
  cp "$S/sentence/a2" "$S/sentence/docs/arch.md"
  canary sentence "pacman: the page does not name install.sh"
  plant_copy "$S/ai"
  sed 's/bubblewrap/bwrap/g' "$S/ai/docs/arch.md" > "$S/ai/a2"
  cp "$S/ai/a2" "$S/ai/docs/arch.md"
  canary ai "pacman: ai package 'bubblewrap' is not named in the page"
  plant_copy "$S/flavor"
  sed 's/^pkg-openbsd-autoconf|2\.73|/pkg-openbsd-autoconf|2.74|/' "$S/flavor/ci-versions.txt" > "$S/flavor/c2"
  cp "$S/flavor/c2" "$S/flavor/ci-versions.txt"
  canary flavor "pkg_add: the table lacks autoconf%2.74"
  plant_copy "$S/gmake"
  sed 's/pkg install gmake /pkg install /' "$S/gmake/docs/bsd.md" > "$S/gmake/b2"
  cp "$S/gmake/b2" "$S/gmake/docs/bsd.md"
  canary gmake "pkg: 'gmake' is in install.sh and not in the page"
  plant_copy "$S/tls"
  sed 's/`libssl-dev`/`libssl`/' "$S/tls/docs/debian.md" > "$S/tls/d2"
  cp "$S/tls/d2" "$S/tls/docs/debian.md"
  canary tls "apt: ai package 'libssl-dev' is not named in the page"
  plant_copy "$S/late"
  sed 's/install\.sh/the script/' "$S/late/README.md" > "$S/late/r2"
  cp "$S/late/r2" "$S/late/README.md"
  canary late "README does not name install.sh before its table"
  return $CFAIL
}

if [ ! -f "$SRCDIR/install.sh" ]; then
  echo "check-install-pages: SKIP, no install.sh in $SRCDIR"
  exit 77
fi

canaries || exit 1
if [ "$SELFTEST" = 1 ]; then
  echo "check-install-pages: canaries OK"
  exit 0
fi

out=$(findings "$S/same/table.txt" "$SRCDIR/docs/install" "$SRCDIR/README.md" "$SRCDIR/BUILDING.md" "$SRCDIR/tests/ci-versions.txt")
if [ -n "$out" ]; then
  printf '%s\n' "$out" | sed 's/^/FAIL: /'
  echo "check-install-pages: findings above"
  exit 1
fi
echo "check-install-pages: OK"
exit 0
