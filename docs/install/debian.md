# Installing xwpe on Debian / Ubuntu

xwpe 1.6.6 is in **Debian unstable**:

```sh
sudo apt install xwpe
```

It migrates to testing after the usual delay. On stable/oldstable or Ubuntu (or
to track the latest), build from source -- it is four lines.

## Build from source

`sh install.sh` in a source checkout does the steps below: it lists every
command first, asks, and offers the package above when your archive has it.

```sh
sudo apt install build-essential autoconf automake pkg-config texinfo \
  libncurses-dev libx11-dev libxft-dev libcairo2-dev libpango1.0-dev \
  libvterm-dev libjson-c-dev libpcre2-dev libgpm-dev zlib1g-dev librsvg2-bin
autoreconf -fi && ./configure && make && sudo make install
```

Find's regular expressions run on PCRE2, 10.42 or later (Debian 12 and
Ubuntu 24.04 have it). On an older system, such as Ubuntu 22.04, `configure`
stops and says so.

The review's commit (`c`) needs git 2.31 or later (Debian 11 and Ubuntu 20.04
have an older one: the pane says so, and nothing is staged).

An assistant build (`./configure --enable-ai`) also uses `libseccomp-dev`, when
installed, for the system call filter of its sandbox helper; without it the
helper uses a table of its own. The assistant's commands are held by
bubblewrap's namespaces (`bubblewrap`, and a kernel that allows user
namespaces: on Ubuntu 24.04 that is a setting) or, without them, by the helper
alone on Linux 6.12 or later (Landlock 6); a system with neither refuses to
run the assistant's commands rather than run them with less. With web access
on, those commands reach the network through `passt`; install it too.

The assistant reaches HTTPS backends (Claude, OpenAI, Groq) only when
`libssl-dev` is installed at configure time; without it only plain-HTTP
backends such as Ollama work.

The X11 libraries enable `xwpe`'s anti-aliased Xft/Cairo rendering; for a
console-only build drop them and pass `--without-x` (only `libncurses-dev` plus
the build tools are then required). `texinfo` builds the `info xwpe` manual.

Run it:

```sh
wpe file.c          # terminal mode
xwpe file.c         # X11 mode
```

`make install` installs the syntax-highlighting rules, the in-app Help, the
option file and the man page. Skip it and you get only built-in C/C++
highlighting and no Help.

## Next steps

- Build options, install prefixes and running from the build tree without
  installing: [BUILDING.md](../../BUILDING.md)
- The `Alt-Q` IDE layer (compilers, language servers, debuggers):
  [docs/ide-setup.md](../ide-setup.md)
- Terminal and console notes (clipboard, tmux, mouse, Linux console):
  [docs/terminals.md](../terminals.md)
