#!/bin/sh
# check-configure-font-stack.sh -- configure keeps the editor to one font stack
# and honours the user's PKG_CONFIG_PATH.
#
# A Cairo or an Xft that brings its own libfreetype and libfontconfig beside
# the ones in libX11's folder (NetBSD: pkgsrc beside X11R7) makes the editor
# load two copies of each.  configure decides this with three shell functions
# (xwpe_dir_has_font_libs, xwpe_second_font_stack, xwpe_retake_beside_x11).
# This check lifts them out of the generated configure and runs them against
# stand-in .pc files and library folders, with pkg-config's own search path
# narrowed to them.
#
#   check-configure-font-stack.sh [--srcdir DIR]
#
# Rows:
#  1. A cairo of the user's PATH in a folder with no font libraries of its own
#     (a newer Cairo under /opt/x) is not a second stack: it is kept.
#  2. A cairo in a folder with its own font libraries, libX11's folder having
#     them too, is a second stack.
#  3. The look beside libX11 finds no cairo there: it says no, and the user's
#     PKG_CONFIG_PATH is as it was (set, and unset).
#  4. The look beside libX11 finds an xft there: it says yes, takes the flags
#     of that folder, and the path is put back.
#  5. An xft in libX11's own folder is no second stack.
#
# Exit: 0 all rows, 1 a row failed, 77 no configure or no pkg-config.

SKIP=77
SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift 2 ;;
    *) shift ;;
  esac
done

[ -f "$SRCDIR/configure" ] || { echo "check-configure-font-stack: SKIP, no configure in $SRCDIR"; exit $SKIP; }
PKG_CONFIG=$(command -v pkg-config 2>/dev/null) \
  || { echo "check-configure-font-stack: SKIP, no pkg-config"; exit $SKIP; }
export PKG_CONFIG

work=$(mktemp -d "${TMPDIR:-/var/tmp}/xwpe-fontstack.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
fail=0

# say_row OK TEXT -- one row's verdict.
say_row() {
  if [ "$1" = yes ]; then
    echo "ok: $2"
  else
    echo "FAIL: $2"
    fail=1
  fi
}

# make_pc DIR NAME -- a stand-in NAME.pc in DIR/lib/pkgconfig whose libdir is DIR/lib.
make_pc() {
  mkdir -p "$1/lib/pkgconfig"
  {
    echo "libdir=$1/lib"
    echo "Name: $2"
    echo "Description: stand-in"
    echo "Version: 1.0"
    echo "Libs: -L\${libdir} -l$2"
    echo "Cflags: -I$1/include"
  } > "$1/lib/pkgconfig/$2.pc"
}

# make_fonts DIR -- DIR/lib holds a libfreetype and a libfontconfig.
make_fonts() {
  mkdir -p "$1/lib"
  : > "$1/lib/libfreetype.so"
  : > "$1/lib/libfontconfig.so"
}

XD=$work/x11        # libX11's folder, with its own font libraries and an xft
PD=$work/pkgsrc     # another folder with font libraries of its own: cairo and an xft
OD=$work/opt        # a user's newer cairo, no font libraries
make_pc "$XD" x11
make_pc "$XD" xft
make_fonts "$XD"
make_pc "$PD" cairo
make_pc "$PD" xft
make_fonts "$PD"
make_pc "$OD" cairo

# The functions of configure, as it wrote them.
funcs=$(awk '/^xwpe_(dir_has_font_libs|second_font_stack|retake_beside_x11)\(\) \{/ { on = 1 }
             on { print }
             on && /^}/ { on = 0 }' "$SRCDIR/configure")
[ -n "$funcs" ] || { echo "FAIL: no xwpe_second_font_stack in $SRCDIR/configure"; exit 1; }
eval "$funcs"

# Only the stand-ins are known to pkg-config; the user's path comes on top.
PKG_CONFIG_LIBDIR=$XD/lib/pkgconfig
export PKG_CONFIG_LIBDIR
xwpe_x11_libdir=$XD/lib

PKG_CONFIG_PATH=$OD/lib/pkgconfig
export PKG_CONFIG_PATH
if xwpe_second_font_stack cairo; then r=no; else r=yes; fi
say_row $r "a cairo with no font libraries of its own, from the user's path, is kept"

PKG_CONFIG_PATH=$PD/lib/pkgconfig
export PKG_CONFIG_PATH
if xwpe_second_font_stack cairo; then r=yes; else r=no; fi
say_row $r "a cairo with font libraries of its own beside libX11's is a second stack"

# Row 3, with the path set: no cairo beside libX11.
before=$PKG_CONFIG_PATH
if xwpe_retake_beside_x11 "cairo" cairo; then r=no; else r=yes; fi
[ "$PKG_CONFIG_PATH" = "$before" ] || r=no
say_row $r "no cairo beside libX11: no, and the user's PKG_CONFIG_PATH is as it was"

# Row 3, with the path unset.
unset PKG_CONFIG_PATH
if xwpe_retake_beside_x11 "cairo" cairo; then r=no; else r=yes; fi
[ -z "${PKG_CONFIG_PATH+set}" ] || r=no
say_row $r "the same with no PKG_CONFIG_PATH: it stays unset"

# Row 4.
PKG_CONFIG_PATH=$PD/lib/pkgconfig
export PKG_CONFIG_PATH
before=$PKG_CONFIG_PATH
r=no
if xwpe_retake_beside_x11 "xft" xft; then
  case $xwpe_new_libs in *"$XD/lib"*) r=yes ;; esac
  case $xwpe_new_libs in *"$PD/lib"*) r=no ;; esac
fi
[ "$PKG_CONFIG_PATH" = "$before" ] || r=no
say_row $r "an xft beside libX11 is taken with that folder's flags, and the path is put back"

# Row 5.
PKG_CONFIG_PATH=
export PKG_CONFIG_PATH
if xwpe_second_font_stack xft; then r=no; else r=yes; fi
say_row $r "an xft in libX11's own folder is no second stack"

if [ $fail -eq 0 ]; then
  echo "check-configure-font-stack: PASS, 5 rows"
  exit 0
fi
echo "check-configure-font-stack: FAIL"
exit 1
