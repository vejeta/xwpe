# Installing xwpe on the BSDs (FreeBSD / OpenBSD / NetBSD)

Since 1.6.6 xwpe builds and links the **full X11 build** on **FreeBSD**,
**OpenBSD** and **NetBSD** (tried on 15.1, 8.0 and 11.1), and the console mouse
in `wpe` works over SSH on all three. The portability lives in `configure.ac`
(it links `libexecinfo` for `backtrace()` when the system has it -- on
OpenBSD `pkg_add libexecinfo` adds one address without a function's name to the
crash file, no whole backtrace; without it the file names the signal only -- falls back to the base `curses` /
accepts `ncurses.pc`, detects a usable `-std` flag, and takes the `vterm03`
module name) plus a `<sys/ioctl.h>` include and a terminfo-independent SGR mouse
decoder -- all no-ops on Linux.

## Build from source

Build it like any autotools project, with the platform's package manager for the
deps and `--without-gpm` (GPM is Linux-only); X is in the base system:

`sh install.sh` in a source checkout runs these steps for you: it lists every
command first (with `sudo` or `doas` where it needs root) and asks.

```sh
# FreeBSD:  pkg install gmake autoconf automake pkgconf cairo pango json-c pcre2 libvterm
# OpenBSD:  pkg_add -I gmake metaauto autoconf%2.73 automake%1.19 cairo pango json-c pcre2 libvterm   (curses is base)
# NetBSD:   pkgin install gmake autoconf automake pkgconf cairo pango json-c pcre2 libvterm03 ncurses
autoreconf -fi
./configure --without-gpm --disable-dependency-tracking   # add --without-x for the terminal-only wpe
gmake
```

On NetBSD the system's X11R7 has libX11, Xft, fontconfig and freetype, and
pkgsrc's Cairo and Pango have a fontconfig and a freetype of their own: an
editor linked with both would load two copies of each and could crash.
`./configure` takes care of it: it uses your `PKG_CONFIG_PATH` as it is, and
where Xft or Cairo would bring a second copy it looks for them beside libX11,
else leaves them out and says so on its `Xft:` and `Cairo:` lines. You get
smooth fonts with the system's Xft and the core font where Cairo was left out.
`--with-xft` or `--with-cairo` keeps what you asked for and only warns.

The debugger needs gdb 7.5 or later: the editor tells gdb which folders it may
load scripts from, and a folder's own gdb scripts never run behind your back.
OpenBSD's base gdb is 6.3 and cannot take that setting, so the start stops and
says the gdb is too old. `pkg_add gdb` installs the newer one as `egdb`, and the
editor starts `egdb` before `gdb` on OpenBSD whenever it is there: as the
debugger, as the debug adapter and to ask which folders you trust.

On FreeBSD the system drops the last text of a program that prints and ends at
once under gdb. The editor holds the program at its end until that text is
read. This needs a gdb with Python, which the package `gdb` has; with another,
stop at a breakpoint on the program's last line to read it all. A program that
makes the exit system call itself, not through the C library, is not held.
Under Run (Ctrl-F9) and jdb a small process of the editor's holds the
program's terminal until that text is read; it ends with the run.
A Pause on FreeBSD while your program waits in a call (`read`, `sleep`, `open`)
ends that call with "Interrupted system call" (`EINTR`) when the program goes on.
On NetBSD only a `sleep` ends so; on Linux every call goes on waiting. gdb alone
does the same.

The BSDs' own `make` cannot read the dependency files automake writes, so
build with `gmake` and `--disable-dependency-tracking`.

See [BUILDING.md](../../BUILDING.md) for install prefixes and running from the
build tree, and [docs/ide-setup.md](../ide-setup.md) for the `Alt-Q` IDE layer.

The review's commit (`c`) needs git 2.31 or later; the pane says so when the
git is older, and nothing is staged.

An assistant build (`./configure --enable-ai`) has no sandbox for the
assistant's commands on the BSDs: the header says `UNCONTAINED`, Options > AI
shows `none (<system>): environment and limits only` under its Containment
radio, and the mode Strict refuses to start them.

The assistant reaches HTTPS backends (Claude, OpenAI, Groq) through `libtls`
(in the OpenBSD base system) or `openssl` (`pkg install openssl`,
`pkgin install openssl`); without either only plain-HTTP backends such as
Ollama work.

## Ports

All three BSDs have xwpe 1.6.9 in their ports:
[FreeBSD `devel/xwpe`](https://www.freshports.org/devel/xwpe/),
[OpenBSD `editors/xwpe`](https://openports.pl/path/editors/xwpe) and
[NetBSD pkgsrc `editors/xwpe`](https://pkgsrc.se/editors/xwpe).

`pkg install xwpe`, `pkg_add xwpe` or `pkgin install xwpe` installs the version
your release's packages were built from. That can still be 1.5.30a, from before
the portability fixes (pkgsrc's quarterly branches 2026Q2 and 2026Q3 have it);
build the port or the source then.
