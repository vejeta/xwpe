# Installing xwpe on Arch Linux

xwpe is on the **AUR**: [aur.archlinux.org/packages/xwpe](https://aur.archlinux.org/packages/xwpe).
With an AUR helper:

```sh
yay -S xwpe          # or: paru -S xwpe
```

Or build from source directly.

## Build from source

`sh install.sh` in a source checkout does the steps below: it lists every
command first, asks, and offers the AUR package when `yay` or `paru` is
installed.

```sh
sudo pacman -S --needed base-devel autoconf automake pkgconf texinfo \
  ncurses libx11 libxft cairo pango libvterm json-c pcre2 gpm zlib
autoreconf -fi && ./configure && make && sudo make install
```

(On Arch the development headers ship with the main packages, so there are no
separate `-devel` packages.) For a console-only build drop the X libraries and
pass `--without-x` -- only `ncurses` plus the build tools are then required.

The review's commit (`c`) needs git 2.31 or later (Arch has it).

An assistant build (`./configure --enable-ai`) holds the assistant's commands
in a sandbox: install `bubblewrap` (and `passt`, for the web switch) and, to
build the helper's system call filter, `libseccomp`. Options > AI shows what
this machine can hold under its Containment radio.

The assistant reaches HTTPS backends (Claude, OpenAI, Groq) only when
`openssl` is installed at configure time; without it only plain-HTTP
backends such as Ollama work.

Run it:

```sh
wpe file.c          # terminal mode
xwpe file.c         # X11 mode
```

`make install` installs the syntax-highlighting rules, the in-app Help, the
option file and the man page. Skip it and you get only built-in C/C++
highlighting and no Help.

## Next steps

- Build options, install prefixes and running from the build tree:
  [BUILDING.md](../../BUILDING.md)
- The `Alt-Q` IDE layer (compilers, language servers, debuggers):
  [docs/ide-setup.md](../ide-setup.md)
- Terminal and console notes (clipboard, tmux, mouse, Linux console):
  [docs/terminals.md](../terminals.md)
