# Building xwpe from source

For the per-platform dependency commands, see the install guides:
[Debian/Ubuntu](docs/install/debian.md) &middot;
[Fedora/RHEL](docs/install/fedora.md) &middot;
[openSUSE](docs/install/opensuse.md) &middot;
[Arch](docs/install/arch.md) &middot;
[macOS](docs/install/macos.md) &middot;
[BSD](docs/install/bsd.md) &middot;
[AIX](docs/install/aix.md). This file covers the build itself.

## What xwpe needs

xwpe needs a C compiler, autotools and pkg-config, plus **ncursesw** (required),
**libvterm**, **json-c** and **PCRE2** (`libpcre2-8`, 10.42 or later; Find's
regular expressions run on it, `configure` stops when it is missing). **X11 + Xft + Cairo + Pango** are optional -- only
the graphical `xwpe` uses them; the terminal `wpe` builds without them
(`--without-x`). `--without-xft` and `--without-cairo` leave those two out
of a graphical build: the X11 window then draws with the core font (the
machine needs a fixed-width one such as `8x13`, package `xfonts-base`), and
`--without-cairo` also rules out the native Wayland backend. **GPM** is
optional (Linux-console mouse; not on macOS).

## One command (Linux, macOS or BSD)

```sh
sh install.sh             # deps -> build -> install, after listing every command and asking
sh install.sh --dry-run   # ...or only print what it would run
```

[`install.sh`](install.sh) finds the package manager (apt, dnf, zypper,
pacman, Homebrew, pkg, pkg_add, pkgin), prints every command and which of them
need `sudo`, asks, installs the build dependencies the install pages name
(`docs/install/`), then configures, builds and installs this source. It offers
the system's own xwpe package first where one exists (`apt`, or an AUR helper).
`--yes` skips the question, `--prefix DIR` sets where it installs (default
`/usr/local`, `~/.local` on macOS), `--no-gui` leaves out the X11 libraries,
`--ai` builds the experimental assistant with its sandbox and HTTPS packages
(off by default, as in a plain `configure`). On the BSDs it installs and uses
`gmake`, because their own `make` cannot read automake's files. It never runs as
root by itself, downloads nothing, adds no repository and does not touch your
shell files. On macOS it builds the terminal `wpe` only.

The older [`contrib/setup.sh`](contrib/setup.sh) also builds the XQuartz window
on macOS, handles Gentoo's `emerge`, and adds the environment helper to your
shell profile (`sh contrib/xwpe-env --persist`). Neither script installs the
optional language servers -- those are in [docs/ide-setup.md](docs/ide-setup.md).

## Or do it by hand

The same four steps:

1. **Build** xwpe (this file).
2. **Install** the compilers / language servers you want --
   [docs/ide-setup.md](docs/ide-setup.md).
3. **Wire your shell** so xwpe finds them -- `sh contrib/xwpe-env --persist`;
   see [docs/ide-setup.md](docs/ide-setup.md). **Skip this and the `Alt-Q` LSP
   features report "server not found"** even though you installed them.
4. **Run** a demo -- `wpe docs/examples/c-lsp/main.cpp`.

For a plain editor, step 1 alone is enough; steps 2-4 add the
compiler/debugger/LSP layer.

## Build

Install the dependencies for your platform (see the install guides above), then,
from a git checkout:

```sh
autoreconf -fi   # only from a git checkout
./configure      # --without-x = terminal-only;  --without-gpm = no GPM mouse
make
sudo make install
```

`make install` is part of the normal build, not an afterthought: it installs
`syntax_def` (the syntax-highlighting rules), the in-app help, the option file
and the man page. **Skip it and you get only the built-in C/C++ highlighting and
no Help.**

## What configure reports

The summary at the end of `./configure` has a `platform:` section. Each line
is a system facility configure looked for, and a "no" says what turns off:

- `parent-death signal`: none means a debugger keeps running if the editor is
  killed outright (macOS, NetBSD, OpenBSD).
- `memfd_create`, `timerfd`: no means the Wayland shared-memory pool is an
  unlinked file, or the Wayland backend is not built.
- `linux console`: no means no console keyboard probe and no GPM console check.
- `backtrace`: no means the crash file names the signal only.
- `Find engine`: the PCRE2 version configure found and whether its JIT works
  here. A missing JIT is not an error: Find answers the same, only faster
  with it.
- `library feature macros`: a library's own flags that carry feature macros;
  a WARNING there means they hide declarations on this system.

`libvterm: not probed (needs X11)` means the library was not looked for, not
that it is missing.

## Running from the build tree without installing

Point `XWPE_LIB` at the build directory -- xwpe then loads its data files from
there:

```sh
XWPE_LIB="$(pwd)" ./wpe foo.c       # syntax_def + help + options from the build dir
```

(`XWPE_LIB` overrides the compiled-in install path; export it to make it
permanent -- or let `contrib/xwpe-env` set it, see
[docs/ide-setup.md](docs/ide-setup.md). A `~/.xwpe/syntax_def` copy also works,
but only for highlighting.)

## The install prefix

`--prefix="$HOME/.local"` keeps the whole install (`wpe`, `syntax_def`, the Help
files, the man page) under your home directory, no sudo. For a system-wide
install use `sudo make install` (default prefix `/usr/local`; on Apple Silicon
that directory must already exist and be writable). A bare `make install` with
neither a prefix nor sudo fails with `gmkdir: cannot create directory
'/usr/local/share': Permission denied` -- so pick one of the two. To **skip
installing entirely**, `XWPE_LIB="$(pwd)" ./wpe foo.c` (or `source
contrib/xwpe-env`) runs straight from the build tree with full syntax + Help.
(**GPM is Linux-only**, `--without-gpm` elsewhere; the mouse still works through
the terminal emulator.)

## Running the test suite

`tests/run-tests.sh` runs everything: the C unit tests, the pyte (ncurses,
`wpe`) suite, and the headless X11 GUI (`xwpe`) suite. The X11 step self-skips
when its stack is absent. On macOS the X11 harness needs a few extra tools:

```sh
brew install xdotool xclip netpbm imagemagick                    # X11 test harness
# XQuartz already provides Xvfb, xwd and twm; no separate install needed.
# Pillow + pytest + pyte: install python3-pil python3-pytest python3-pyte, or
# run once with XWPE_TEST_BOOTSTRAP=1 to create tests/.venv from the network.
```

`tests/run-tests.sh --x11` self-skips with a precise reason if any of these are
absent, so installing them is optional unless you want full coverage. See
[tests/README.md](tests/README.md) for the per-tool dependency table and the
macOS notes (twm fallback, ImageMagick 7 / xwdtopnm bridge, `xwpe.altMask`
override).
