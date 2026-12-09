#!/bin/sh
# check-shim-hooks.sh -- every libx11-compat hook is one configure links.
#
# The editor calls the libx11-compat functions it knows (we_xterm.c) through
# weak references, so a build against a real libX11, which has none of them,
# links and the hooks do nothing there.  configure owns how that links: its
# xwpe_shim_hooks list is what it tells a Mach-O linker to leave unresolved
# (-Wl,-U).  A hook declared in a source and missing from the list still
# links on Linux, where an ELF linker leaves any absent weak reference to the
# loader, and breaks the XQuartz build on macOS.
#
#   check-shim-hooks.sh [--srcdir DIR]
#
# Row: the weak functions the product sources (*.c, *.h at the top of the
# tree) declare and the names in configure.ac's xwpe_shim_hooks are the same
# set, and neither is empty.
#
# Exit: 0 pass, 1 the two sets differ.

SRCDIR=${srcdir:-$(dirname "$0")/..}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift ;;
    *) echo "usage: check-shim-hooks.sh [--srcdir DIR]" >&2; exit 2 ;;
  esac
  shift
done

# declared_weak_functions FILE... -- the name of each function an extern
# declaration marks __attribute__((weak)); the declaration may span lines up
# to its ";".
declared_weak_functions() {
  awk '
    FNR == 1 { stmt = ""; inside = 0 }
    /^[ \t]*extern[ \t]/ { inside = 1 }
    inside {
      stmt = stmt " " $0
      if (index($0, ";") == 0) next
      inside = 0
      if (stmt ~ /__attribute__ *\(\( *weak *\)\)/ && stmt ~ /\(/) {
        head = stmt
        sub(/\(.*/, "", head)
        n = split(head, words, /[^A-Za-z0-9_]+/)
        while (n > 0 && words[n] == "") n--
        if (n > 0) print words[n]
      }
      stmt = ""
    }' "$@"
}

# configured_hooks -- the names in configure.ac's xwpe_shim_hooks="..." line.
configured_hooks() {
  awk -F'"' '/^xwpe_shim_hooks="/ { print $2 }' "$SRCDIR/configure.ac" |
    tr ' ' '\n' | awk 'NF'
}

declared=$(declared_weak_functions "$SRCDIR"/*.c "$SRCDIR"/*.h | sort -u)
configured=$(configured_hooks | sort -u)

status=0
if [ -z "$configured" ]; then
  echo "check-shim-hooks: FAIL, configure.ac has no xwpe_shim_hooks list"
  status=1
fi
if [ -z "$declared" ]; then
  echo "check-shim-hooks: FAIL, no weak declaration found in $SRCDIR (a blind scan)"
  status=1
fi
for name in $declared; do
  echo "$configured" | grep -qx "$name" ||
    { echo "check-shim-hooks: FAIL, $name is declared weak and missing from xwpe_shim_hooks"; status=1; }
done
for name in $configured; do
  echo "$declared" | grep -qx "$name" ||
    { echo "check-shim-hooks: FAIL, xwpe_shim_hooks names $name and no source declares it weak"; status=1; }
done
[ $status -eq 0 ] && echo "check-shim-hooks: PASS, $(echo $declared)"
exit $status
