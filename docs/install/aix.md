# Installing xwpe on AIX

The terminal editor `wpe` builds and runs on **AIX 7.3**, and its debugger works
with AIX's own `dbx`. The graphical `xwpe` builds there too and works on an X11
display (see below for what it lacks). There is no package, and `sh install.sh`
does not know AIX: the steps below are by hand. The AI assistant
cannot be built there: `configure --enable-ai` stops, because AIX has no
`getentropy`.

## Build from source

You need GCC, GNU make, `pkg-config`, ncurses, json-c and PCRE2 from the AIX
Toolbox (`/opt/freeware`), the last three with their header files. Start from a
release tarball, which has its `configure` made. The graphical editor also needs
the X11 headers and libraries (filesets `X11.adt.include` and `X11.adt.lib`); add
`--without-x` for the terminal editor alone.

```sh
export PATH=/opt/freeware/bin:$PATH
export OBJECT_MODE=64
export CC="gcc -maix64"
export PKG_CONFIG_PATH=/opt/freeware/lib64/pkgconfig
./configure CPPFLAGS="-I/opt/freeware/include" \
  LDFLAGS="-L/opt/freeware/lib64 -L/opt/freeware/lib -Wl,-blibpath:/opt/freeware/lib64:/opt/freeware/lib:/usr/lib:/lib"
gmake
```

When `configure` does not find json-c or PCRE2 although their libraries are there,
name them: `JSONC_CFLAGS=-I/opt/freeware/include/json-c JSONC_LIBS=-ljson-c
PCRE2_CFLAGS=-I/opt/freeware/include PCRE2_LIBS=-lpcre2-8`.

## The graphical editor

`xwpe` was tried on AIX 7.3 with its window on the X server of another machine:
typing, menus by mouse and by Alt, resize, open, save, copy and paste with
another program, and quit all work. AIX has neither Xft, Cairo nor Pango, so the
window is drawn with the X server's own font (`8x13`, in its Unicode form when
the server has it):

- letters and frame lines the font has are drawn; a letter it lacks (Chinese,
  emoji) shows as `?`, and is still typed and saved right;
- a server without the Unicode form shows frames as `+`, `-` and `|`, and only
  the letters of its own `8x13` (with ISO 8859-1: ASCII and é, ñ, ü and the
  like).

Without the fileset that holds `X11/extensions/XKBstr.h`, Ctrl and Alt keys are
read from the first two keyboard layouts only.

Over a slow line (an X server on another continent) the window stays black for a
while at the start: AIX's own X library reads its fonts one at a time there. On a
local network it does not show.

## Debugging with dbx

Breakpoints, steps, Finish function, Go to cursor, watches, the stack, Pause,
crashes and the program's exit code work under `dbx`. What `dbx` can show depends
on the compiler:

- **IBM's `ibm-clang -g`**: lines and values are right. `dbx` finds the caller of a
  function only when that function calls another one.
- **GCC 13**: the stack is whole, but the values of local variables can be wrong.

`dbx` typed by hand says the same in both cases. Set the compiler in
Options > Compiler.

See [BUILDING.md](../../BUILDING.md) for install prefixes and running from the
build tree.
