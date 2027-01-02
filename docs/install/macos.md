# Installing xwpe on macOS

Both editors build on macOS with Homebrew's libraries. `wpe` runs natively in a
terminal (no X server, no SDL), on Apple Silicon and on Intel. The graphical `xwpe`
has two builds: the recommended one links against
[libx11-compat](https://github.com/sysprog21/libx11-compat) (a native window
through SDL, no XQuartz), and the fallback links against XQuartz +
Homebrew's Cairo/Pango/Xft stack. The terminal editor is tested on both kinds
of Mac for each version; the two windows are tried by hand, on Apple Silicon.

> **macOS keyboard heads-up.** The Option key must be set as Meta, and the
> top-row `F1`-`F12` are taken by the system -- but every command also has a
> non-F-key binding, so xwpe is fully usable either way. See the
> **Keyboard & terminal on macOS** section below.

## Pre-built tap (shortest path)

For the terminal editor alone, Homebrew has it: `brew install xwpe` installs
`wpe`.

The graphical `xwpe` comes from a Homebrew tap on Codeberg. It opens a native
window and needs no XQuartz:

```sh
brew tap mendezr/xwpe https://codeberg.org/mendezr/homebrew-xwpe
brew install mendezr/xwpe/xwpe     # add --HEAD to track main instead
```

Give the full name: a plain `brew install xwpe` takes Homebrew's own terminal
build. For the XQuartz window with the User Screen inside the editor, install
`mendezr/xwpe/xwpe-xquartz` instead, after `brew install --cask xquartz`.

That covers the editor itself; for the `Alt-Q` IDE layer continue with
[docs/ide-setup.md](../ide-setup.md).

## From source

`sh install.sh` in a source checkout installs the Homebrew packages of the
first block below and builds the terminal `wpe` into `~/.local`; it lists every
command first and asks (`--dry-run` to preview). The
[`contrib/setup.sh`](../../contrib/setup.sh) helper also builds the XQuartz
window and wires your shell profile (`--dry-run` to preview, `--skip-deps` if
Homebrew is already populated).

Build with Homebrew's keg-only `ncurses` (the `PKG_CONFIG_PATH` line points
`configure` at it), and install to a user-writable prefix so `make install`
needs no sudo:

```sh
brew install autoconf automake pkg-config ncurses libvterm json-c pcre2 texinfo
export PKG_CONFIG_PATH="$(brew --prefix ncurses)/lib/pkgconfig:$PKG_CONFIG_PATH"
autoreconf -fi
./configure --without-x --without-gpm --prefix="$HOME/.local"
make && make install
export PATH="$HOME/.local/bin:$PATH"      # add to ~/.zshrc to keep it
wpe foo.c                                 # syntax_def + Help come from the install
```

### Graphical `xwpe`, native (libx11-compat, recommended)

The graphical `xwpe` runs **natively on macOS with no XQuartz**, through
[libx11-compat](https://github.com/sysprog21/libx11-compat) -- a drop-in X11
implementation that translates Xlib to SDL. You get a real Cocoa window,
pixel-exact Retina text, and native live-resize; the editor is the same X11
build, just linked against the shim instead of XQuartz's libX11.

Build libx11-compat (see its README), then point `--with-libx11-compat` at an
install prefix whose `include/` holds the X11 + Xft headers and `lib/` holds
`libX11.so`, `libXft.so` and `libXext.so` (the shim installs these as aliases of
`libX11-compat.so`). The shim renders through Xft, so this path skips the
Cairo/Pango stack:

```sh
brew install sdl3 sdl3_ttf pixman pkgconf        # what the shim is built with
LX11C="$HOME/.local/libx11-compat"               # where the shim goes; keep it, xwpe loads it from there
git clone https://github.com/sysprog21/libx11-compat
make -C libx11-compat install PREFIX="$LX11C"
./configure --with-libx11-compat="$LX11C" --without-gpm --prefix="$HOME/.local"
make && make install
xwpe foo.c                                       # native Cocoa window, no XQuartz
```

xwpe already carries the optional shim hooks (live-resize reflow, HiDPI scale),
so nothing else is needed in the editor. The tap above does all of this for you;
this is the from-source path.

**What this build does not have.** Cairo, libvterm and the native Wayland
backend are left out of it (`configure` skips them under the shim):

- no embedded User Screen: `Alt-F5` focuses the Messages window instead;
- text is drawn by Xft, not by the Cairo renderer;
- no native Wayland backend (it is not a macOS target anyway).

Everything else of the editor is the same. The XQuartz build below keeps the
Cairo renderer and the User Screen.

### Graphical `xwpe` (XQuartz, fallback)

Install [XQuartz](https://www.xquartz.org/) (`brew install --cask xquartz`, log
out/in once so `$DISPLAY` is wired up), then add the X/Cairo/Pango stack and
reconfigure with `--with-x`:

```sh
brew install --cask xquartz                                      # X server
brew install cairo pango libxft libxext libx11                   # rendering stack
./configure --with-x --without-gpm --prefix="$HOME/.local"
make && make install
xwpe foo.c                                                       # graphical build
```

By default XQuartz does not make the Option key send Alt, so `Option-F` does
not open the File menu (Option is the key for accents there). To make Option
send Alt, run this once, then quit and restart XQuartz:

```sh
defaults write org.xquartz.X11 option_sends_alt -bool true
```

xwpe does not change the key itself: it would take away the characters the
Option key types on keyboards that need it for `@`, `[` and `{`. When no Alt
key is bound, the first Option press shows this command on the status line.

That is a complete editor. For the `Alt-Q` IDE features continue with
[docs/ide-setup.md](../ide-setup.md) (install the servers and `source
contrib/xwpe-env`, which is what puts Metals/clangd on `PATH` and sets
`JAVA_HOME`).

**Using fish?** The two `export` lines above are bash/zsh; the fish equivalents
are `set -x PKG_CONFIG_PATH (brew --prefix ncurses)/lib/pkgconfig
$PKG_CONFIG_PATH` and `fish_add_path ~/.local/bin`. (The runtime variables --
`XWPE_LIB`, `JAVA_HOME`, server `PATH` -- are handled per-shell by
`contrib/xwpe-env`, see [docs/ide-setup.md](../ide-setup.md).)

## Keyboard & terminal on macOS

**The Meta key on a Mac is Option, not Command -- and you must enable it.**
xwpe's Alt-menus and the whole `Alt-Q` LSP layer need a key that sends a
Meta/`Esc` prefix. macOS reserves **Command (Cmd)** for the terminal and the
system, so Cmd-X / Cmd-R / Cmd-E act on
[kitty](https://sw.kovidgoyal.net/kitty/) / [iTerm2](https://iterm2.com/) and
never reach xwpe -- **Command is never Alt.** The Alt key is **Option (Opt)**,
but every Mac terminal defaults to using Option to type accented characters, so
you must switch it to Meta first:

- **kitty:** add `macos_option_as_alt yes` to `~/.config/kitty/kitty.conf`
  (kitty does NOT do this by default), then **fully quit and reopen kitty**
  (Cmd-Q) -- a config *reload* does not always apply this macOS setting.
  While you are in `kitty.conf`, also unbind `cmd+f`: kitty's default opens
  its own scrollback/search overlay on top of the editor, which looks like a
  rogue vi-style command line appearing under xwpe.  Recommended snippet:
  ```conf
  macos_option_as_alt yes      # Option sends Esc+ so Alt-menus reach xwpe
  map cmd+f no_op              # don't let kitty steal Cmd-F from the editor
  ```
  The arrow-vs-I-beam mouse pointer is handled by xwpe itself (it asks via
  OSC 22 when it enables mouse tracking); kitty and iTerm2 honour it,
  Terminal.app ignores it.
- **iTerm2:** Profiles -> Keys -> *Left Option key* -> *Esc+*.
- **Terminal.app:** Settings -> Profiles -> Keyboard -> *"Use Option as Meta
  key"*. Its dated terminfo also causes ncurses key/colour quirks, so prefer
  kitty or iTerm2. Keep `TERM=xterm-256color` everywhere.

Verify it before launching xwpe: run `cat -v`, press **Option-X** -- it must
print `^[x`. If it prints an accented glyph instead, Option is still a compose
key (the setting did not take -- check the file and that you fully restarted).
`Esc` alone prints `^[`; `Cmd-X` prints `^[[...u` (kitty's own protocol, which
xwpe cannot use -- that is why Command is never Alt). Once `cat -v` shows `^[x`,
drive xwpe with **Option** (Opt-Q, Opt-X, ...), exactly like Linux Alt.

**The graphical xwpe on a Mac (the libx11-compat build) needs no setting.**
The **left Option key is Alt**: Option-F opens the File menu, Option-Q starts
the language-server prefix. The **right Option key types what your layout
gives it**: the accents, and characters such as `@`, `[`, `{` and `|` on a
German layout. To swap them, or to make both Alt, set `xwpe*altSide: right`,
`both` or `none` in your X resources (`~/.Xdefaults`); the default is `left`.

On some layouts an Option letter starts an accent: on the US one these are E, I,
N, U and the backquote. If Option-E starts an accent instead of opening the Edit
menu, start the editor with `SDL_MAC_OPTION_AS_ALT=only_left xwpe` (the shim
built on SDL3). The right Option key goes on typing accents.

**Function keys (F8/F9...) are grabbed by macOS.** By default the top-row keys
are Mission Control / brightness / volume, so xwpe never sees `F9` (build in the
Borland keys, a breakpoint in the Modern keys) or `F8` (step). Either tick *System Settings -> Keyboard -> "Use F1, F2, etc. keys
as standard function keys"* (then press the **fn** key for the media actions),
or just use the equivalents that do not rely on the top row. Every function-key
action has one (the Borland heritage), so the top row is never required:

- **Build/debug:** `Alt-M` (Make), `Alt-C` (Compile), and in the Borland
  keys the `Ctrl-G` debug prefix -- `Ctrl-G S` steps (= F8), `Ctrl-G T` traces
  (= F7), `Ctrl-G R` runs/continues, `Ctrl-G P` shows program output. The
  Modern keys have no `Ctrl-G` prefix: use `Alt-D` and the letter of the
  Debug menu item (`Alt-D S`, `Alt-D T`, `Alt-D R`, `Alt-D P`).
- **Menus / windows / help:** `Alt-Space` opens the menu bar (= F10)
  and `Alt-`*letter* jumps to any menu directly; `Alt-N` cycles windows
  (= F6) and `Alt-1`...`Alt-9` jump straight to a window by index; `Alt-W Z`
  zooms the window (Borland keys: `Alt-Z`, = F5); `Alt-H` opens the Help menu (`F1` opens Help itself). So even with the whole top row
  eaten by macOS, xwpe stays fully keyboard-drivable.

Verify a key reaches the terminal the same way: `cat -v`, press `F9`, it should
print `^[[20~` (not switch a Space or dim the screen).

## Notes

- **The review's commit needs git 2.31 or later.** Apple's git of macOS 12 and
  later has it; with an older one the pane says so, and nothing is staged.
- **The assistant's commands are not held on macOS.** An assistant build has
  no sandbox here: the header says `UNCONTAINED`, Options > AI shows `none
  (Darwin): environment and limits only` under its Containment radio, and the
  mode Strict refuses to start them.
- **HTTPS backends of the assistant** (Claude, OpenAI, Groq) need
  `openssl@3` (`brew install openssl@3`) and its `lib/pkgconfig` on
  `PKG_CONFIG_PATH` when you configure with `--enable-ai`; without it only
  plain-HTTP backends such as Ollama work.
- **Install prefix / running the tests / `XWPE_LIB`**: see
  [BUILDING.md](../../BUILDING.md). On macOS, `--prefix="$HOME/.local"` keeps the
  whole install under your home directory with no sudo.
- **The terminal test suite runs on macOS.** Configure with
  `./configure --without-x --without-gpm`, run `make`, then run
  `tests/run-tests.sh`. A row that needs something this host cannot give skips
  and names what it needed, so a skip is not a failure. macOS holds 1024 bytes of
  path where Linux holds 4096, and a row about the editor's cut at a longer path
  says `needs a system path limit over N bytes (this one: 1024)`. A language
  server, debugger or compiler that is absent, or that is on `PATH` and does not
  run, gives `no <tool> on this host`. The Wayland suite needs weston and does
  not run here. The X11 suite runs under XQuartz with a tool chain of its own
  (`twm`, `magick`, `xwdtopnm`), and skips when that stack is absent.
  [tests/README.md](../../tests/README.md) carries the per-tool tables, how a
  row declares its tools with `needs()`, and how to run chosen test ids on the
  manual macOS CI workflow.
- **GPM is Linux-only**; use `--without-gpm` on macOS. The mouse still works
  through the terminal emulator -- see [docs/terminals.md](../terminals.md).
