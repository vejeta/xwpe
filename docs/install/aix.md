# Installing xwpe on AIX

The terminal editor `wpe` builds and runs on **AIX 7.3**, and its debugger works
with AIX's own `dbx`. The graphical `xwpe` has not been tried there. There is no
package, and `sh install.sh` does not know AIX: the steps below are by hand. The
AI assistant (`--enable-ai`) has not been built there either.

## Build from source

You need GCC, GNU make, `pkg-config`, ncurses, json-c and PCRE2 from the AIX
Toolbox (`/opt/freeware`), the last three with their header files. Start from a
release tarball, which has its `configure` made.

```sh
export PATH=/opt/freeware/bin:$PATH
export OBJECT_MODE=64
export CC="gcc -maix64"
export PKG_CONFIG_PATH=/opt/freeware/lib64/pkgconfig
./configure --without-x CPPFLAGS="-I/opt/freeware/include" \
  LDFLAGS="-L/opt/freeware/lib64 -L/opt/freeware/lib -Wl,-blibpath:/opt/freeware/lib64:/opt/freeware/lib:/usr/lib:/lib"
gmake
```

When `configure` does not find json-c or PCRE2 although their libraries are there,
name them: `JSONC_CFLAGS=-I/opt/freeware/include/json-c JSONC_LIBS=-ljson-c
PCRE2_CFLAGS=-I/opt/freeware/include PCRE2_LIBS=-lpcre2-8`.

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
