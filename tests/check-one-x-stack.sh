#!/bin/sh
# check-one-x-stack.sh -- the editor loads one copy of each library it links.
#
# A graphical build that takes libX11 from one place and Cairo or Pango from
# another loads two copies of a library both need (libcairo, libfontconfig,
# libfreetype, libX11).  An object made by one copy and handed to the other
# crashes: the XQuartz build on macOS died in its first Pango call when
# configure took X11 from /usr/X11 and Pango from Homebrew.
#
#   check-one-x-stack.sh [BINARY]
#
# Row: among the libraries the binary loads, directly and through each
# other, no library name (libcairo.2.dylib and libcairo.so.2 are both
# "libcairo") resolves to two different files.  A binary that links no
# libX11 has nothing to mix and says SKIP; so does a host with neither
# otool nor ldd.
#
# Exit: 0 one copy each, 1 a library loaded twice, 77 skipped.

BINARY=${1:-${WPE_BUILD_BINARY:-./we}}
SKIP=77

[ -x "$BINARY" ] || { echo "check-one-x-stack: SKIP, no binary at $BINARY"; exit $SKIP; }

# real_path PATH -- PATH with its symbolic links resolved, or as given.
real_path() {
  realpath "$1" 2>/dev/null || echo "$1"
}

# otool_closure FILE -- every absolute library path FILE loads, following
# each library's own list (Mach-O records only direct dependencies).
otool_closure() {
  seen=" "
  todo=$1
  while [ -n "$todo" ]; do
    set -- $todo
    file=$1; shift; todo=$*
    for dep in $(otool -L "$file" 2>/dev/null | awk 'NR > 1 && $1 ~ /^\// { print $1 }'); do
      case $seen in *" $dep "*) continue ;; esac
      seen="$seen$dep "
      echo "$dep"
      todo="$todo $dep"
    done
  done
}

# ldd_closure FILE -- every library path the loader resolves for FILE
# (ldd already follows the libraries' own dependencies).
ldd_closure() {
  ldd "$1" 2>/dev/null | awk '$2 == "=>" && $3 ~ /^\// { print $3 }'
}

if command -v otool >/dev/null 2>&1; then
  libs=$(otool_closure "$BINARY")
elif command -v ldd >/dev/null 2>&1; then
  libs=$(ldd_closure "$BINARY")
else
  echo "check-one-x-stack: SKIP, neither otool nor ldd on this host"
  exit $SKIP
fi

echo "$libs" | grep -q 'libX11[.-]' ||
  { echo "check-one-x-stack: SKIP, $BINARY links no libX11"; exit $SKIP; }

pairs=$(for lib in $libs; do
  name=$(basename "$lib" | sed -e 's/\.so.*$//' -e 's/\.[0-9.]*dylib$//')
  echo "$name $(real_path "$lib")"
done | sort -u)

twice=$(echo "$pairs" | awk '{ n[$1]++ } END { for (k in n) if (n[k] > 1) print k }' | sort)
if [ -n "$twice" ]; then
  for name in $twice; do
    echo "check-one-x-stack: FAIL, $name is loaded from two files:"
    echo "$pairs" | awk -v k="$name" '$1 == k { print "  " $2 }'
  done
  exit 1
fi
echo "check-one-x-stack: PASS, $(echo "$pairs" | wc -l | tr -d ' ') libraries, one file each"
exit 0
