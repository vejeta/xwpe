# Installing xwpe on openSUSE

xwpe is in the **openSUSE `editors` devel project** and has been submitted to
**Factory**; once it reaches a Tumbleweed snapshot, `sudo zypper install xwpe`
will install it directly. Until then (and on Leap), build from source.

## Build from source

`sh install.sh` in a source checkout does the steps below: it lists every
command first and asks.

```sh
sudo zypper install gcc make autoconf automake pkgconf-pkg-config texinfo \
  ncurses-devel libX11-devel libXft-devel cairo-devel pango-devel \
  libvterm-devel json-c-devel pcre2-devel gpm-devel zlib-devel
autoreconf -fi && ./configure && make && sudo make install
```

For a console-only build drop the X libraries and pass `--without-x` -- only
`ncurses-devel` plus the build tools are then required. `texinfo` builds the
`info xwpe` manual.

The review's commit (`c`) needs git 2.31 or later (every supported openSUSE has it).

An assistant build (`./configure --enable-ai`) holds the assistant's commands
in a sandbox: install `bubblewrap` (and `passt`, for the web switch) and, to
build the helper's system call filter, `libseccomp-devel`. Options > AI shows
what this machine can hold under its Containment radio.

The assistant reaches HTTPS backends (Claude, OpenAI, Groq) only when
`libopenssl-devel` is installed at configure time; without it only plain-HTTP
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
