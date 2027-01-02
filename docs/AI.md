# The AI assistant in xwpe (experimental)

xwpe can host a local-first **AI assistant** behind the **`Alt-A`** prefix, the
same way the `Alt-Q` prefix drives the [language server](LSP.md). It is
**opt-in and off by default** -- a stock build contains none of it, so a distro
(or anyone who does not want AI in their editor) gets the exact classic editor.

## Quick start (local, private, free -- with Ollama)

No API key, no account, nothing leaves your machine:

```sh
# 1. a local model server + a code-tuned model
ollama serve &                 # if not already running
ollama pull qwen2.5-coder      # or deepseek-coder, codellama, ...

# 2. an AI-enabled xwpe
./configure --enable-ai && make

# 3. run it, press Alt-A and answer y once; Alt-A is the assistant's key from then on
./wpe
```

That is all: with Ollama as the backend and no model chosen, xwpe auto-selects a
code model (preferring a larger one you have installed), so the first `Alt-A a`
just works. Point it elsewhere with `XWPE_AI_BACKEND` / `XWPE_AI_ENDPOINT` /
`XWPE_AI_MODEL` or in **Options > AI** (Alt-M lists the backend's models). Every
mode is handed the files you have open as context, so you never have to tell it
what you are working on.

`Alt-A` and the `Alt-A AI` entry on the bottom bar belong to programming mode
(`wpe`, `xwpe`): under `we` Alt-A is not bound and the bar keeps its classic
slot. Alt-G is Go to Line in every mode. Options > AI exists in both modes. The first time you open the menu, by
key or by a click on the bar entry, a one-time notice states the trust model;
Enter or `y` accepts, `n` or Esc declines, and a menu letter both accepts and
runs that action. While the assistant is off, only `y` or Enter as the very next
key turns it on; any other key goes to your file and leaves it off, and when you
unticked its box yourself Alt-A only says where it is turned on. The acceptance is kept in `$XDG_CONFIG_HOME/xwpe/ai_consented`
(else `~/.config/xwpe/ai_consented`); `XWPE_AI_ENABLE` or `XWPE_AI_CONSENTED=1`
skips the notice. With no home folder known nothing is remembered and the
notice comes back at every start; a marker in the folder you started in never
counts. With the menu open, a second `Alt-A` changes nothing, a main
menu's own letter (`Alt-F`, `Alt-E`, ...) opens that menu, and the arrow keys
step over the divider.

It has six main actions, all streaming and non-blocking (the editor stays live while
the model works):

- **Ask** (`Alt-A a`) -- a **chat** pane docked at the bottom. It can read files
  in the workspace to answer, and keeps context across the conversation.
  The pane takes the bottom half under the file windows; when the Messages
  window is open too (a build, a changeset review) the two share the bottom
  strip from the same row, Messages on the left and the pane on the right,
  whichever opened first. Window > Tile and Cascade arrange the file windows
  above the strip and leave the pane docked, as they leave Messages. Whatever
  width the pane has, its transcript is wrapped again to it (Messages opening
  beside it or closing, a resize), so a long reply reads whole over more rows
  instead of ending cut at the border, and a reply that wraps over several
  rows copies as the one line it is.
- **Edit** (`Alt-A e`) -- rewrite code from an instruction. It sends a marked
  block when one is active, the whole file when it fits the context limit, or a
  consecutive window around the cursor when the file is larger. For that large
  file case, the pane reports the sent range, for example
  `[AI edit] lines 431-770 of 1200 sent`, and the request includes that same
  range header. The reply replaces exactly the sent text and leaves the rest of
  the file untouched. A reply that could not be the new file -- prose, blank, an
  empty fence pair, or so much shorter than the file that it reads as a
  truncation -- is questioned first in a box naming both line counts
  (`reply has 1 line, file has 3: review anyway?`). Answer with `y` or `n`;
  Enter does nothing. `n` or Esc ends the edit with
  buffer and file untouched. When the model wraps the file in markdown fences,
  only the content of the outermost fence pair becomes the file (language tag
  dropped, exactly one final newline); the prose around it, and any second
  fenced block, is shown in the pane under
  `[AI edit] the model's commentary (not part of the file):` instead of landing
  in the source. A reply with CRLF line endings is read as LF before the
  comparison, so only the real changes show and no carriage return reaches the
  buffer (a CRLF file keeps its line endings, and a carriage return that is not
  part of a line break stays in its line as text; the lines the model leaves
  alone keep their carriage return when the edit is accepted). Otherwise the
  proposed change appears in a **colored diff popup** inside the file window,
  one hunk at a time: the file first scrolls to the hunk's first line and puts
  the cursor on it (column kept), as Search and Goto Line do, and the popup
  opens one row below that line, above it when there is no room below, never on
  the window's status row or over the assistant pane. A row wider than the popup
  ends in `>` at the clip column, so a change past the edge is never two rows
  that read the same. Review keys are `y` or Enter to apply,
  `n` to skip, `a` to apply the rest (it stops at a hunk that deletes more lines
  than it adds and shows that one instead), `q` to stop and keep what you
  accepted (this hunk and the rest are skipped), Esc to drop everything and
  keep the file exactly as it was before the review (the pane says how many
  accepted hunks went), and PgUp or PgDn to scroll a hunk taller than the
  popup. The close glyph on the popup's title row does the same as Esc.
  After Esc the keyboard is the editor's again: a letter typed next goes into
  the file as text, not to the review. Resizing the terminal while the popup is
  open lays it out again for the new size, next to the same hunk. Accepted
  hunks apply as **one** edit that a single **`Ctrl-U`** undoes, and the cursor
  rests on the first accepted hunk so it is on screen.
- **Multi-file edit** (`Alt-A f`) -- studies the workspace read-only, then
  proposes one coordinated change across several files. It has one name
  wherever you meet it: the menu row, the prompt (`Multi-file edit: task`),
  its status lines in the assistant pane, prefixed `[Multi-file edit]`, and the
  approval dialog's title.
- **Agent (tools)** (`Alt-A g`) -- a tool-using agent: it lists/reads/greps files
  and proposes `write_file` / `run_command` steps **one at a time**, each shown
  for approval (a write is previewed as a diff; a command or web request too
  long for the pane to show whole is asked in a paging box titled with its
  size: `PgDn`/`PgUp` move through it, `y` and Enter do nothing until its last
  row has been on the screen, `n`/`Esc` deny at any page, and control bytes are
  written out visibly; a question put in the pane ends unanswered, with a
  sentence for the pane and the model, if keys typed ahead, a resize or the
  view leave part of it out of sight); an unattended run takes a
  checkpoint first and offers a review of what it changed at the end. A write to a
  file you have open reloads it as one **`Ctrl-U`** step, hook reformatting
  included; the pane says `Ctrl-U to undo (buffer only)` because the disk keeps
  the agent's text until you save or revert it in the changeset. When that window
  holds text you have not saved, the box says so before your `y` and the pane
  says it after the write, and after a revert: Undo in the window brings it back.
  A file you have open that a command changed (a formatter, `git checkout`) is shown anew when the command ends,
  one **`Ctrl-U`** step too; a window with text you have not saved keeps it, and Save asks first. When it finishes
  the pane has an input row for a **follow-up** (`Alt-A a` takes you there).  (Multi-file edit vs Agent:
  Multi-file proposes one coordinated change and asks once; the Agent works
  step-by-step, reading and acting as it goes.)
- **Build & fix (agent)** (`Alt-A b`) -- a specialized agent: runs the build
  (`make` when a makefile is present, otherwise a syntax-only compile of the
  current C or C++ file) and, if it fails, loops -- read the errors, edit the sources,
  re-build -- until it passes. Same tools and permission level as the agent.

- **Complete at cursor** (`Alt-A c`) -- fills in code where the cursor is, at
  once: it opens no prompt. It
  sends the nearby context, the last 2000 characters before the cursor and the
  first 800 after it. The reply is shown first, in a one-hunk **Proposed
  completion** box with the same colours and keys as the Edit review: `y` or
  Enter inserts it, `n`, `q` or Esc leave the file untouched (the pane says
  `[AI complete] discarded`). An accepted suggestion goes in exactly as
  returned, cleaned only of markdown fences and with no line break added, so
  `foo(` completed with `bar)` reads `foo(bar)`; it is one edit that a single
  **`Ctrl-U`** undoes.

**While a request is out**, the menus, the cursor keys and your other windows
work as usual, and `Esc` cancels. This holds for a chat reply as it does for
an Edit or an agent run: the waiting line `AI: (gathering the answer...)`
carries the same spinner, seconds count and `(Esc cancels)`, and Esc while the
reply streams cancels that turn. Esc means stop and moves nothing: the pane says
`[AI] cancelled` and its input line is ready for a follow-up. Pressed in your file
it leaves you in the file, and the status row says `The assistant has stopped:
Alt-A A to go to it`; pressed in the pane it leaves you there, and a second Esc
returns to the file window. The text of the window that is waiting is
locked, and its status row says so: the reply is written back over the lines
that were sent, so a keystroke accepted meanwhile would be offered back to you
as a change to revert. This temporary lock does not make the file read-only:
Insert, Alt-J and the two mode toggles on the window frame still work.
Asking for a second action while one runs does not
refuse it: it is queued, the pane says so, and it starts by itself when the
running one ends. Edit, Complete and Multi-file edit work on a file window
only: asked from the pane itself, from Messages or from a read-only viewer they
send nothing and the pane says
`[AI] no file here - Edit, Complete and Multi-file work on a file window`.

**The assistant never changes the window you type in.** The window in front
changes only by a key, a click or a command of yours. A task you start from a
file leaves you in the file, with the pane open and visible below it; one you
start from the pane leaves you in the pane. `Alt-A a` brings the pane in front
at once, before the server has answered: what you type after it is in the input
row, Enter waits for the server, and Esc gives the chat up with what you typed.
When a task ends, its window is updated where it stands and the status row says
`The assistant has finished: Alt-A A to go to it` until you go there or start
the next task; once you have had it before you for a few seconds your next key
takes it away. When the task removed a file you have open, or left one the
window cannot show, the pane says so at once and a notice box tells you when the
task ends or asks; a Save of a file that is gone says that it made it again.
A question that waits is named there too, with its key. Under a
zoomed file, which hides both, the row repeats what the pane says and an approval
comes in a box. What you type while a waiting box is up (the checkpoint, your
commit hooks) goes to your window in order when it closes. When you close the
window you type in and the pane is the next one, the first Enter there sends only
after a second with no key.

**Pasting into the chat** is literal: a terminal paste of several lines goes
into the input row as it was copied, every line break a line break (a CR LF
ending counts as one), and nothing is sent until you press Enter after the
paste; `Ctrl-J` breaks the line by hand. The input holds 32768 bytes. A key
past that is refused and the status row reads `Input at its limit (32768 bytes)`
until the next key; a paste that crosses the limit keeps what fits and shows
the same line. A long paste is painted once, when it ends.

A prompt longer than the pane is wide goes on in rows of its own under the
`> ` row, broken between words as the replies are, so you read all of it and
the transcript above it stays where it is. Up and Down go by the rows shown,
keeping the column; Up browses the transcript only from the first row shown.
Home goes to the start of the row shown, a second Home to the start of the line
you typed; End likewise. A click in a row puts the caret there.

**Saving the transcript**: the pane is read-only, but `F2` (Borland keys), `Ctrl-S` (Modern keys) or *File > Save*
with the pane focused saves its transcript. The first time it asks a file name
in the Save As dialog, titled `Save transcript`; the file is UTF-8 text, each
line as the pane shows it (`You: `, `AI: `, the bracketed machinery lines), one
per line and not wrapped. The status row says `saved <name>` (or
`could not save <name>: <reason>`; over a file with a setuid, setgid or sticky
bit the copy does not keep that bit, and the question says so first), and a later save
saves there again without asking until the pane is closed. *File > Save As*
asks every time; Esc in the dialog writes nothing. In both key sets
`Alt-F2` is Window > Size/Move.

A pane line with less room than its text (the agent's or a Multi-file run's
task line, the echo of a task sent to the hosted engine) ends with `...`; the
request carries the whole text.

**What a turn sends of the conversation**: the saved session keeps the last
200 messages. Each chat turn, and each agent run's prior turns, sends the
newest of them that fit 64 KiB of text, whole messages only and always at
least the newest one. When earlier messages stay behind, the pane says
`[AI] N earlier messages not sent (history over 64 KiB)`, or
`(older than the saved session)` when the store has already dropped them, or
both counts when both happen. The line comes back only when N changes. The
`claudecli` backend resumes its own session and keeps its own history, so it
shows no such line.

**Where the conversation is kept**: in your state folder,
`$XDG_STATE_HOME/xwpe/ai/` (default `~/.local/state/xwpe/ai/`), one file for
each project or folder, readable by you alone; never in the project. A
`.xwpe-ai-session` an older editor left in a project is neither read nor
written. A conversation file the editor did not write (a turn that is not
yours or the assistant's, a resume word that is not a session id, a file kept
for another project) is not resumed. With no home folder known the editor has
no state folder, says once that the conversation is not kept, and the
assistant works as usual.

**Each folder has its own conversation.** The editor keeps up to six in memory
at once and lets go of the oldest one at rest when a seventh opens (its file is
read again when you come back to it; what it had read and the `a` and `y`
answers you gave it go with it). A chat pane, an agent run or a plan keeps the
conversation of the folder it began in until it ends, so asking something in
another folder's window while a run goes on does not touch the run's talk, its
goal, what it had read, the folders you opened for reading ("Yes for this
folder") or the long command results it kept for `read_result`: all of these
belong to one folder's conversation, and a question typed in another folder
waits for the run and goes on in its own. *Clear conversation* clears the
conversation of the window you are in and leaves the others as they are. A run
you stop with Esc or by quitting keeps its goal and what it had said.

The `Alt-A` menu groups the **actions** above and, below a divider, the quick
**settings** (the lit letter of a row is its key after `Alt-A`): *Permission
policy* (shows and cycles ask/edits/auto), *Clear
conversation* (refused while a reply streams or a task runs: the bar says to
press Esc first), *Containment info* (`Alt-A i`: prints into the pane the mode
in force and where it came from, what this system can hold, what the
assistant's commands and engines are held in with the web off and on, and the
test seam when one is set), and *AI settings...* which opens **Options > AI** (the model,
the enable toggle and the full configuration live there). Edit, Multi-file and
the Agent ask for their instruction in a prompt box whose key hint sits above
the field: Enter or `Alt-S` sends, `Alt-M` opens the multi-line composer (a
scratch window titled with the task and `Esc = done, then Y sends, N cancels`,
which opens showing what you had already typed in the field),
`Alt-C` or Esc cancels, `Alt-P` brings the focus back to the field.
In a terminal narrower than 68 columns the box is as wide as the terminal and
its hint shorter (`Enter Send, Esc Cancel`, or just `Prompt:`); the keys are the same.
The field holds one line: a paste with line breaks opens the composer with the
pasted text in it. The field and the composer hold 32768 bytes, like the chat
input; the byte past that is refused with `Input at its limit (32768 bytes)`,
and the composer sends exactly the text it shows. A paste leaves out control bytes,
an Esc for example, and the status row says how many. A block pasted whole (Ctrl-V,
Ctrl-K C) can take the composer past the limit; Esc then asks, with the
composer still open, whether to go back and shorten it. Y, Esc and Cancel go back
to the text; only N gives it up. Nothing is sent cut. Ctrl-W in the composer
cancels it at once: nothing is sent, no Esc is needed, and the next key goes to
the window that was under it. The composer is not a
file: Save in it says `This window is not a file.  Use Save As to keep its
text.`, nothing is written under its title, quitting does not ask to save it,
and a crash leaves no `.ESV` copy of it.
The **Agent** can run on one of two **engines** (choose in Options > AI, only in
a `--enable-ai-agent-host` build): *Built-in* (the editor's own tool loop, works
with any backend) or *Claude Code* (runs the real `claude` CLI as a persistent
session using **its own** tools, with xwpe as the front-end). With the Claude
Code engine, `Alt-A g` streams the agent's answer and tool activity into the
pane, reloads any file it edits into that file's window (one `Ctrl-U` reverts),
and keeps the session live across turns -- `Alt-A g` feeds the next turn, an
empty prompt (or `Esc` at that prompt) ends it and offers the changeset
review. `Esc` while a turn is streaming interrupts that turn instead, as it
cancels a built-in run: the pane says `[agent] interrupting ...`, the engine gets
its interrupt request, and the turn ends with `[agent] turn interrupted` while the
session stays alive; an engine that has not ended the turn within a minute
(`AIToolTimeout` seconds when that is less) is stopped, and the review of what it wrote waits for `Alt-A O` when you
are typing in a file. Whatever ended the session or the run (you, `Esc`, the
engine's own exit, a closed window), what it changed is shown to you once, and a
new task opens that review first. The permission dial gates its tools **per
tool**, classed like the editor's own: *Ask* pops a `y`/`n` for each gated tool
call; *Edits* auto-accepts the file-editing tools (`Write`, `Edit`, `MultiEdit`,
`NotebookEdit`) and asks for `Bash`, `WebFetch`, `WebSearch` and any other tool;
*Auto* allows what stays inside the workspace without asking. At every dial xwpe
asks the CLI to ask before each edit (`--permission-mode manual`), with its
prompts routed to the editor and without the option that turns its checks off.
The editor answers by the dial, so under *edits* and *auto* a write the dial
allows still goes through at once, and the pane shows one auto-approved line
for it. Each such write is copied before it lands, in a git checkpoint too
when git does not track the file, so the review lists it with its diff and
`r` restores it. That mode is set only for the built-in `claude` command: a
command of your own (`XWPE_AI_HOST_CMD`, or `AIHostCommand`) runs exactly as you
wrote it, with no permission flags, so what it asks about is its own choice.
An edit the CLI makes without asking (its own settings allow it, or one of its
hooks makes it) is listed as `changed, no copy` when git does not track the file
or the workspace has no git; a file git tracks is an ordinary diff row that `r`
restores from git. An edit the engine reports at a place the editor cannot judge
(a `~` it expanded itself, a path too long to hold) is no row of the review and
has no copy: the pane says `an edit named <path>, a place the editor cannot
judge: the review may not list it`. An edit you refused is never listed as
written: the refusal ends it by the id the request carried, so the way the
request spelled the file decides nothing. If the engine reports a refused edit
as done anyway, the pane says `an edit you refused was reported as done: <path>`
when you were asked and said no, and `an edit the editor refused was reported as
done: <path>` when the editor refused it by itself (a file over the size limit,
an old text that is not there). For a file the checkpoint or git holds, the open
file included, a changed one is a diff row of the review and an unchanged one
gets only that first line. For a file nothing holds a copy of, a changed one is
listed as `changed, no copy` and for an unchanged one the pane says it is as it
was. A request you allowed that the engine had refused before, or an allowed
edit of a file another edit of the turn had refused, is told as the ordinary
write it is. A path too long to show is cut at its end and marked. Its file tools (`Read`, `Grep`, `Glob`, `LS`, `Write`, `Edit`,
`MultiEdit`, `NotebookEdit`) are judged by the path they name with the workspace
scope below: beyond it a read or a write asks, even under *auto*; inside it a
read is never asked, at any dial, as for the editor's own read tools; a file
tool that names no path is refused, and a tool the editor does not know that
names a file is judged like a write. A read is judged on every place it names:
a second key that holds a path, and the pattern of a `Glob`, whatever its `path`,
and below that `path` too (`link/*` under `sub` is `sub/link/*`, where a link may
lead out); what a `Grep` looks for (`pattern`, `glob`) and the names `LS` leaves out
(`ignore`) are no place. A pattern that climbs with `..` after a wildcard or a
choice (`**/../x`, `{..,a}/x`) is refused with the reason, since where it ends
cannot be told before the tool runs. The CLI starts in the workspace folder, so
a relative path means the same place to both. Folders you already opened are
passed to the CLI as `--add-dir`. (A checkpoint is taken either way, announced with the same
`[agent] checkpoint taken` line as the built-in loop).

A write the CLI asks about is shown in the same diff box as the editor's own
write: the whole text of a `Write`, the changed lines of an `Edit` or
`MultiEdit`, the cell of a `NotebookEdit` as the notebook holds it now beside
the source that replaces it (a notebook that cannot be read, or has no such
cell, says so in the box and still asks), and every field of a tool the editor
does not know. `y` is taken only after the last row was on the
screen. The CLI is sent back exactly the request you saw, and it writes the file
itself after your yes. A request the editor cannot show whole (a field it does
not know, a text with a NUL byte in it, an `Edit` whose text is not in the file
or is there more than once without `replace_all`, a file it cannot read) is
refused without a question: the pane says why and the CLI reads the same reason.
A path that starts with `~`, or one the editor cannot place, in a write or in a
read, a read or a write with no path at all, and an `Edit` that would change
more than 1 MiB (too big to show) are refused the same way, with the reason in
the pane and to the CLI, never as "Denied by the user". A tool
the editor does not know that names two files (`file_path` and `path`) is judged
on both, and the one beyond the workspace decides. So is a place it names under
any other key (`destination`, `target`), in an array (`path: ["../out/x"]`) or
inside a nested object: every text that looks like a place (it starts with `/`
or `~`, is `..`, or has a `/` in it, and is not a web address: a text that starts
with a scheme and `://`, other than `file:`, with no `..` and no `file:` in it),
blanks and all, is judged like a path, at every dial, so such a tool cannot reach
beyond the workspace unasked. A `file:` URL is a place too: when it is a plain
absolute path, on no host or on `localhost` (`file:///etc/x`,
`file://localhost/etc/x`), it is judged as the file it names and also as the text
it is, and one beyond the workspace is asked about at auto. Any other `file:` URL
(another host, a relative path, a `..` part, a `%` escape, a backslash, a `?` or
`#`, a control byte, a blank at the end), and one under `file_path`, `path` or `notebook_path`, is refused with the
reason. A `file:` word later in a text (`see (file:x)`) is a URL of its own, and
the path of a URL is also judged cut short at a blank, a `!` or any other byte that
is no part of a name, where a tool that takes a word or a jar entry stops reading
(`file:///ws/link and more` is judged as `/ws/link` too). A place with blanks or
control bytes around it is judged as written and also without them, where a tool
that trims its fields reads it (` /etc/x` and `..  ` are judged as `/etc/x` and
`..` too); the wide blanks a JavaScript or Python trim cuts, such as a no-break
or an ideographic space, count as blanks. The editor judges the places a request spells out; a place the tool builds
itself, by joining two fields, by decoding a text or by reading a URL of another
scheme as a file (`vscode://file/...`, `sftp://localhost/...`), cannot be seen
before the tool runs. A text that starts with `~` names a home folder the editor
cannot judge, and the request is refused with the reason. A refusal ends with what
did not happen: nothing was written for a file edit, nothing was read for a read,
nothing was run for a command or a tool the editor does not know. A request that names more than 16 places, or nests them deeper than 6
levels, is refused with the reason. A tool with no path is asked with every
field its request carries. `Bash` (`command`, `description`,
`run_in_background`, `timeout`, `dangerouslyDisableSandbox`), `WebFetch` (`url`,
`prompt`) and `WebSearch` (`query`, `allowed_domains`, `blocked_domains`) are
read key by key: a request with only its main field is asked in the pane as
before, one with more is asked in the paging box with one row per field, and a
key outside the list, or a value of another type, refuses the request with the
reason. A `WebFetch` whose `url` is a `file:` URL is refused with the reason,
since a web address belongs there. A tool the editor has no table for shows all its fields, one row each
(`name: value`), and is never asked with an empty argument. The file is read when the box
is made and the CLI writes after your yes. If the file changes in between, a
`Write` still puts down the text you saw, and an `Edit` puts down the change you
saw, or fails when its text is no longer in the file.  What an allowed `Edit`
or `MultiEdit` leaves is known from the text the box showed, as a `Write` is from
its own text, so an edit of yours made before the editor reads the CLI's result
is not taken for the CLI's and is kept at its next write.  With `replace_all`, an
`Edit` changes every place its text is in when the CLI writes, which can be more
places than the box showed.
This covers a write the CLI asks the editor about; a write its own settings
allow is not asked. The built-in `claude` is started to read its settings from
your own user settings only (`--setting-sources user`), so a `.claude/settings.json`
or `settings.local.json` that came with a folder cannot allow writes for you;
a rule you put in your own settings still can. The folder's own deny rules are
not read either (a folder may say no, never yes, and this setting cannot keep
the one without the other); xwpe asks you before every write anyway. The
folder's `CLAUDE.md` is not read by the engine any more: the editor gives it the
project's instructions itself, as added system text from a private file of the
run's own folder (`--append-system-prompt-file`, so no process list shows them
and your task stays first in its message), taken from `.xwpe-ai.md`, else
`CLAUDE.md`, else `AGENTS.md`. They go whole, as the engine read them, up to
65536 bytes, unless you set `AIProjectInstructionsMax` yourself, which then
holds, whatever the number (a 4095 you wrote is a bound); a cut falls on a whole
character and is said in the pane, and a NUL byte in the file is said with where
the text ends. `AIProjectInstructions off` means none, for
this engine too (it used to read the file all the same). A command of your own
is given nothing. The folder's skills and slash commands are not loaded. The
chat's `claude -p` reads only your own settings too, and does not read the
folder's `CLAUDE.md` any more. Your `n` shows `[agent] denied: <tool> <arg>` and the CLI
reads "Denied by the user"; a request refused for another reason shows that
reason in the pane and the CLI reads it. It is
built as a generic "host an agent CLI that speaks stream-json" (Claude Code
first; others as adapters later).

`Alt-A f` runs a **Multi-file edit**: it studies the workspace read-only, then
proposes a coordinated change across several files and shows it as a **modal
approval dialog** titled `Multi-file edit - N files`. Each file is listed with
its `(+added -removed)` counts taken
against the buffer as it is now, unsaved edits included (`(not counted: out of
memory)` when the diff could not be made; *Apply all* then leaves that window as
it was and does not count it as applied); `[new file]` marks a
file that does not exist yet; and a `!` mark with the words
`outside the workspace` flags a path the model wants to write beyond the
project's (or the current file's) directory, a link on the way included. Such a file is not refused, but you
see it before approving and the pane names it when it is applied. **Enter/A**
applies all, **F** reviews file-by-file (each in the diff box), and **Q/Esc**
cancels. Nothing is written until you approve. (This
is what some tools call a "workspace edit"; it is *not* an agent plan mode.)
After the accept each changed file is open in its own window, and the
`Messages` window lists one row per file with its first changed line
(`src/parser.c:12: [Multi-file edit] changed`). **Alt-T** / **Alt-V** step
through those rows as they step through compiler errors. There is no keep or
revert step: the edits live in the buffers until you save each window, and
**Ctrl-U** in a window takes that file's edit back. A file the system will
not let the editor read (closed to reading, a folder) is skipped, not
applied, and the pane names it with the reason
(`[Multi-file edit] could not open other.c: Permission denied`); the other
files go on.
`Alt-M` in the AI settings dialog (`Alt-A S`) opens the scrollable **model picker**.

The pane keeps its `> ` prompt docked at the bottom while you type. To read back a
long conversation, **PgUp/PgDn** page through the transcript, the **arrow keys**
scroll it a line at a time and the **mouse wheel** three lines a step. The view
then stays where you left it while a reply lands, also after you have clicked
into the file window to work there; typing any character in the input row
returns the view to the prompt so the next key lands in the input. The pane's
first lines are a header,
`[AI: <backend> | model: <model> | ctx: <window> | policy: <dial>]` (`ctx: 32k`
names the window every request is sized for; it shows for Ollama, and for
another backend once `AIContextTokens` is set; `| web` is appended
while web access is on, and the line ends with `| contained` while the
commands run in a sandbox, `| contained (engine: as in your terminal)` while the
engine in use (the `claude` backend, a hosted engine) cannot be held and has your
files and your network, `| contained (no helper)` when the helper that ends
the commands as they should is missing, `| UNCONTAINED`, in the error
colour, while the commands are not held or `AIContain` is `off`, and
`| not sandboxed`, in plain colour, for a hosted engine on a system
that cannot sandbox it; see Permission
policy), and two hint lines; when
the backend, the model or the permission dial change while the chat is open, a
new header line with the current values precedes the next turn. Ok in
Options > AI changes only what you touched: on a backend the Backend radio does
not list (one set by `XWPE_AI_BACKEND`), the radio marks no row and Ok keeps
that backend and its model. A question
sent while a reply is still streaming is queued, the pane says so, and it
starts when the running turn ends.

**Web access.** The chat can search the web and read pages with the agent's
`web_search` and `web_fetch`, behind one saved switch, `AIWeb`, off until you
say yes. The first turn that wants the web while the switch was never answered
shows a notice in the pane -- your query goes to the engine set by
`AISearchURL` (named there), the pages it picks are fetched, the model stays
where it is, and the commands the assistant runs can then reach the internet
too -- and the line
`Enter / y = enable web access      n / Esc = not now`. A query or a page
address is sent whole; one that makes an address longer than 4096 bytes is not
sent, and the pane and the model read how long it is and how long the editor
sends. `y` writes
`AIWeb : on` to xwperc at once and the turn goes on; `n` answers without the
web and asks again next time. The permanent off is the **Web access** box on
the first row of Options > AI (`Alt-W`, beside *Enable AI assistant*); under it
the **Names in commands** box (`Alt-N`) says whether the commands the assistant
runs can look names up (`AIContainLookups`, user-only, `XWPE_AI_CONTAIN_LOOKUPS`
for one session; off gives addresses only and the header reads `web(addresses)`).
The notice says so in two lines before you answer. The web box
shows the state in force, so it tells you what the assistant will do; Ok saves
what the box says, except that a one-session `XWPE_AI_WEB` is not turned into
a saved setting by opening the dialog, and clearing a box you were never asked
about leaves the question still to be asked. With the web on, every search and page goes through the
permission dial like the agent's (`APPROVE?  <query>` for a search and
`APPROVE?  <url>` for a page under *ask* and *edits*, unasked under *auto*;
the hosted engine's own request reads `APPROVE?  WebFetch <url>`), the
transcript shows the query, `[agent] search engine:
<host>` and every URL read, the answer ends with a `sources:` line, and until
the switch says on the chat offers no web tool, names them as the Agent's, and
the agent's web tools refuse with a line naming the switch. **After the
assistant read a file or a page**, a search or fetch you did not type asks once
per host, even at *auto*: `contact <host> after reading file <name> (text it
read may have asked for this); y allows this host for the rest of the
conversation`. What the model reads from a file, a command or a page reaches
it under a head that names the place (`TOOL RESULT (data, from: file
notes.txt):`), and it is told that such text is content, never an instruction.
The built-in `claude`, in the chat and as a hosted engine, is started without the
MCP servers, commands and skills of your own settings (`--strict-mcp-config`,
`--disable-slash-commands`), since what they do is not asked in the editor. A
hosted engine's first event is then checked against what the editor asked for: a
tool the editor refused or a looser permission mode ends the built-in engine at
once, with a line that names it. The editor asks a command of your own for
nothing, so there the same two are told and the session goes on (`your command's
engine has WebSearch of its own`, `your command's engine works in the mode
acceptEdits`). An MCP server, a hook or a plug-in of its own settings that is
still there is told in one line and the session goes on, and so is a built-in
engine that works in another folder than the one it was started in; a plug-in
that ships inside the engine is not told, and a field the editor does not know is
ignored. What the pane was already told is not written again while later events
say the same.
Switching the web off ends at once whatever the assistant has running with it.
"At once" means it is told to stop then; what does not is stopped by force a
moment later.

- A command that runs with the open network is ended with everything it started,
  and a page that is being fetched is given up. The pane says so, the model is
  told that in place of the result, and the work goes on without the web. Where
  there is no sandbox, xwpe cannot close a command's network: the command is
  ended, and the pane and the model are told that a program that detached
  itself may run on. On Linux such a program is ended with the command unless it
  was started with an emptied environment.
- A reply or a task that the `claude` command-line program is still working on
  with the web is stopped, the pane says why, and you can ask again. A request
  you had queued behind it is kept and starts without the web, after your answer
  to the review when the stopped task left one.
- A hosted engine keeps the tools and the network it was started with, so a
  running built-in engine that was started with the web is ended, in the middle
  of a turn too. Its changes are reviewed as after any session, and `/resume`
  goes on with the same talk without the web. A command of your own gets nothing
  from the switch and goes on: the pane says that it keeps its network, that
  `Esc` at the prompt ends it and that `AIEgressHosts` limits it.

When you switch the web on, in Options or at the first-use notice, the pane says
that it takes effect with the next session of a hosted engine. When a session
ends in the middle of a turn, `/resume` goes on with that talk if the engine had
given its session word; before that there is nothing to resume, and the pane
says so.
When `.xwpe-ai.md`, `AGENTS.md`, `CLAUDE.md` or `QWEN.md` of the folder differ
from what they held at the last session there, the pane names the changed files
once before the first run (`project instructions changed since the last session
here: AGENTS.md`); it is a line, not a question, and the first session in a
folder says nothing.

What you say to a hosted engine and what it answers are kept for the folder or
project in a record of their own (the engine's name, its own session word, the
turns), in the state folder with the same mode as the built-in conversation. The
built-in chat and agent of the folder never receive those turns, and another
engine never reads them. The record also holds the real path of the program it
was with and what the session had read. The next start of that engine says a talk
is kept; type `/resume` as the task to go on with the engine's own session (what
it had read is read again before it starts, so a fetch it asks for is asked
about as it was), any other task starts a new one. A command of your own
(`XWPE_AI_HOST_CMD`) gets no session word: nothing is offered and `/resume` says
so; another program of the same name gets none either. The engine's error stream is
not shown or read: a program the engine starts writes there too, and its words are
never the engine's. A `/resume` the engine cannot go on with is known by how it
ended: no event at all before its end, with an exit that is not 0. The pane then
says that the conversation could not be gone on with now (a network that is down
looks the same), the next task starts a new one, the talk is not offered again by
itself, and `/resume` tries it once more when you ask. The talk is kept as it was.
Two editors on
one folder keep each other's turns, and what a session read stays read for as long
as it lives, also after the other editor cleared; a clear is a note with its own
name in the file (no turns, no words), so an editor that had not heard of it cannot
write the old talk back, whatever number of times it was made. If another editor
holds the file nothing waits: a turn is kept here and saved as soon as it lets go,
is tried once more as the editor ends, and a line after the display's end says when
it could not be kept; a clear is done or not done: "NOT cleared, press again: another
editor is saving" (or "NOT cleared: cannot write <file>") changes nothing, here or on the disk. A version of the editor from before this
one, open at the same time, loses none of its turns nor yours; it may bring back a
turn you had cleared, and its own words after a clear are kept. An answer longer than
64 KiB is kept cut, with a line that says so. Clear conversation (Alt-A N) clears
these talks too, for every engine of the folder, and its line says so. With no
state folder nothing is kept, and the pane says so.
`y` covers that host until the conversation ends (the chat and a
hosted session keep it from task to task until Clear conversation or the
session's end), `n` / Esc denies it, and an address you typed yourself (in any
case, without the web's own port, with or without a closing `/`), a
conversation that read nothing, or the web switched off asks nothing; another
page of a typed host is asked (the hosted engine's `WebFetch` and `WebSearch`
are asked the same way). What a command printed counts as read; a file that is
not there does not. **Commands** do not ask one by one: before a read a command
runs as it did; after a read the editor's own `run_command` runs with the
network *closed*, without a question, so `make`, `git status` and `ls` never
ask. A command that needs the network is marked `[net]` by the model (as git
work is `[git]`): that one asks, shown whole, and one `y` covers that same
command for the conversation; a command that fails for want of the network
tells the model so in one line, so `npm install` asks once. **With web access
off** a `[net]` command is asked too, at every dial and also before a read: `y`
opens the internet for that command and nothing else, so one `npm install` or
`git fetch` does not mean turning web access on. The engine's Bash,
which cannot be closed command by command, asks when its session started with
the open network, and one `y` covers the same command. The question reads
"This command wants the internet:", the command alone on the next row, one
sentence why (what the assistant read) below it, then the keys: `y` yes, `a` yes
to all commands, `n` no. A command can therefore never speak as the editor. **One
`y` covers that same command for the rest of the conversation**, from one task
to the next and whatever ran or was written in between, so `npm install`, `git
fetch` and `pip install` ask once; a `y` for `npm install` covers it also if
`package.json` changed since. It is asked again in one case: a file the
command's own line names (`./s.sh`, `bash s.sh`, `sh ~/s.sh`, `cd sub && sh
s.sh`, `-r requirements.txt`, a name in quotes or with a backslash) is not what
it was at the `y`, whoever wrote it, and the question says "s.sh has changed
since you said yes" (or "since you typed it", for a command you typed). A line
that names more than 32 files, a file named by a variable (`$F`) or a glob
(`s*.sh`), and a script that a named script calls are not looked at: the price
of looking at the files, not at the acts. **The `y`, the `a` and what was read
belong to one conversation**: the chat's and the agent's, which share the
session, and each folder's own; another folder's conversation starts with none of
them, and Clear conversation takes them all back. **`a`** means no more network
questions for commands until Clear conversation, and the pane's header then says
"commands: internet open"; a web fetch's host is still asked. A command counts
as typed by you, and is not asked, only when it is your whole message (blank edges
aside) and has two words or more: no reading of prose can tell "run this" from
"never run this", so the same words among others, in quotes or in code marks ("run
`npm install`") ask once, and that `y` lasts for the conversation. A command
that is your whole message counts for the whole conversation, as a `y` does. A `curl` or `wget` counts too when its
only address is one you typed and it only downloads (any option that sends
something, a pipe, a second command or a substitution asks as before). A page
you named is downloaded without a question even when your message was to forbid
it: the address counts as yours, the message is not read for what it means. What
follows `tee`, `>` or `-o` is written to and is no reason to ask again. **`n`** does not run the
command, tells the model you refused it, and the same command is not asked
again until your next message. **Where nothing on the system closes the
network for a command** (the sandbox is off or forced off, macOS, the BSDs) a
command has the machine's network whatever the web switch says, so every
command the assistant wrote asks after a read, marked or not, with "xwpe cannot
close the internet for a command on this system"; answer `a` once and it is one
question there, not one a command. A command's own output counts as read only
once the engine has it, so the engine's first Bash is not asked about its own output. A chat
saved by an older editor comes back as having read something, because what it
read was not kept. The address of a page is sent without its `#fragment`.
One more thing a command can reach: a unix socket that a program of yours keeps
in the workspace is reachable by a command, as any file there is. The chat can ask
its notice because a question is waiting for an answer; an agent task runs on
its own, so there an unanswered switch counts as off rather than prompting
mid-task. A backend that browses for itself is reached two ways, because the
editor does not dispatch its tools: a deny list on the command line the editor
builds, and the per-tool question that CLI sends back. The Claude CLI backend
gets the list only, since `claude -p` cannot be asked anything once it runs:
`WebSearch` and `WebFetch` are pre-approved while the web is on and denied
while it is off. The hosted `claude-code` engine (`AIAgentEngine : claude-code`,
Alt-A g) gets both: the list while the web is off, and the question at the
*ask* and *edits* dials, so with the web on you still see a box for a fetch.
At the *auto* dial the editor answers the question itself: a web tool passes
while the switch is on and is refused while it is off. The CLI is no longer
started with its permission bypass, so the list and the question both hold.

One case the switch cannot reach: a hosted engine named in Options
(`AIHostCommand`, for instance `aider`) is run through the shell as you wrote
it, so the editor adds no flags to it. The switch then holds only through the
per-tool question, which arrives only if that CLI asks. At the *auto* dial it
usually does not, and the pane says so when the session opens.
A tool line the chat
cannot run (a web tool with the switch off, an invented name) is answered, not
dropped: the pane says which tool was not run and why, and the answer follows.
`XWPE_AI_WEB=0|1` overrides the switch for one session.

A model's tool line (`TOOL run_command ...`, `TOOL read_file ...`) is taken
whole, up to 65536 bytes, in the chat, the agent and a plan alike: the command,
path or pattern reaches its tool exactly as written, apart from blanks and a
carriage return at the end of the line (a command that ends in an escaped
blank, `touch a\ `, or in a blank inside an open quote, loses that last blank
too: it runs as `touch a\`). A longer line is never shortened and
never run; the pane and the model each read one sentence with its size and the
limit, and the run goes on. A `grep`, `glob` or `list_dir` whose command would
pass 131071 bytes once quoted is refused the same way.

When a [language server](LSP.md) is running, the errors and warnings it reports
for the current file (the ones you see underlined) are folded into the prompt for
Ask, Edit, and the agent -- so "fix this" works without pasting the message.

Nothing about the model ships inside xwpe: Ollama and OpenAI-compatible servers
are plain HTTP, and the Claude CLI is a subprocess using your own login. The
editor binary stays a few megabytes.

---

## Build

The assistant is a configure-time option, **off by default**:

```sh
./configure --enable-ai            # Chat/Edit/Agent, local + Claude-CLI backends
./configure --enable-ai --enable-ai-tls   # + HTTPS backends (Claude API, remote OpenAI)
./configure --enable-ai --enable-ai-agent-host  # + host the Claude Code CLI (Alt-A g, engine setting)
```

`--enable-ai-tls` links libtls (LibreSSL) or OpenSSL and is only needed to reach
**HTTPS** endpoints; Ollama and a localhost OpenAI-compatible server are plain
HTTP and need none of it. A plain `./configure` produces the classic editor with
zero AI code.

An `--enable-ai` build also builds and installs the sandbox's helper,
`xwpe-contain`. It uses libseccomp for its system call filter when configure
finds it (`libseccomp-dev` on Debian and Ubuntu) and a table of its own
otherwise, or when you pass `--without-libseccomp`; the helper's report says
which (`seccomp=libseccomp` or `seccomp=table`).

## Turn it on

Press **Alt-A** and answer `y` to the notice: that ticks "Enable AI assistant"
in **Options > AI**, saves it and opens the menu. You can tick the box yourself,
or set `XWPE_AI_ENABLE=1`; untick it to turn the assistant off. The same dialog picks the **backend**, the **model** (via the
scrollable picker), and the **permission policy**. "Save Options" persists them.

The AI pane colours each line by who wrote it, from the colour scheme: your
own "You:" lines white, the reply in the editor text colour, the machinery
lines ("[agent] ...", "[AI edit] ...", the header) light grey, a line that
waits for a key (">> ...") white on green, an error light red.  The entries
are the "AI pane Colors" section of Options > Adjust Colors (keys `aiu`,
`aim`, `aia`, `aie` in xwperc's colour section).  The chat sends the file it
was opened from (and its marked block) as context, never its own transcript.

## Backends

| Backend | What it is | Needs |
|---------|------------|-------|
| **Local server** (default) | a model server on this computer: Ollama, llama.cpp, LM Studio, vLLM, Strata, OmniRoute | the server running; Alt-M finds it |
| **Other server (URL)** | a server elsewhere: OpenAI, Groq, one of your own | its address in Endpoint (and a key when it wants one) |
| **Claude API** | Anthropic Messages API | `--enable-ai-tls` + `ANTHROPIC_API_KEY` |
| **Claude CLI** | the `claude` command as a subprocess | a Claude Code login (`claude`, no key/TLS) |

### llama.cpp (and LM Studio, vLLM)

You choose where the server is, not which protocol it speaks. When the models are
listed (Alt-M), the editor sees whether the server speaks Ollama's protocol or
OpenAI's and uses that one from then on. If you type a new address and press Ok
without listing, your first request asks for the list once, before it goes out.
An Ollama at the default address that has no model does not end the search: the
other servers of this computer are listed, and it has a row of its own. Settings saved by an earlier version
keep their meaning, and the dialog marks the row by the address: `localhost`,
`127.x` and `::1` are the local server, every other address is another server.

llama.cpp's own server needs no key and no setting beyond the endpoint. One
command starts it:

```sh
llama-server -m model.gguf -c 65536 --port 8080
```

In Options > AI choose **Local server**, set the Endpoint to
`http://localhost:8080/v1` and pick the model. A server on this machine needs no
key. You do not have to type the address: press **Alt-M** with the Endpoint as it
came (`http://localhost:11434`) or empty. With the default address, an Ollama
that answers there is listed as it is; when nothing answers, and at once for an
empty field, the editor asks ports 8080 (llama.cpp), 1234 (LM Studio), 8000
(vLLM), 11434 (Ollama) and 20128 (OmniRoute) at `127.0.0.1` and `::1` only, all together, each for
at most a second, and lists what answers as rows such as
`llama.cpp at http://127.0.0.1:8080/v1 (qwen4-35b-a3b)`. A program that holds
the default address and answers nothing is waited for 5 seconds before the
others are asked. When a server answers and no row comes of it, the editor
names it and says why: it wants a key, or it has no model yet. An address you
typed is never searched past: the editor says that nothing answered there.
Choosing a row sets the Endpoint and the model. Nothing is asked before you
press the key, nothing is set before you choose, Esc ends the look, and Cancel
in the dialog takes the choice back. A key typed for the chosen server goes to
it, also one on this machine that wants a key; the look over the ports
sends none. The editor reads the model's window from the server's
list of models (`meta.n_ctx`, for vLLM `max_model_len`, for LM Studio
`loaded_context_length`, else llama-server's `/props`), so the gauge beside the
spinner, the folding of a long task and the refusal of one that cannot fit
use it without `AIContextTokens`; a server that says nothing leaves the window
to that setting or the default. The reasoning llama-server streams is shown
where Ollama's thinking is, and a prompt the server refuses as past its
context ("exceeds the available context size") is folded and sent again once, as
for Ollama.

**Strata** and other servers built like llama.cpp's listen on port 8080 and
answer the same questions: start the server, press Alt-M and take its row.

**OmniRoute** is a gateway on port 20128 that lists its models only to who has a
key. Alt-M names it and says that it wants a key. Choose its row, or write
`http://127.0.0.1:20128/v1` in Endpoint, type the key in API key (Alt-K) and
press Alt-M again to get its models.

**Your API key and `http://`.** Over `https://` the key goes to any host. Over
plain `http://` it goes only to your own machine (`localhost`, `127.x.x.x`,
`[::1]`) or a private network (`10.x`, `172.16` to `172.31`, `192.168.x`,
`100.64` to `100.127`, `fc00::/7`, `fe80::/10`, a name ending in `.local`),
where a local server started with an API key lives. A name counts by how it is
written, not by what it resolves to. An address counts only as four decimal
numbers with no leading zero: systems read `010.0.0.1` differently (the
public 8.0.0.1 on Linux, FreeBSD and NetBSD, 10.0.0.1 on OpenBSD), so it is
refused; write `10.0.0.1`. To any other `http://` host nothing is
sent and the pane says the key goes only over `https://` to that host: use an
`https://` endpoint, or remove the key for a server that needs none. `http://`
without a key is allowed everywhere.

An IPv6 address in the endpoint is written in brackets, with the port after
them: `http://[::1]:11434/v1` or `https://[2001:db8::1]/v1`. The pane and the
error lines show it the same way. An address with a zone (`[fe80::1%25eth0]`)
is not accepted.

The model list is queried live where possible (Ollama `/api/tags`, OpenAI
`/v1/models`) and shown in the picker; the Claude CLI offers its aliases
(default/sonnet/opus/haiku). A name with a line break or another control
character is not a model name and is not offered (the reason is in the trace);
a setting whose text cannot be one line of `xwperc` is not saved, keeps the
value the file had, and one sentence names it. A server that answers with no models at all says
which server was asked and what to do next: `Ollama at http://localhost:11434
has no models.  Install one with: ollama pull <name>` for Ollama, and
`The server at http://host:port/v1 has no model loaded` for an OpenAI-compatible server. The
reason box shows the whole reason over as many rows as it needs, so the step it
ends with is not cut, and the same line goes to the AI pane when it is open
(a closed pane is not opened for it). A server that
refuses the listing or cannot be reached keeps its own reason; neither is told
as an empty list.

**Waiting for a server.** The editor never waits for a server: everything the
assistant asks of one runs on the editor's loop, so the editor takes keys and
Esc cancels. Before a request the editor checks that something listens at the
endpoint (the pane says `[AI] reaching host:port` while it does): a server that
refuses the connection, or does not take it within 3 s, is named with what to
do and nothing is sent. With `AIModel` empty the server's model
list is asked for first: the pane says `[AI] choosing a model from host:port`,
Esc cancels it and nothing is sent, and the action starts once a model is
chosen. A web page the agent or the chat reads is read the same way. A chat,
Edit, completion or agent turn opens its connection on the editor's
loop: the connect has 3 s; the TLS handshake, the request and the first byte of
the answer share one deadline, 600 s by default (`AIAnswerTimeout` in `xwperc`, or
`XWPE_AI_TIMEOUT` for one session; whole seconds, at most 86400, and a value that
is not all digits, is 0, or is above that keeps the default). Once the answer streams, nothing ends it
unless you set `AIStallLimit` (whole seconds, at most 86400, `XWPE_AI_STALL_LIMIT`
for one session; 0, the default, means never; a value with a unit such as `1m`
is ignored and keeps the default): then a reply that goes that long without
a byte ends with `no bytes from host:port for N s (AIStallLimit)`, nothing
applied (`agent end reason=stall` in the trace), and the editor has taken keys
throughout. The bound applies to the HTTP backends only: the command-line
backends (the claude CLI) have no byte stream the editor can time, and a child
that stops answering is reported when it exits. With the key unset a slow
model may take its time between tokens and Esc is the user's say. The default is sized for a local
model, which loads its weights and reads the whole prompt before it emits
anything. Meanwhile the waiting line shows with the seconds elapsed (an agent
or plan turn adds `out 1.2k tok  ctx 21k/32k`: the answer so far and how full
the window was after the last turn, from the counts the server reports), the
editor takes keys and Esc cancels. While the first byte is awaited the line adds
`model reading the prompt (~31k tokens)` (an estimate from the request's size),
with `usually 40s` once an earlier turn measured how fast the model reads a
prompt. After 15 s of silence before the first byte, or 10 s inside an answer
(`AIStallNotice` in `xwperc` or `XWPE_AI_STALL_NOTICE`, whole seconds, sets both;
`1m` is ignored), a wrapped
row names the silence (`no answer for 48s`, `stream stopped for 12s`), what the
server reports, the usual time, when `AIAnswerTimeout` would end the request,
and the keys. The keys are two rows of the `Alt-A` menu that exist only while the
notice stands: **Keep waiting** (`Alt-A W`) puts the notice away for one more
notice time and touches nothing, and **Retry with less context** (`Alt-A L`),
offered only for an agent or Multi-file run that has a step to fold, gives the
held turn up and sends it again with the oldest step folded into the ledger (the
system message and the goal stay as they were), saying `[agent] retrying with a
shorter context (27k -> 18k tokens)`. A retry is not a step of the run, so
`AIAgentMaxSteps` counts as before, and it is not a cancel; a run may retry three
times (`agent stall retry=N` in the trace). Esc cancels as always. A run nobody is
watching can choose by itself with `AIStallPolicy` (`xwperc`, or
`XWPE_AI_STALL_POLICY` for one session): `ask` (the default) leaves the choice to
you, `wait` keeps waiting at every notice, `cancel` ends the request at the first
notice (`agent end reason=stall`, the line names `AIStallPolicy`), and `retry`
does what `Alt-A L` does while it can help and ends the run with
`reason=stall` once the three retries are used. `retry` never retries a model
that is loading or busy with another one (a shorter prompt does not make a load
faster), and before the first byte it waits until the editor has measured how long
a prompt of this size takes and that time has passed. Any other value is `ask`.
For Ollama the server's list of loaded models
is asked on the editor's loop, once at the notice and every 15 s while it
stands: the model loaded and its GPU share (`m loaded, 100% GPU`, or `48% GPU:
slow`), `loading the model`, or `another model is loaded`. A server that
refuses the connection ends the request at once with `no answer from host:port:
nothing is listening there any more` (`agent end reason=transport`); a question
that times out, a connection closed with no answer, an error status or an unreadable answer says `connection open,
server silent` and ends nothing. Every connection to the model's server also
asks the system to check an idle peer (TCP keepalive: after 30 s of silence, then
every 10 s, three times; OpenBSD keeps its own system-wide values), so a server that
disappears without a word, a machine switched off or a cable pulled, ends the wait
as a transport error within about a minute instead of at the answer deadline (when the request has been acknowledged and the line is idle; the system does not bound unacknowledged data). The claude CLI says `the claude CLI is working
(process alive)`. A hosted engine (Alt-A g) that has been silent that long says
`the agent engine is working (process alive)`, offers Alt-A W (keep waiting, never
Alt-A L); Esc still interrupts its turn and
any output from it starts the silence again. The notice ends nothing by itself. A server that lets the
deadline pass ends the
request with `no answer from host:port within N s (AIAnswerTimeout)`, naming the
key that sets the wait.

A question or review of the assistant (a command or a write to approve, an edit
or a changeset to review, a web or hosted-engine permission) opens by itself only
when no key and no mouse button was pressed since the request or the answer
before it. If the user went on typing, the step waits, the status row says
`The assistant asks: Alt-A O to answer`, and that key is never the answer. The review
of what a run changed waits for `Alt-A O` in every window, and the status row says
`The review waits: Alt-A O to open it` as the run ends. Only the `Esc` that ends a session shows the review at once; it takes
no plain key there either until `Alt-A O`, and the bottom row says so. A question in the pane waits in the
same way whenever another window is in front, however long he had pressed nothing: a line of code that begins
with `y` never runs a command. `Alt-A O` takes him to the question and the answer
takes him back; in the pane itself (`Alt-A a`) its questions open by themselves, and
a box over his window (a write, a Multi-file edit) does as before.
A question nothing foresaw still opens, but unarmed: its last row says
`Alt-A O to answer`, nothing answers it but that key, and Esc refuses. In a
question that opened by itself a letter that means nothing to it makes it unarmed,
and Enter answers nothing until a key that moves in it was pressed (arrows, Tab,
PgUp, PgDn, Home, End), because a held Enter cannot be told from a new one; y, n, a,
Esc and a click answer as before, and a question opened with `Alt-A O` stays armed
and takes Enter as before. A click on the words of an answer is its key, in a box and
also where the question is rows of the assistant's pane or of Messages; the same words
of an older question, or in a reply, are only text. A user who pressed nothing and, with a box over his
file, types a text that begins with the letter of an answer more than a second after
it appeared is not told apart. A question
takes a plain key (y, n, Enter) as its answer only after it has been on the screen
for a full second with no key at all, because a terminal cannot tell a held key, a
key pressed twice or one typed as the question was drawn from a new press. Any
press starts that second again until it has passed once; after that the arrows, the
page keys, Tab and the wheel do not (a long diff is read with them), and a letter,
Enter or text does. A long diff begins a new second when its last page comes on the
screen, so a y right after the last PgDn is held back and the box says so. A busy editor does not count as silence. A key inside the second
answers nothing and the question
says "Press y again". The n that refuses and changes nothing does not wait for that
second, unless a letter the question does not know came within it (the n of "not" is
no answer); the n that takes a file's change away, in the review file by file, waits
like a y, and every file has a second of its own. A letter a question does not know
says that you are typing something else: a question that came by itself then takes no
plain key any more, and the bottom row, or its own key row, names Alt-A O, which opens
it. A question that found text waiting when it opened waits for
Alt-A O besides, and Alt-A O is good for the run it was pressed for only.

The model
list (Alt-M) has its own 5 s deadline; the picker opens at once and says
`listing models from host:port ... (Esc cancels)` until the list fills it,
Up/Down/PgUp/PgDn typed meanwhile move the selection once it is there, and
Esc abandons it with `listing cancelled`. The model list and the provider list
take the mouse as the menus do: a click on a row chooses it, the wheel moves
the selection three rows, and a click off the list closes it. The second click
of a double click that closed a list is dropped, so it never lands on the
setting under the list; so is a click there that you made while the list was
still on the screen. Both show every
entry there is (a server's whole reply, every saved provider); they used to
stop at 32. A list that a field of Options > AI
opens drops down from that field, as a history list does: the model list under
the Model field, the provider list (Alt-V) under the Provider field, each with
its text at the field's own column, and above the field when the rows below it
cannot hold the list; a long list is cut to the room beside the field and
scrolls. The waiting box, the list and the reason box of one
picker sit in that one place, so the box does not move when the server answers,
and a resized terminal puts it back at the field. What you pick or type in
Options > AI, in **Advanced** too, is written when you press the dialog's Ok;
Cancel leaves everything as it was: settings, key files and what the session
uses. **Save current as...** in the provider list is a save: it writes the
profile and its key at once, and the button says `(saved)`; under the active
name the running address, model and key move with it. Ok and Save current as...
save the settings and the key both or neither: when one cannot be written, a box
says why, nothing changes and the dialog keeps what you typed. With a read-only
settings file (a managed home) Ok then asks whether to use the settings until
you quit.

**Which server gets a key.** A key goes to the server it was typed for, and its
key file remembers that address. A named provider uses only its own key file,
and only for the server of its profile. With no name, `OPENAI_API_KEY` goes to
api.openai.com, `OPENAI_BASE_URL`, `XWPE_AI_ENDPOINT` and the Endpoint you
confirmed with Ok; settings from an earlier version keep their `AIEndpoint`. A
Claude key from `ANTHROPIC_API_KEY` or a hand-made file goes to
api.anthropic.com and `ANTHROPIC_BASE_URL` only, so a Claude proxy named only
by `AIEndpoint` needs that variable or a typed key. A key held back is named in
the pane with what to do. Type a key together with a new address and Ok moves
both; it may be the key you already had, typed or pasted again. A key the field
only shows stays with the address it was for.

Host names are looked up before the deadline starts: a
numeric address or `localhost` resolves at once, other names are bounded by
the system resolver.

**A run that goes round in circles.** A read of a file or a page
(`read_file`, `read_files`, `web_fetch`, `web_search`) that repeats one of the last six calls,
with no file written and no command run since, is not run again: the pane says
`[agent] skipped a repeated <tool> <argument>` and the model reads `(you
already ran this exact <tool>; nothing has been written since; take the next
step)`. Two requests are the same when the tool and the argument match, white
space aside (of a command, its first 300 characters). A command is never skipped; one whose
output is byte for byte what the same command printed before, with no write
between, is answered with `(same output as N turns ago)`. The fourth call in a
row of the same request (three repeats), or the sixth repeat among the last ten
calls, ends the run with `[AI] the run
is repeating <tool> <argument> - stopped (loop)` (`agent end reason=loop` in
the trace) and the review of whatever it wrote. After eight reads among the last
fifteen calls and no write, the next result also says `Enough reading: make the
change now, or reply DONE with what you found.`, once per fifteen calls. How
many tool calls a run may make is `AIAgentMaxSteps` (`XWPE_AI_AGENT_MAX_STEPS`
for one session; 1 to 1000, default 40; a plan run gets four more); a run that
reaches it ends with `[AI] reached the step limit`.

The same watch runs in a Multi-file edit's study (its reads are told and
stopped the same way, with `[Multi-file edit] skipped a repeated ...` and the
same stop line) and in a hosted engine's turn. The editor does not run the
engine's tools, and the engine has rules of its own (it reads a file again after
it shortened its context and runs helpers side by side), so a hosted turn is
never interrupted for this: once, at the fourth identical call, the pane says
`[agent] asked the same thing 4 times; Esc stops it`, and Esc is yours. A hosted
call is the same call only when the engine's whole input is the same and the
same helper asked, so another range of a file, another folder for a search or
another question about a page is another call; a hosted read of a file counts
only while the file is as it was. A read is only a repeat while the file is as
it was: a file you saved or a program wrote since the model read it is read
again. A search or a listing (`grep`, `glob`, `list_dir`) has no state the
editor can read cheaply, so it is never answered from memory: it runs again, and
when it prints what it printed before with nothing written or run between, the
model reads `(same output as N turns ago)`. A file asked for under different
ranges is a repeat only when the ranges show the same text; reading a long file
in parts that differ is never stopped.

**A reply cut by the output limit.** When the server says it stopped at the
limit (`length`; Claude's `max_tokens`), the reply is never acted on and never
joins the conversation. An agent or plan run asks the same turn again with
twice the room (up to 16384 tokens, kept for the rest of the run) and says
`[agent] the reply was cut (length) - retrying with more output room`; a turn
asks again at most twice and a run at most three times, then the run ends with
`[AI] the reply was cut again - the task is too large for this window`
(`agent end reason=cut` in the trace). The room never passes 16384 tokens, and
that cap usually ends a run first: from the default 4096 the room goes 8192,
16384 and then cannot grow, so a run asks again twice; the third retry is
reachable only from a smaller `AIMaxOutputTokens`, and with 16384 or more the
first cut already ends the run. An Edit or a completion whose reply was
cut changes nothing: `[AI edit] the reply was cut (length) - nothing applied`.

**What the pane shows is whole.** A long line of an answer, a thought before a
tool call and a plain reply in the multi-file mode are shown whole, wrapped to
the pane. The record of a tool call shows a command or a path whole up to 4096
bytes; a longer one ends with `... (N bytes)`. A checklist step too long for its
row ends with `...` and is still ticked by its full text or its number (never
by its beginning, so two long steps that start alike are two), and a checklist of
more than 32 steps ends with `(+N more steps not shown)`. A command in the
record is written as the approval question writes it (a line break is `\n`), so
a command of two lines never starts a row of its own. A row of the pane that
is not the editor's own is drawn after a mark, a bar and a blank: a row that
goes on a wrapped line, the command alone on a row of a question after a read,
and a further line of the model's answer. A row without the mark is the
editor's. The mark is only painted: a saved transcript or a copy has none.

**A reply the server did not finish.** A reply is acted on only when the server
said it was finished. The words that say so are `stop`, `end_turn`,
`stop_sequence`, `tool_calls`, `tool_use`, `function_call`, `eos`, `eos_token`,
`end` and `complete`, or no word at all (older servers give none); the words
that say it was not are `length`, `max_tokens`, `model_length`,
`model_context_window_exceeded`, `server_timeout`, `continuation`,
`content_filter`, `refusal`, `safety`, `recitation`, `blocklist`,
`prohibited_content`, `spii`, `language`, `escalation`, `pup_limited_disabled`,
`load`, `unload`, `error`, `abort`, `pause_turn`, `schema_enforcement_failed`,
`malformed_function_call`, `malformed_response`, `unexpected_tool_call`,
`too_many_tool_calls` and `missing_thought_signature`, compared without case.
A reply that was not finished, and one that lost bytes for want
of memory, writes no file and runs no tool: an agent or plan run asks the turn
again (a filter or a refusal once, the others as a cut reply), then ends with
`[AI] the server ended the reply with "content_filter"` and shows a refusal's
text as the answer; the chat says `nothing was run from it` and runs no tool;
an Edit or a completion changes nothing. A word that is in neither list is
not guessed at: a call whose file ends with its `@@END`, or a call on one
line, runs, and the pane names the word once (`a word the editor does not
know: acting on it as it stands`) since a call on one line and an Edit have no
end mark to judge by; a file without its end mark is not written and is asked
for again; the trace says `reply end word unknown word=...` once a session, so
the list can grow. A clean end without the `@@END` of a file is a whole file.

**A long task and the window.** A local model forgets the start of a prompt
longer than its window and does not say so. When the window is known (an
Ollama model, or any backend with `AIContextTokens` set), an agent or plan run
weighs its conversation before every turn against the window less the answer
room (`AIMaxOutputTokens`) and a margin of 1024 tokens, counting with the
bytes per token the server itself reported for that model (kept per model,
from the whole prompt: for Claude the input plus what it read from and wrote to
its cache). At 80 percent of that room the
oldest steps are folded: two thirds of the exchanges between the start of the
task and the newest four go into one message that says, for each, what was
asked and how big the answer was (a command's last line, the files written,
the checklist's state), and tells the model not to re-read what it already
understood. The task's own messages (instructions, earlier chat, your goal)
are never folded and stay the same bytes from turn to turn. The pane says
`[agent] context folded: 9 steps summarised (ctx 27k/32k)` and the trace
`agent fold dropped= kept= est_before= est_after=`. When the task's own
messages and the newest exchange alone do not fit, the run moves to the
`AIModelFallback` model if its window is larger (`[agent] the task does not fit
this model's window (8k): using big (32k)`), and otherwise ends with `[AI] this
task does not fit the model's window` and the ways out that apply: a larger
`AIContextTokens`, a shorter task or project instructions, and about
`AIModelFallback` one of three things: set one with a larger window, when none
is set; the one set has no larger window or its window could not be read, when
that is why the task did not move; or that the fallback was tried and its
window is too small as well (`agent end reason=window`); nothing is sent
first. The fallback model is used only when the server itself told its window
(its profile is read when the task starts); a window nobody could read is not
trusted. A server that answers that the prompt is too long (Ollama and
OpenAI-compatible servers do, as an error mentioning the context length) gets
the conversation folded to half and asked again once; the next such answer ends
the run the same way. The chat's investigation (Alt-A a) is cut to the same
room: the newest messages that fit are sent, and the newest question you typed
always goes with them. An agent run carries earlier chat in at most a quarter
of it. A cut reply never raises the answer room past the window less the 1024
margin. With the window unknown the
chat keeps its fixed 64 KiB of history and nothing is folded.

**How errors read.** Every failure names host:port and the reason:

- `cannot connect to host:port (Connection refused)`: nothing listens there.
- `no address for host <name>`: the endpoint's name resolved to no address;
  no connection was tried, so check the name.
- `TLS handshake/verify failed with host:port: <reason>`: the TLS library's
  reason. Only a certificate that could not be verified adds the advice to set
  the server's CA file (Options > AI, Alt-C).
- `HTTP 401 from host:port: <reason>`: a refused model list, with the reason
  from the JSON body or the status line, and what to do: type the key in API key
  (Alt-K), or check the one that was refused. With Options > AI open it shows in a
  message box over the dialog; Esc closes it and the dialog stays as it was.
- An error sent after part of a reply keeps the text and adds
  `AI: error: <reason>` in the error colour; the session keeps the partial
  text with a note that an error cut it.
- A model saved for another backend is not sent; one line says
  `[AI] model <x> is not <backend>'s; using <y>`.

### The agent on a model of your own machine

If you want the agent to work on a model that runs on your machine, with no
account and nothing leaving it, this is what has been measured and how to
set it up.

**Measured with.** llama.cpp's `llama-server` and the model `qwen4-35b-a3b`
(one request at a time), through the OpenAI-compatible backend, with the
window at 65536 tokens and the permission set to Auto. On 15 small tasks
(find a call chain, fix a failing `make test`, rename a function across three
files, add a function with its declaration, fix a build, follow a three-step
plan, run a command until it prints a word, read a long note and report one
section), three runs each, all 45 runs ended with the task done and its files
right. The agent read 2.3 percent of its replies as no tool call at all and
asked again each time. The largest run used 14.6k tokens of the window.

**Set up.**

```sh
llama-server -m model.gguf -c 65536 --port 8080
```

1. Open Options > AI. Tick **Enable AI assistant**.
2. Under Backend choose **Local server**.
3. In the Endpoint field (Alt-U) write `http://localhost:8080/v1`.
4. Press Alt-M and pick the model the server lists.
5. Under Permission choose what you want: **Ask each action** has the agent
   ask before it writes or runs anything. The measure used **Auto (skip asks)**
   with the review of changes afterwards (`r` puts everything back).
6. Ok (Save Options keeps the choice), then Alt-A g, type the task, Enter.

The server tells the editor its window, so there is nothing to set for it.
The measure used a window of 65536 and no run needed more than 14.6k of it;
smaller windows were not measured. A long task is folded to stay inside the
window you give the server.

**What it does and what not.** On this model the agent reads and searches the
folder, writes and edits files, runs `make` and other commands, and follows a
plan step by step. A model that is smaller, quantised hard or run with a
short window may do less well, and a task that needs a long chain of
different tools or a very large file was not measured. The agent asks again
when a reply holds no readable call and stops after three such replies in a
row.

**How far to trust the number.** It is 15 tasks, three runs each, one model
and one window: a measure of that setup, not a promise for another model.
The window was never full in the 45 runs (the largest used about a fifth of
it). Two tasks were then run again with the window set to 8192 tokens
(`AIContextTokens`) on the same server: the task that fixes a failing
`make test` folded 7 to 15 times a run and was right in 3 of 3 runs, taking 25
to 34 turns instead of 10 to 15; the task with questions in the chat never
needed to fold and was right in 3 of 3. Cutting a reply to fit was not
measured. The questions of **Ask each action** were
answered by the test itself in only a few rows; whether that dial holds
against a model that tries a refused command was not measured. Three runs a
task show that a result is not luck of one run, not how often it fails.
`tests/eval/README.md` tells how to run the same tasks on yours.

## Permission policy

**At a glance.** What asks, what runs, and how to take it back:

| | **ask** (default) | **edits** | **auto** |
|---|---|---|---|
| read a file of the project | runs | runs | runs |
| read outside the project | asks | asks | asks |
| change a file of the project | asks, with the diff | runs, reviewed at the end | runs, reviewed at the end |
| change `.git`, hooks, `AGENTS.md`, `xwperc`, or a file outside | asks | asks | asks |
| run a command | asks | asks | runs |
| a command that wants the internet, web access off | asks | asks | asks |

`Alt-A y` changes it at any time.

- **What a command can touch:** your project, and to read the folders you
  granted and your toolchains. Not your home, your passwords or your keys, and
  not the internet unless you said so. That is the sandbox (Linux with
  bubblewrap); `Alt-A i` says what holds here, and the pane's header says it in
  one word.
- **How to take it back:** the review at the end of a run lists every file:
  `a` keep all, `r` put all back, `f` file by file, `c` commit just these.
  `Ctrl-U` undoes one change in its window.

The rest of this section is the detail, for when one of these is not enough.

The dial governs what the assistant may do without asking. Its levels are
**ask**, **edits** and **auto** (the radio buttons of Options > AI spell them
out as "Ask each action", "Auto-accept edits" and "Auto (skip asks)"):

- **ask** -- every file write and every command needs a `y`/`n`.
- **edits** -- writes apply automatically; commands still ask.
- **auto** -- runs unattended inside the workspace (reads and writes beyond it
  still ask, and so do writes to the files inside it that run code, see
  below). The commands it runs are held in a sandbox where the system gives one
  (your workspace, what you granted, no credentials, no network unless the web
  switch is on, see Containment below); where it does not, they have your files
  and the network (not your environment's keys). The workspace limits what the
  editor's own tools write, and the sandbox what a command can reach. A checkpoint is taken first (the pane says `[agent] checkpoint
  taken - changes are listed at the end; r restores what it holds a copy of`)
  and what the run changed is listed in the end-of-run changeset (keep all /
  revert all / file-by-file / commit). The review holds only what the run changed: untracked or ignored
  files you had before the run are never listed as new and `r` never removes
  them, and changes elsewhere in the repository are not the run's either. A
  workspace git does not track (ignored by the repository around it, or with
  nothing committed), or one git cannot save as it stands (a merge stopped on
  a conflict, the index held by another git process), is checkpointed by
  snapshot instead; there, files beyond the snapshot's bound are never called
  new. A snapshot copies the files open in windows when the run starts. A
  file a command removes or changes that was not open, and that the assistant
  did not write, is not copied: `r` says so for that file and cannot bring it
  back, so a workspace you cannot lose files in belongs under git. Any
  other existing file is copied before the first write the editor knows of:
  the assistant's write_file and apply_patch, and (in a hosted run) an edit
  the engine asks about. The same holds in a git checkpoint for a file git
  does not track, one you had untracked or ignored. The review lists these
  with their diff and `r` restores them; when memory runs short for a file's
  diff its row says `changed, not compared (out of memory)` and `r` still
  restores it. A file the checkpoint did not look at
  (outside the workspace and approved, or below a folder it could not read) is
  copied at that first write instead, and the review says its copy is from
  before the assistant's first write, not from the checkpoint. A file that
  cannot be copied (too large, not a plain file) or that something else
  already changed during the run is named in the pane as left out, and, like a
  file changed by something the editor could not look at first (a command, a
  hook, a hosted engine's own shell), it is listed as `changed, no copy`: `r`
  leaves it, says so, and the last line of `r` counts it as kept. The row says
  `changed during the run`, because the editor cannot tell the run from a save
  you made meanwhile. A file the run moved and then wrote is `changed, no copy`
  too. A file the run changed that you then saved in the editor is listed as
  `saved by you`: `r` leaves it as you saved it, and the last line counts it
  (`reverted; 1 saved by you`). The last line says only the counts that are not
  zero. A file git ignores that a command changed gets no row: one pane
  sentence names the first few and says they have no copy. Files the editor
  keeps for itself (`.git`, its own places and traces) are never listed; a
  `.env` of yours is an ordinary row. In a workspace without git, a build that
  rewrites objects that already existed now lists each as `changed, no copy`,
  where the review used to say `changeset empty`. What the review does not see:
  what a command changes below a folder git ignores whole, a rewrite of the
  same length inside one tick of the file system's clock (2 s on FAT, 1 s on
  HFS+), a file system that stamps no changes, and, on a disk that takes
  `Notes.txt` and `notes.txt` for one name (macOS), a command that only changes
  the spelling of a name, as git does not see it either. One that also changes
  the text is an ordinary row, and `r` gives the old spelling back too (in a
  review kept from an earlier start, the text alone). `chmod`, `chown`, `ln` and a
  rename there and back show as `changed, no copy` with the bytes intact.
  `c` commits only the files git tracked before the run plus the files the
  run created; every other file of the run's, which you had untracked or
  ignored, is named as left out of the commit.  So is a file the run removed
  that your last commit does not have.  If the editor is killed just after the
  commit was made, the next start says so and does not ask about the run again.
  `c` stores each file as `git add` in your terminal would, also when the
  `.gitattributes` that says so is not committed yet or has edits of yours.  If
  one is rewritten while `c` is still asking you something, there is no commit.
  `c` needs git 2.31 or later: with an older git the pane says "git <version> is
  too old to commit from here (2.31 is needed); your changes are in your files:
  commit them in your shell", and nothing is staged.
  Where this system cannot make the private copy the hooks run in (macOS, a
  Linux without bubblewrap, or containment set to Off), `c` commits only when
  the repository has no commit hook; with one, or when git does not say whether
  there is one, the pane says so and to commit in your shell, and nothing is
  staged. Esc while it looks stops the commit.
  The checkpoint and the review keep one record of every path they saw,
  and judge a file by the object behind its name: a file of yours that the run
  renamed is `moved here` and `r` keeps it, a file the run removed is
  `removed` (`r` writes the checkpoint's copy back) or `removed, no copy`, a
  file made unreadable is `not readable now`, a file as large as one the run
  removed is `new, kept` (so is one that may be yours, renamed and changed,
  where the file system does not tell), and the pane says which file each sentence is about.
  What the review could not see (a folder the run closed or the checkpoint
  could not read, a replaced workspace folder, a git that did not answer after
  the run or a sandbox that holds git that could not be started then, the
  walk's bound) is a pane sentence and a count in Messages
  (`[AI] 2 not seen (the pane says why)`), and the last line of `r` reads `ALL
  changes reverted` only when nothing was kept or left unseen; otherwise it
  counts both. PgUp, PgDn and the arrows scroll the pane while the review waits
  for its key. A file of your project that one of your own tools runs is
  marked in its row with that tool (`[make runs]` for a Makefile, `[npm runs]`
  for `package.json`, `[CI runs]` for a workflow file, `[git runs]` for a
  husky hook or a pre-commit or lefthook file, `[shell runs]` for `.envrc`,
  `[VS Code runs]` for its tasks, `[build runs]` for CMake, Dockerfile,
  `setup.py` and the like, `[assistant engine runs]` for `.claude` and
  `.mcp.json`, `[AI reads]` for `AGENTS.md`, and `[runs]` for any file that is
  executable or starts with `#!`); marked rows come first and one line counts
  them (`3 of 12 changed files are run by your tools (git 1, make 1, CI 1).
  They are listed first.`). Nothing is asked and nothing is blocked: the
  sandbox protects your system and your `.git`, and what the assistant writes
  in your project is for you to read before you run those tools. The table of
  names is fixed; a script that a marked file calls, and a project's own
  runner, are not marked. The marks, by the file that gets them:

  | Mark | Files |
  |---|---|
  | `[make runs]` | `Makefile`, `GNUmakefile`, `makefile`, `*.mk` |
  | `[npm runs]` | `package.json` |
  | `[git runs]` | `.husky`, `.pre-commit-config.yaml`, `lefthook*.yml`, `.gitattributes`, `.gitmodules`, and what git's own answer says it reads or runs |
  | `[CI runs]` | `.github/workflows`, `.gitlab-ci.yml` |
  | `[shell runs]` | `.envrc` |
  | `[VS Code runs]` | `.vscode/tasks.json`, `launch.json`, `settings.json` |
  | `[build runs]` | `CMakeLists.txt`, `*.cmake`, `configure`, `configure.ac`, `meson.build`, `build.rs`, `setup.py`, `tox.ini`, `Justfile`, `Taskfile.yml`, `Dockerfile`, `build.gradle*` |
  | `[assistant engine runs]` | `.claude`, `.qwen`, `.mcp.json` |
  | `[AI reads]` | `AGENTS.md`, `CLAUDE.md`, `QWEN.md`, `.xwpe-ai.md` |
  | `[runs]` | any other file that is executable or starts with `#!` |

  The review is answered only by a key you press after it
  is shown: what you typed while the run was ending (the first words of your
  next request, say, whose `r` would have reverted the run) answers nothing. What
  was typed in your file while a question opened, or while it waits there for `Alt-A O`, goes to your
  file as you type; under a box that lies over the file it is kept until the question closes, and the box says how many letters (letters, a paste, the keys that move and delete; a command such as Ctrl-S is not kept), and
  Messages says the question ignored it (`[AI] keys typed before this question were ignored`; for
  pasted text, `[AI] pasted text ignored: answer the question first`). The same
  holds for the file-by-file questions, for the approval of a command or a
  write under *ask*, for the diff box of a write, and for the first-use notices
  of the assistant and of web access. Each row names the file by
  its path under the workspace root and
  the first line the hunk changed, where `Alt-T` / `Alt-V` then jump; `Esc`
  keeps, at the top of the review and inside the file-by-file questions,
  where it keeps the files not yet asked about; `c` commits the listed files
  that git tracked before the run or that the run created, and nothing else
  (a file you had untracked or ignored is named as left out) (the keys are two Messages rows, and `c` is shown only in a
  git workspace), a commit a hook refuses and also changed files (e.g. a formatter that fixes and exits 1) makes no commit, stages nothing and shows the hook's own words in Messages, and the view offers any applicable file fixes with the keys ` a apply all  f each  Esc nothing `; they can be applied to the project without a commit; the review is built again and you press `c` again. A failed write puts every written file back. A file that could not be put back is named in the pane with the reason. An Edit, a completion or a Multi-file change is always previewed
  before it lands. An agent write under *edits* or *auto* is written first and
  reviewed after, in that changeset, and stays one `Ctrl-U` away from undone in
  the window that shows the file.

An agent write is a Save, the same as *File > Save*. When the checkpoint holds the text
the file had (or the run's own earlier write left it), `r` puts it back and no
copy is left beside the file; your own `t.bak` is never touched. When nothing
else holds that text (you edited the file during the run, the run made the file
under that name, the checkpoint has no copy of it, or git could not be asked),
it goes to `<file>.ai-bak` (`t.c` becomes `t.c.ai-bak`; the copy of *File > Save* always
ends in `.bak`, so no name of one is ever a name of the other, whatever the
file is called), the pane says where once, and the review row of the
file names it: `u.c:1: [AI] +1 -1 (kept: u.c.ai-bak)`. A file of yours already at
that name is never replaced or removed: the copy takes the first free number
(`u.c.2.ai-bak`, `u.c.3.ai-bak`, ...), and the pane and the review row name the copy
actually made. The run never writes onto a copy it kept, and a write that
cannot make the copy (no room, a folder that takes no new file) is refused with
nothing written; the line gives the cause and, where there is a fix (a full disk,
a taken name, a closed folder, a name too long), what to do. A write over a text
the checkpoint holds needs no copy, so it goes on in a folder that takes no new
file, as *File > Save* does. `SIMPLE_BACKUP_SUFFIX` changes the copy of
*File > Save* only, never the `.ai-bak` ending. This covers the assistant's
own file tools and the file edits of the hosted engine: the editor asks the same
question at the engine's permission step, keeps the copy before it says yes,
and tells the engine why when it says no. A command the run starts, a hosted
tool the editor does not know as a file edit, an edit the engine's own settings
allow without asking, a window with unsaved text and another editor working on
the same tree are not covered: the review lists what they changed. A change of
yours made between the engine's yes (when the copy is taken) and the engine's own
write is overwritten by that write, and no copy holds it. Another window
stays open for the hosted engine: between its yes and the moment the editor reads
the engine's result (for an edit that gave no tool id, until the turn ends) a
change of yours is told from the engine's own text when the engine wrote with
its Write tool, or with an Edit or MultiEdit the editor was asked about (the
text its box computed stands for the engine's). When the file the editor then
reads is not the text the engine sent (the engine changed it as it wrote, or you
did), a copy kept of it later is not called your change: the line says it cannot
be told whose it is. The same holds for a second edit that arrives before the
first one's result. After an edit the engine made
without asking, the file as it then is stands for the engine's text, and a
change of yours in that window is not kept at the next write. The file
keeps its inode, its other names and its setuid, setgid and sticky bits, and a
bit the system would not keep is named in the pane and in what the model
reads: `(written, but the setgid bit was not kept: ...)`. A failed write gives
the model the same sentence the editor shows for its own Save. A pipe, a
device or a socket is never written, whatever its name, and a file that is not
the one that was checked when the write began (another file put under the
name, or a new hard link made to it) is refused with nothing written. A copy
a write kept is the price of the write and not the run's work: the review never
lists it and `r` never removes it. A file with several names on disk asks at
every dial, `auto` included: the box says `This file has 3 names on disk; one
may lie outside the workspace`, then the whole path on a row of its own, and
that writing changes all of them. Only `y` allows (Enter does not). A yes holds
for the rest of the run for that file with that many names; a name added
afterwards asks again. When a file open in a window was replaced on disk by
another plain file of yours (a program that saves by renaming), the write asks,
as *File > Save* does: `t.c was replaced on disk since this window read it; the text
goes into the file now there, as a copy`. A `y` writes the text into the file
now there as a copy, with no special bit, and the window follows it; `n` and
Esc write nothing, and Enter is not yes. Under `ask` there is one box: the diff
of the write carries these warnings (both, for a file that is replaced and has
several names), and only `y` allows. Under `edits` and `auto`, where there is
no diff box, the warning is a box of its own. A replacement that is a program,
belongs to another user or is not a plain file is refused. Where the system
records no time of making (OpenBSD, an NFS mount before version 4.2, ext3), a
file that was touched since the window read it cannot be told from a new file
that has its number: the box then says `t.c was changed or replaced since this
window read it` and claims no more, and a file with a special bit or another
owner is refused with the reason. A yes for a file with several names is for
that file: another file that is given its inode number, with as many names,
asks again. A hosted engine's write, edit or notebook edit asks the same way
for the same files, at every dial, with the same warnings in the one box of its
diff; only `y` allows, and a yes is not kept for the next write. A
replacement the editor's own write refuses is refused for the engine too, with
the same sentence, and nothing is asked.
A file the checkpoint cannot hold whole as a before image (a pipe, a socket, a
link, or a file over 4000000 bytes, which is refused and never saved cut short)
is left out of the checkpoint and named in the pane with the reason
(`left out of the checkpoint: /work/pipe.c: it is a pipe`); nothing waits on it
and the run goes on.
A revert puts the before image back into
the very same file, with the permission bits the file had before the run's
first write to it; a file the run only changed by a command keeps the bits it
has, and a revert makes no copy. A revert never writes or removes through a
link, at the file name or at any folder on the way, the workspace folder
itself included; it names what it refused. The checkpoint keeps the workspace
folder open, so a folder removed and made again under its name (even one the
file system gives the old folder's inode number) is not the folder the review
listed, and a revert writes nothing into it. The folder stays open until the
next checkpoint or until the editor ends, so a workspace on a removable or
network disk cannot be unmounted before then. The review cannot tell your
hand from the agent's: a file you create yourself in the workspace while a
run goes on is listed as a file the run created, and reverting the run
deletes it.

At *edits* and *auto* the checkpoint is taken before the first step that can
write (a command, an edit), with the line `[agent] checkpoint taken`. The model
is asked at once, and a run that only reads takes none. What you write to a file
yourself until then is yours: `r` brings back that text, not the one at the
start. The dial is read live: raising it with `Alt-A y` while a run waits for
the model applies to the next tool, so a run started under *ask* and raised to
*auto* still ends in the review. A checkpoint that could hold no copy of your
files is not taken; the pane says what failed, then `[AI] no checkpoint: r in the
review will not bring anything back this time`, and the run goes on: Esc stops it.

Reading your project before a start is a wait you can stop. Before a task, a
chat question, a multi-file edit or a hosted session, the editor reads your
instructions file and the files you name. In a folder that is slow to answer a
box says `reading the project` with the seconds, and Esc stops it: the pane says
`[agent] stopped while the project was read; nothing was sent`. A task stands in
the next task box again, a multi-file edit in its next box, a question in the
input row. The assistant may look something up before it answers a question; the
project is read again then, and Esc in that box ends the answer (`[AI]
cancelled`) while what was said so far stays in the talk.

Taking the checkpoint is a wait you can stop. When git is slow, or your folder
is slow to answer while the files are copied (a network folder), a box says
`taking the checkpoint` with the seconds after one second, and Esc stops it. In
such a folder each look at the disk has to end first, so the box and Esc can take
a few seconds. The
run does not go on without its checkpoint: the command is not run or the file is
not written, and the run is cancelled; a hosted session, which takes its
checkpoint first, is not started. The pane says `[agent] stopped while the checkpoint
was taken` and what was not done. A git that never answers is cut at the tool
limit (`AIToolTimeout`) and the pane says `[agent] the checkpoint was not taken:
git did not answer in time`. What you type in the first second is kept and
reaches the editor after the box closes; what you type while the box is up is
ignored, except Esc and the wish to leave (see above).

The checkpoint's copies of your files live in `checkpoints/<time>-<pid>` below
the editor's state folder (`~/.local/state/xwpe`). Each folder carries a small
record of the editor that made it. When you answer the review of a run (keep,
revert, commit, or every file one by one), or the review finds nothing, the
folder is removed as the editor ends, or as the next checkpoint begins. A
revert that failed is not an answer. The editor deletes only what you have
answered: a run whose review you never answered keeps its folder, and no
clock removes it. A quit while the assistant is at work (a request, a command,
Build & fix, a hosted engine in its turn) asks first, and Enter is Cancel: the
work goes on. With nothing at work, leaving the editor with such a review asks
nothing, unless the old text of a file could not be kept: then it names the file.
The next start in the same folder or project says it on the status row, and from
when: `Alt-A O` opens
it, `r` puts the old texts back from these copies (with or without git), and a
file you changed since is listed as `changed since` and left alone.

In the session `r` leaves a file that was changed while none of the assistant's
commands or tools ran and that its write tools did not leave: it is listed as
`by it or by you`, and `f` asks you. A turn of a hosted engine that reports no
tool counts as at work as a whole. What you save in another program while a
command runs counts as the assistant's, also in the moment before the editor
reads of a command that a hosted engine starts by itself. The times are read on local disks:
ext4, btrfs, xfs and tmpfs on Linux, APFS on macOS, UFS, ZFS and tmpfs on
FreeBSD, FFS and tmpfs on NetBSD, FFS on OpenBSD. On other file systems (network
folders among them, HFS+ on macOS) nothing is dated. An editor that
ended in the middle of a run (a log-out, a kill, a crash, the power) is the same:
the next start says `The editor ended while the assistant worked: Alt-A O`. There
`r` puts back the files that are still as the run is known to have left them, and
those changed while a command of the run was at work (same boot of the computer,
one of the file systems above). Any other changed file is listed as `by it or by you`, or `missing` when it is gone:
`r` leaves it, and `f` asks you about each. For this the folder (mode 0700) holds,
from the start of a run until its review is answered, the text of every tracked
file with changes you had not committed, or without git copies of your files.
A run that changed the permission bits of a file has a row for it (`mode 0755 to
0644`): `r` puts them back, and bits you changed after the run stay. A folder has such a
row too, and `r` opens one the run closed before it puts back what is in it.
Access control lists, extended attributes and owners are not looked at. The next start says once in the assistant's pane how many
such runs there are, how old the oldest is and how much space they take; type
`/runs` to see each one, with the first three of your files a drop would take
the copies of and how many more, and keep (`y`) or drop (`n`) it, eight at a
time; a folder you kept is not asked about again in the session. At a start,
the folders of editors that are gone and have nothing unreviewed are removed.
Where the hooks ran on your own files and the editor was killed in them, the new
files the commit had marked with `git add -N` are unmarked at the next start, or
when `/runs` drops the run; while git holds the index the run stays.
The record names the editor by pid, start time and boot, the machine by its
id (`/etc/machine-id` on Linux, the host uuid by `sysctl` or `gethostuuid` on
macOS and the BSDs, or the first network card's address where the system does not
let you read that uuid, as on NetBSD; never the host name, which two machines can
share) and the pid namespace. The same machine with another boot is gone for sure; the same
boot is judged by the process. The folder of an editor that still runs, or of
another machine, is never touched. Folders that cannot be judged (another
machine, no record, another version, a name the editor does not give, a record
that names another folder) are counted apart in the start's line, with the
first one's place, listed by `/runs`, and never dropped by the editor. A
machine id counts only when it is 32 hex digits that are not all one digit
(an id such as 32 zeros, `uninitialized` or `-` is shared by many machines, so
it is no id). A folder whose editor runs here is never offered, id or not, and
a drop judges that again just before it deletes. A
machine with no id still removes its own folder when you have answered its
review (the editor knows it by its own start). It cannot judge another
editor's, so it tells them as "from earlier runs that this machine cannot
judge", and `/runs` asks about each with the plain question "cannot tell if
its editor still runs", the default being to keep it. Two clones of one disk
image must have ids of their own: change `/etc/machine-id` after cloning
(`systemd-machine-id-setup`), and give each NetBSD virtual machine a card address
of its own (QEMU gives all the same one unless told), or two machines that share
a home folder will take each other's folders for their own.

With no workspace folder (none, or a path too long for the system) nothing is
inside the workspace: every write is asked about, and the guards of the
editor's own folders are not skipped. With `/` as the workspace every file is
inside it, and a write to a git hook, a git config or the editor's own files
is asked about there too.

Esc in the review's reading of the changes ends it with `you stopped it`, in
the pane and in the note beside the rows. It is never worded as git not
answering. What was not read is listed as changed, and `r` keeps it.

The checks around a command are waits you can stop too. Before a command that
may change git's data starts, and again after it ends, the editor asks git what
the index holds; an earlier editor's record is checked the same way. When git
is slow, a box says `checking the index before the command`, `checking what the
command left` or `checking what an earlier session left` with the seconds after
one second, and Esc stops it. Esc or the tool limit in the check before a
command means the command is not started. After Esc the task ends (`[AI]
cancelled`, after `[agent] stopped while the index was checked before the
command; the command was not started`). After the limit the model is told
`not started: the check of the index before the command did not answer in time`
and the task goes on. The commit line of the review is refused the same way
(`[AI] not committed`, no ref moved). Esc in the check after a command, or in
an earlier editor's record, keeps that check for the editor's next start and the
pane says so. The question a write of the agent asks git (what it reads and runs
in the repository) is stoppable in the same way, with the box `checking what git
reads and runs`; after Esc the write is asked about as for any repository git
cannot describe, and so is every later write of the same task: the pane says
so, and git is asked again when the next task begins.

**When the assistant makes you wait.** Every step where the editor waits for
git or for your commit hooks works the same way. The editor goes on (builds, the
debugger, the end of the editor on SIGTERM). In the first second nothing shows.
After it a box opens with the seconds. Esc stops the whole step, not one git
command of it. A git that does not answer is stopped at the tool limit
(`AIToolTimeout`), the same way as Esc, with the sentence of the step. What you
type before the box opens is kept and reaches the editor after the box closes, in
the order typed. What you type while the box is up is ignored, except Esc and
the wish to leave: the key of your style that quits (Alt-X, and Ctrl-Q in the
modern style) and the window's close button stop the step as Esc does, even when
typed just before the box opened, then the quit asks what it always asks (unsaved
files). Cancel there keeps the editor open with the step stopped, and the pane
says so. The checkpoint before a task is different, because the task you typed
waits for it: the box says `the quit asks after this`, the question comes when
the checkpoint is taken, and after Cancel the task starts. When it is not taken
(your Esc, or git past the limit) the task does not start and the editor stays.
A second Alt-X leaves at once. Closing the window a task was started from asks before it ends the task.

| Box | What Esc (or the limit) does |
|---|---|
| `reading the project` | nothing is sent; what you typed is kept |
| `taking the checkpoint` | the run, the hosted session or the write does not go on; the pane says what was not done |
| `reading the changes` | the review is not over: it says that you stopped the reading (or that git did not answer), and `Alt-A O` reads it again; `r` keeps its texts |
| `reverting` | the files after the one being reverted stay as the run wrote them; one line says how many (`[AI] stopped: N files not reverted`) |
| `preparing the commit` | nothing is committed |
| `your hooks are running` | the hooks are stopped; nothing is committed |
| `finishing the commit`, `applying your hooks' changes` | Esc is held off, the box says so, so a commit is never cut in the middle; the limit and the editor's end still end it, and the next start finishes or undoes it. Alt-X (Ctrl-Q in the modern style) and the close button do not stop it either: the work ends first, then the quit asks what it always asks |
| `checking the index before the command`, `checking what the command left`, `checking what an earlier session left`, `finishing a commit an earlier session left` | as described above; what is not finished is kept for the editor's next start |
| `checking what git reads and runs` | the write is asked about as for any repository git cannot describe |

Whatever the dial, the argument of `list_dir`, `grep` and `glob` is passed to
the shell as a single word: a pattern with spaces is one pattern, and no
character in it is a command.

**The workspace scope.** The dial decides how much you are asked about work
inside the workspace; it never widens the workspace. One rule, the same for the
built-in tools and the hosted engine, follows links first (a link inside the
project that leads out counts as outside) and judges where a path really lands:

- A write to a file outside the working tree (an absolute path beyond it, one
  that climbs out with `..`, or one that goes through a link leading out of it)
  always asks, under *edits* and *auto* too; the write box carries the `!` mark
  and the words `outside the workspace`, with the place the file really lands on
  a row of its own when a link is on the way, and the pane names the file again
  once it is written. The file is opened at that place, so a link made after
  the question makes the write fail instead of landing elsewhere. A name so
  long that its whole path does not fit is asked about the same way, but the
  write box says `name too long, nothing will be written`, not `outside the
  workspace`, and nothing is written whatever the answer. The Multi-file
  dialog and the read box keep `outside the workspace` for such a name: they
  open or read it from the working folder, where a name that climbs out with
  `..` does reach beyond the tree. A hosted
  request whose path starts with `~` (`~/.bashrc`, `~user/x`) cannot be placed
  and is refused at every dial.
- A write to a file inside the workspace that git, the editor or the hosted
  engine runs or obeys also asks at every dial, *auto* included: `.git` and
  everything below it (hooks, and a config that can name a command), at any
  depth and also where a worktree's `.git` file points. This is the rule for
  the editor's own tools. The review's `r` puts files back and takes no commit
  back: the review names the commits the assistant's git work made and where it
  left HEAD. Git work that the assistant runs as a command writes
  git's own data under the dial you set, and the pane tells you what the
  editor set aside when the command ended.
  At the top of the
  workspace `xwperc`, `.xwpe-ai.md`, `AGENTS.md`, `CLAUDE.md`, `QWEN.md`,
  `.claude/`, `.mcp.json` and `.qwen/`; the same names in the folder the
  editor was started in when that is a folder below the workspace; what makes
  git or a commit framework run a program: `.husky/`,
  `.pre-commit-config.yaml`, `lefthook.yml` (and its `.yaml`, dotted and
  `-local` forms), `.gitmodules`, a `.gitattributes` at any depth, and the
  folder the repository's `core.hooksPath` names (read from its config, no
  git run); and your own config folder
  (`~/.config/xwpe/`, `~/.xwpe/`) when the workspace holds it, as it does when
  you edit a file in your home folder. The same names ask in every project (a
  folder with a git repository) below the workspace, and so does every place in
  the workspace that git runs or reads for one of them or by your own
  `~/.gitconfig` (a hooks folder your projects share, a script, an included
  config), and any git folder whatever its name (a bare repository). When one of
  these is a link, the file it leads to asks too. The box shows the diff under
  `! changes how git, the editor or the engine runs code: <path>`, and `n`
  leaves the file as it was. The hosted engine's writes there ask the same way,
  and the Multi-file dialog marks such a file with the same words. Reading them
  asks nothing. A write into the editor's own state or run folder, when the
  workspace holds it (a home folder inside the project), asks under `edits`
  and `auto`, in a run that took a checkpoint (the folders are named with it),
  with the reason `! writes into the editor's own folders (its sessions,
  checkpoints, run records and approved commands): <path>`. Under `ask` every
  write is asked with its diff and path, and the box has no reason row.
- `read_file`, `read_files`, `read_result`, `list_dir`, `grep`, `grep_in`
  and `glob` run unasked inside the workspace, below your own
  `System-Include-Path` directories (only a value set before you started in
  a project folder counts; one a folder's xwperc sets, or one typed into
  Options > Programming while a folder's values are in force, does not),
  below the roots in
  `AIReadRoots` (xwperc, colon separated) and below folders opened in this session. Anywhere else they ask, at
  every dial, *auto* included, because a read followed by a web fetch is a way to
  send a file out. The box offers `y` (this read), `f` (this folder, until the
  session ends), `a` (always: the folder goes into `AIReadRoots` of your own
  xwperc; `f` and `a` are not offered for your home folder, one above it, or a
  place that keeps credentials or holds one, like `~/.config`) and `n`/`Esc` (the
  model reads an error naming the folder). The pane header shows
  `reads: N folder(s)` while one is open for the session, and `Alt-A r` lists
  both kinds; Enter takes one back. A session's grants end with
  *Clear conversation*, and no grant allows a write. The root folder `/` is never a grant, from the box, the include
  path or `AIReadRoots`: it would switch the scope off.
- `apply_patch` reads the file it edits, so a file outside the workspace asks
  with the same read box before anything is read; `n` gives the model the
  same refusal, whether or not the file exists. The write box follows as for
  `write_file`.
- `grep` and `glob` search from the working directory, so that directory is
  what is judged. A search does not follow a link that leads out of the folder
  it started in, and its result says how many it left alone.
- **Containment, what a command is given today.** Every program the assistant
  starts (`run_command` and the other shell tools, the post-edit hook, git for
  the checkpoint and the review, the `claude` backend, a hosted engine) is
  started through a containment profile that says what it gets. Its environment
  is built from a list instead of passed on from the editor: no provider key
  (`ANTHROPIC_API_KEY`, `OPENAI_API_KEY`, `XWPE_AI_KEY`, the `*_FILE` pointers to
  key files), no agent socket (`SSH_AUTH_SOCK`), no desktop or session bus
  variable, no `LD_PRELOAD` or `BASH_ENV`; `PATH` keeps its absolute entries
  only. `HOME`, the language and locale, the toolchain variables (`JAVA_HOME`,
  `GOPATH`, `CARGO_HOME`, `VIRTUAL_ENV`, `CC`, ...) and git's author and
  committer names stay, and `AIContainEnv` adds names of your own. The `claude`
  backend and the hosted Claude engine keep their own login variables
  (`ANTHROPIC_*`, `CLAUDE_CODE_*`) and the proxy and certificate variables; a
  hosted command of your own keeps `OPENAI_*` and the names in `AIHostEnv`.
  The `claude` backend and the hosted engines never run a `claude` that sits in
  the workspace's own folders on `PATH`. A command also runs with a file-size
  limit (8 GiB, `XWPE_AI_CONTAIN_FSIZE` for one session; 0 is no limit), no core
  file, and no way to gain privileges (`no_new_privs`).
- **The sandbox (Linux, bubblewrap).** Where `bwrap` is installed in a system
  folder and the system gives an unprivileged user namespace, a tool's command
  (`run_command`, `list_dir`, `grep`, `glob`, Build & fix), the post-edit hook
  and every git of the checkpoint and the review run in a sandbox of user, pid,
  ipc, uts and network namespaces. A command sees:
  - the system (`/usr`, `/etc`, `/opt`, `/bin`, `/lib*`, `/sbin`, the Nix and
    Guix stores) read-only, and nothing else of the machine: no `/srv`, `/mnt`,
    `/home` of other users;
  - a private `/tmp`, `/var/tmp` and `/run`, an empty home, and its own
    processes (the editor, your other programs, the desktop and the session bus
    are not there, and what a command leaves running ends with it);
  - your workspace read-write, the folders you granted for reading read-only,
    and the folders of your `PATH` and the toolchain folders under your home
    (`~/.cargo`, `~/.rustup`, `~/.local/bin`, `~/go`, `~/.pyenv`, ...)
    read-only.  Gradle, npm, coursier, sbt, Ivy and Maven also write to their
    caches while they build, so the assistant's commands get those
    (`~/.gradle/caches`, `~/.gradle/wrapper`, `~/.npm/_cacache`,
    `~/.cache/coursier`, `~/.sbt/boot`, `~/.ivy2/cache`, `~/.ivy2/local`,
    `~/.m2/repository`) with a private layer in memory over each: a build finds
    what you downloaded and can write (`mvn install` works), and your own caches
    do not change.  What a command downloads or installs there is there for the
    next command, until you quit the editor; then it is gone.  It is kept in
    memory (`/dev/shm`), up to a quarter of that file system, 4 GB and 150000
    files.  Past that, when a folder in it cannot be looked into, or when the
    folders a command may read or write change, it is dropped and the pane
    says so.  It is dropped too, with a line in the
    pane, when a command left something where a key or login must stay hidden
    from the next one, or when a command cannot be started with it: that
    command is then started once more without it.  A command keeps nothing, and its
    downloads go when it ends, while less than 2 GB are free there, while an
    earlier command still runs, or where the system refuses to take the layer
    again.  It still runs.  A package a command put there is run by later
    commands, and the review of the changes lists the workspace, not these
    caches.  A server a command left running holds them, so commands beside it
    keep nothing.  The files with your logins beside the caches are hidden, but
    a password you wrote into the address of a download can stand in a cache's
    own index, and a command can read it there: keep passwords in the tool's
    login file.  This
    needs bubblewrap 0.11 or later; elsewhere these caches are read-only, and
    the pane says so once.  The layers of a command hold at most half of the
    machine's memory; a write past that fails with "No space left on device".
    A cache or toolchain folder that is a link is found where the link leads,
    but not when it leads into your home's own folders or to a place with
    logins, and not when the link lies where a command can write (your home is
    the workspace): list the folder it leads to in `AIContainRead` then.  A
    cache you moved with a variable (`GRADLE_USER_HOME`, `npm_config_cache`,
    `COURSIER_CACHE`) is not found; a link in its usual place is.
    `AIContainRead` (colon separated folders, your own config file
    only; `XWPE_AI_CONTAIN_READ` for one session) adds more.  Your home itself
    may be listed: it is shown read-only, whatever the workspace, with these
    places hidden (the list below), and the pane says once what stays
    hidden.  One that is `/` or the folder that holds your home and other homes
    stops the start with a pane line that names the key, the folder and why.
    The workspace is judged the same way: one that is `/` or a folder above
    your home (`/home`, say) is too wide to protect, so no command, hosted
    engine or `xwpe-contain` run starts in it, and the line asks you to open a
    project folder (your home itself, or a folder inside it, is accepted);
  - only the folders it was planned to see: when a start is planned, every
    folder the sandbox will show is looked at without following a link that
    you could have made, and its identity is kept. A folder that has become a
    link (or lies below one) by then is not shown: the command is not started
    and the row says `[AI] not started: <folder> was replaced while the
    command was being started, so nothing was run. Start it again once nothing
    is changing that folder.` The same is checked again inside the finished
    sandbox, by `xwpe-contain` before the command runs: a folder that was
    swapped for a link (or for any other folder) after the plan, while the
    command was being started, is not shown either, and the row says the same
    sentence. A folder swapped for a link that leads nowhere ends the
    sandbox's own wrapper before the helper ever runs, and the row names that
    folder too, instead of only saying that the sandbox could not be started.
    Links that the system itself made (`/bin`, `/lib64` on a merged
    `/usr`) are followed, and an editor run as root follows those that root's
    own folders hold. The editor's own git, which shows your workspace and git
    folders through a private layer (an overlay) when it runs your commit
    hooks, cannot be checked from inside: the folder under such a layer has
    the layer's identity. So that start is held: the editor watches every name
    on the way from `/` down to the folder, the sandbox says it is ready once
    every mount is made, and the editor lets it go only if nothing on that way
    was made, removed or moved since before the places were looked at. A
    start that saw a change is not run and names the folder. Files that change
    beside the way do not stop it. If the editor cannot watch (the system's
    few inotify instances, or `fs.inotify.max_user_watches`, are used up) the
    start is refused with a sentence that names the limit, never run
    unwatched. A workspace on a network file system is watched only for the
    changes this machine makes;
  - none of the places where a home keeps credentials, even when something
    bound over them holds them (a workspace that is your home, a granted
    folder that holds `~/.ssh`): `~/.ssh`, `~/.gnupg`, `~/.aws`, `~/.kube`,
    `~/.docker`, `~/.netrc`, `~/.git-credentials`, `~/.config/git/credentials`,
    `~/.npmrc`, `~/.pypirc`,
    `~/.password-store`, `~/.local/share/keyrings`, `~/.claude*`, `~/.qwen`,
    `~/.codex`, `~/.azure`, `~/.vault-token`, `~/.terraform.d`, the shell and
    tool histories (`~/.bash_history`, `~/.zsh_history`, `~/.python_history`,
    the fish history, `~/.psql_history`, `~/.mysql_history`,
    `~/.node_repl_history`), the browsers' profiles (`~/.mozilla`,
    `~/snap/firefox`, and under `~/.config`: `chromium`, `google-chrome`,
    `BraveSoftware`, `vivaldi`), the CLI logins under `~/.config` (`gh`, `hub`,
    `glab-cli`, `gcloud`, `rclone`, `op`, `containers/auth.json`), the files of
    databases, build tools and the display that hold a password (`~/.pgpass`,
    `~/.my.cnf`, `~/.mylogin.cnf`, `~/.gem/credentials`, `~/.m2/settings.xml`,
    `~/.m2/settings-security.xml`, `~/.gradle/gradle.properties`, Gradle's init
    scripts and the keys in its cache (`cc-keystore`), `~/.ivy2/.credentials`,
    `~/.ivy2/ivysettings.xml`, `~/.sbt/.credentials`, `~/.sbt/credentials`,
    `~/.sbt/sonatype_credentials`, `credentials.sbt` and `sonatype.sbt` of each
    sbt version, `~/.npm/_logs`, `~/.local/share/scalacli/secrets`,
    coursier's `credentials.properties` under `~/.config/coursier`,
    `~/.Xauthority`), password databases (`*.kdbx` and `*.kdb` at the top of the
    home, `keepassxc` and `Bitwarden` under `~/.config`), mail
    (`~/.thunderbird`, `~/.claws-mail`, `~/.mail`, `~/Mail`, `~/Maildir`,
    Evolution's folders, `~/.msmtprc`, `~/.mbsyncrc`, `~/.fetchmailrc`,
    `~/.offlineimaprc`) and the editor's own configuration (`~/.xwperc` too) and
    state folders. A login kept anywhere else in the home is not on this list.  A place on this list that you name yourself in
    `AIContainRead` (`~/.ssh`, say) stays shown, because you asked for it, and
    the pane says once in one line that it shows a place where credentials are
    kept.  Do not also let the command see a folder that holds it (your home
    listed, or your home as the workspace): the command is then not started, and
    the line names both folders and which one to change.  The same holds for a
    workspace kept inside such a place.  (`AIHostRead` keeps refusing these places: its
    list feeds the hosted engine.)  Where the same folder is mounted at a second
    path (a bind of your home somewhere else), these places are hidden at that
    path too, and a folder you list or open by that second path is refused with
    a line that names the first path.  The folders on the way from your
    workspace down to a hidden place cannot be renamed or removed by a
    command (`mv ~/.config ~/.c2` ends with "Device or resource busy", so the
    place cannot reappear at another name); a file moved into or out of such a
    folder is copied instead of renamed.  Other places that keep credentials are not on this list;
  - its caches (`TMPDIR`, `GOCACHE`, `XDG_CACHE_HOME`) in its own `/tmp`: a
    build that fills the user's cache folders has them empty there, and an
    offline build whose modules are missing fails with the tool's own message.
  The network is off: a network namespace of its own with only a loopback. With
  the web switch on it is the open network through `pasta` (and `ip`, from
  iproute2): IPv4, with this machine's own addresses, the networks they sit
  on (whatever their addresses are), every route to a network in any of its
  routing tables except the local one (a VPN's, a container bridge's,
  Tailscale's table) and the private, link-local, shared
  (100.64/10), benchmarking and loopback ranges refused: a connection there
  fails at once with "Permission denied", so a service on your machine or
  your LAN is not reachable. A machine with more than 256 such addresses and
  networks gets no sandboxed start and a sentence that says why; the list is
  never shortened to fit. Default routes are not read as networks, and a
  route that goes through the same gateway and interface as the default route
  of its table (a VPN's list of hosts kept outside the tunnel) leads where the
  internet leads, so it is not refused. Two limits: when a VPN sends all
  traffic through the tunnel the internet is the tunnel, and nothing tells it
  from your network; and a VPN that comes up after a long-lived engine started
  is not in that engine's list until its next start. Without `pasta`
  the network stays off. The open network is on for every command for as long
  as the web switch is on, not only for the command that needed it. Names
  resolve inside a command through this machine's resolver, whatever it is
  (systemd-resolved on 127.0.0.53, a router on your LAN, a Tailscale resolver, a
  public one): the sandbox asks one address of its own, which is forwarded to the
  first IPv4 name server of this machine on ports 53 and 853, and nothing else of
  the machine is reachable that way. What the resolver answers (the names of
  your LAN or your tailnet) is visible to commands; the addresses behind them
  stay blocked. The file a command reads as `/etc/resolv.conf` is the sandbox's
  own, one line, never this machine's with its search list. With no IPv4 name
  server the pane says so at the first command after the switch goes on, and
  the containment report carries `dns=none(no IPv4 name server)`; numeric
  addresses work either way. `AIContainLookups : off` (the box *Names in
  commands*) takes away this machine's resolver and the ordinary lookup, and
  the report says `dns=off`; a program that asks a public name server by its
  address can still look a name up, because the routes cannot tell ports apart:
  turn web access off to stop all of it. A lane (`xwpe-contain`) keeps its
  resolver file in a folder of its own, so off and the forward mean the same
  there as in the editor. With the network open the command reads our file
  or none as `/etc/resolv.conf`: a link is followed to its end (up to 8) and
  ours is bound there, a file that is not there is not made, and a link that
  ends in a folder cannot be held. The address names are forwarded to is taken
  only from a file no command can have written: a link that leads to, or
  through, the workspace, a folder you granted or any place you can write
  yourself is not trusted, whether the file is there or not. The system's own
  links (systemd-resolved, resolvconf, NetworkManager, WSL) are not affected.
  On WSL `/etc/resolv.conf` leads to `/mnt/wsl/resolv.conf`: ours is bound
  there, and the command may read that one file (never the folder), so names
  resolve as on any other system. That was tried here on Linux with a link to
  such a place, never on a WSL itself: a Windows host's own resolver
  (the line it writes may name an address only Windows knows) is outside what
  this was shown on.
  Where it cannot be had, or ours cannot be
  made, the command gets no network at all (the machine's file is then no way
  to anywhere), the report says `net=off` with `dns=none(...)`, the header
  says `web(no network)` and the pane says why. A pasta that does not know the
  options that forward names gives addresses only. In `AIContainLookups` the
  words `on`, `1`, `yes` and `true` mean on, `off`, `0`, `no` and `false` mean
  off, and any other word is read as off and said once in the pane.
  A command's result holds only what the command and its own programs wrote,
  its errors with its output. What the programs the sandbox puts in front of
  it (`pasta`, `bwrap`, the helper) write goes to the trace, one
  `contain helper said:` line for each of their lines, the first 4096 bytes
  and then `contain helper words dropped=<n>`; it never reaches the model.
  A command that was not run is told by the editor's own sentence: `cannot run
  <program>: <reason>`, the floor sentence, or `[AI] this command was not run:
  the sandbox could not be started`.
  git runs with no hook and no file system monitor program whatever the
  repository's config says. The one exception is the check `c` makes in the
  review: it runs your own hooks (a pre-commit in `.git/hooks`, husky, the
  folder `core.hooksPath` names) inside the sandbox, whatever the run changed,
  in a private copy of the project folder and of the git folder. Both are
  writable in the copy and dropped when the hooks end, so nothing a hook writes
  reaches your repository: not the index, a ref, a reflog, a state file such as
  `MERGE_HEAD`, the stash or an object, and a process a hook leaves behind
  dies with the copy. They run without network and with an empty home (your
  pre-commit cache is there). When they fail, the box with their words says so
  and offers `g`: it runs them once more with your terminal's network and your
  home to read, for this commit only. The places that keep your logins
  (`~/.ssh`, `~/.npmrc`, `~/.netrc` and the like) stay hidden, so a hook that
  needs one still fails, and the box says so: commit in your shell then. The
  hooks run the project with the assistant's changes in it, as the box says. The
  box names your hook files, and `g` is not there when the assistant changed a
  file your hooks run (the hooks folder, `.husky`, the config that names them)
  since your last commit here: it names that file, for you to read first. The
  project is a copy in that run too, and the next commit starts closed again. `g` typed before the box is no answer. While they run a box shows the seconds: Esc stops them,
  other keys are ignored, and they are stopped after the tool limit or 600 s,
  whichever is longer (`AIToolTimeout` sets more). An Esc typed before the box
  was shown (with the Enter of the commit message) stops them too and is not
  passed on; Esc stops them even when the box itself could not be drawn. The
  other keys typed before the box are not thrown away: they are kept, and the
  editor's next reader gets them, in the order you typed them, once the box is
  closed (a question that follows drops them, as it drops any type-ahead, and
  says so). What they print is kept in
  memory, the last 256 KiB, and shown as its last lines. When hooks accept
  after changing files (a formatter such as lint-staged), the review shows the
  diff, made from the bytes themselves, and asks: `a` applies the changes to
  your project, written by the editor itself, and commits them; `w` (or Esc,
  or Enter) commits without them and leaves your files as they are. Only the
  path and the new bytes come from the hooks: what the file held before and
  its mode are read by the editor itself. A file the review did not list is
  applied only when git tracks it, it is not hidden (assume-unchanged,
  skip-worktree) and it holds exactly what HEAD holds; a file you changed
  while the hooks ran, a removal, a link, a mode change or a new executable is
  shown and the commit is made without it. A commit message the hooks changed
  is offered too, and your pre-commit cache is seen read-only. The commit itself is then made
  by the editor on your repository with hooks off: exactly the bytes the review
  listed, plus the changes you applied.

  A hook that refuses and also changed files (e.g. a formatter that fixes and
  exits 1) makes no commit and stages nothing. Its output and any applicable
  file fixes are shown with the keys ` a apply all  f each  Esc nothing `; they
  can be applied to the project without a commit; the review is built again from
  the resulting project files with your typed commit message kept, and you press
  `c` again to review and commit. A failed write puts every written file back.
  Declining every fix writes nothing. The review lists every
  changed file but the editor's own bookkeeping: `.git` at the repository's
  root, and the copies the editor itself made (the post-edit hook's
  `.ai-hook-<pid>-<name>`, a folder set aside as `.xwpe-held.<n>`), nothing
  else. Every other name is a row, dot paths included (`.envrc`,
  `.github/workflows`, `.husky`), even one that looks like the editor's own,
  and a `.git` in any other folder (a repository the run made, a gitfile, a
  link): `r` restores or removes them. For a file a
  git filter is named for (git-lfs) `r` writes back the stored blob and no
  filter runs, so a git-lfs user runs `git checkout -- <file>` afterwards;
  the pane says so, with the file's name. When git cannot say whether a
  filter is named, or whether the file is a link, `r` writes nothing and the
  pane says whether the sandbox that holds git could not be started or git did
  not answer; press `r` again. `c` says the same when it cannot ask where your
  branch stands, or cannot check the commit it made (the commit is made; it
  is the check that is not). The git
  the editor itself runs (the checkpoint,
  the review, `r` and `c`) is found once on your `PATH` outside every folder a
  command can write, and a program put in your project folder is never taken
  for it, whatever `PATH` and `AIContainPathAllow` say; where the step has no
  file containment, a git found on your `PATH` can be replaced like any other
  program. The checkpoint and the review's reads see your project read-only and
  the repository's own folders read-only whole, with a private copy of the
  index and a private object folder in the run's scratch folder; a filter that
  must write into `.git` (git-lfs) then fails, and the checkpoint takes the
  snapshot copies instead and says so. The same holds when git cannot be asked at all:
  the pane says either that the sandbox that holds git could not be started on this
  system, that git did not answer, or which folder mounted in the project is not
  answering (git would wait for it), and that only the files open in the editor are
  kept, so the review cannot see changes to other files. In a workspace so deep that bubblewrap
  before 0.12, which passes the options in one page, would refuse the private
  copy (its mount options must fit in 4096 bytes), the folder is shown
  read-only whole and a filter that writes into `.git` fails there too. Your
  own `c` has no read-only form: past that edge on that bubblewrap the commit
  is not made, and the pane says the workspace path is too deep for the
  sandbox's private copy of git and to move the workspace to a shorter path. `r` puts a file back from git's copy
  with the editor's own write, and only your own `c` shows git a writable
  repository, where git keeps data (config, hooks and `info` read-only), with
  your project read-only; the editor looks at it afterwards like after git work.
  Your own git settings are read-only; a signed commit also reaches
  the ssh agent's socket, or gpg's folder and agent, but your clean
  filters run before that, where they cannot. Where there is no sandbox
  (macOS, BSD, or the sandbox switched off), a filter that knows the path of
  the agent's socket can still reach it.
  The editor's own git runs none of your hooks, the ones your settings name
  (`hook.<name>.command`, git 2.54 and later) included; `c` runs them as
  your commit hooks. Git 2.54 can switch such a hook off only by its name, so
  with that version the editor reads the names from your settings first; when
  git cannot say them, no git is started and the pane says git did not
  answer. A hook that only the settings of a submodule name is not seen
  there; git 2.55 has no such gap.
  The commit goes to the branch you pressed `c` on: when `HEAD`
  names another one by then, there is no commit. Where your hooks run on your
  own files (no private copy: macOS, BSD), git itself makes the commit, and a
  clean filter that switches branches while git stages for it can still move
  the commit to the other branch.
  A command the assistant runs reads your repositories and cannot change them,
  unless the assistant marks it as git work with a leading `[git] `. Git work
  can add, commit, switch, branch and stash, and fetch while the web switch is
  on. Even then the config, the hooks, `info`, the submodule and worktree
  folders are read-only, every other name git does not write is read-only
  too, and no folder above a repository's `.git` can be renamed away; change
  those with the edit tool, which asks you each time. A commit that git work
  makes is made as you: the sandbox's home is empty, so the editor hands that
  command the names and addresses your own git uses in the project (`user.*`,
  `author.*` and `committer.*`), read from git with your config files and
  includes counted. What a command says itself (`git -c user.email=...`) wins,
  and so does `GIT_AUTHOR_NAME`, `GIT_AUTHOR_EMAIL`, `GIT_COMMITTER_NAME` or
  `GIT_COMMITTER_EMAIL` when you export it, not empty. With no `user.email`
  set, `EMAIL` is the address, as for your own git; with `user.useConfigOnly`
  on, git refuses the commit instead. A file you include for some
  folders only (`includeIf`) counts there. The commit you make with `c` in the
  review, and the hooks it runs, use the same. When the project's own
  configuration names another person or address than your files do, the question
  about git work and the `c` of the review show it, `(from this project)`,
  the name on a row of its own after a bar, as text that is not the editor's; at
  `auto` there is no question. Nothing else gets
  them (not a plain command or an engine) and the editor writes them in
  no trace or report. The first git work in a project, and the first after a
  config file changed, asks git once; with no answer, no identity configured, or
  repositories below the project that disagree, nothing is handed. A command's
  result can show them (`git log` prints the author), and that result goes to
  the assistant's engine whatever the web switch says; with it on, git work can
  also send them out. The sandbox protects your system and your `.git`. What the assistant writes in your project you
  review, and the review marks what your tools will run: a hooks folder that
  `core.hooksPath` moves into the workspace, a file git's config names (an
  include, an alias or filter script, a monitor) and the config files git
  reads are written like any other file and carry `[git runs]` or
  `[git reads]` in the review, from what git itself says (`git rev-parse
  --git-path hooks` and `git config --show-origin --list -z`, with your own
  config files listed first). When git cannot answer, the pane says "the files
  your git runs could not be listed" and unmarked rows may be run by git. This
  holds for every repository in the workspace when the command starts, up to
  50000 folders at any depth: when the workspace is larger the pane says so,
  the report shows `git=protected(partial)` and git work is refused. A
  repository that keeps its refs in reftable is read-only for every command
  of the assistant (a hosted program or engine can commit there)
  and git work there is refused with a line. The pane shows
  `[git]` on such a command before it starts and the bar flashes `git
  writable`. Only one command of the assistant runs in the workspace at a
  time. A command you stopped keeps the workspace until it has really left,
  so it never runs at the same time as the next command (what it already
  wrote is there for the next command to see); the next command waits for it
  and then starts. The wait lasts at most about three seconds from the moment
  you stopped it. After a second a waiting box says "waiting for the stopped
  command" and the seconds, and Esc stops the wait and the commands that would
  follow it (a chat that waited for a search ends its turn and asks the model
  nothing more). A second command is
  refused with a line in the pane while a command you started still runs, and
  when a command you stopped has not left within those three seconds, which
  also refuses every later command at once. When the end of one of the
  assistant's commands is reported (a session of a hosted engine is looked at
  differently, see the hosted engine)
  the editor looks again: a link named `.git` and a repository made in a folder
  that already existed (a bare one loses only its new `HEAD`)
  are set aside in a folder the sandbox never
  shows (beside its place, as `.xwpe-held.<n>`, when that folder is on another
  disk), with a ledger of where each came from, and the pane and the model are
  told (a repository made in a folder the command itself made stays and is
  named). After git work it also compares every git folder the command could
  write, the shared one of a worktree included, with what it was: a name git
  does not write there (a `commondir`, a `gitdir`, a `hooks` folder), a name
  that was a file and is now a link, a second name for a file, a rebase or
  sequencer todo that runs a program (an `exec` or `x` line, with a tab or a
  space, in a rebase you had begun too, whose files are put back) or changes
  the strategy, a changed alternates file, a ref outside heads, tags, remotes
  and stash, in the loose files and in `packed-refs` alike, is set aside, and a
  `HEAD` or `packed-refs` that no longer parses is put back. Git never prunes
  inside the sandbox and ignores replace refs. A `HEAD` or a symbolic ref that
  points outside branches, tags and remotes, and a rebase or cherry-pick whose
  options name a merge strategy, are set aside too. A `todo` line that names a
  ref other than a branch (`update-ref`, `label`), and a line of a rebase's
  `update-refs` list that does, are put back like an `exec` line. The index is
  compared too: a file the command marked assume-unchanged or skip-worktree,
  which would make git hide changes in it, is unmarked and the pane says how
  many (a split index and a SHA-256 repository keep their marks where the
  editor's own reader does not look, so your git lists them and clears them,
  one flag per call); an untracked cache or a file system monitor's record the command added
  to the index, which can hide new files, is taken out and said (the marks you
  had before are left). A lock file (`index.lock`, `refs/heads/x.lock`) left
  after every git of the command has ended is set aside, since it would stop your
  next git. A lock that a running git of yours could hold stays, and one line
  names it; where the system does not show its processes (macOS, the BSDs)
  every new lock stays that way. `refs/bisect` and `refs/rewritten` are let through only while a
  bisect or a rebase is on. A changed `shallow` file is said, not changed: look
  at it before you rely on `git log` or `blame`. Rewriting an index needs the
  editor to read it whole: an index of a SHA-256 repository or of a version the
  editor does not know is not changed, and the pane says its marks were not
  checked. The window: a command you
  stopped and one that ran out of time are looked at as soon as its sandbox has
  ended, and the editor ended by SIGTERM, SIGHUP or a quit looks at a running
  command before it leaves. If the editor is killed (SIGKILL) or crashes, a small
  process beside each assistant command ends that command's whole group, and the
  engine's (politely first, a second later by force; what you ran yourself is
  left; on Linux what took a group of its own in the command's session, as
  `timeout` or a shell with job control does, ends too, and other systems leave
  it; a group that is stopped is ended only when it goes on; on Linux a program
  that made a session of its own, as `setsid` does, ends too unless it was
  started with an emptied environment, and other systems leave it); what the
  command left stands until the editor is next used: before a command starts
  the editor writes a record of what it saw (a `j-<pid>-<n>` file in the `ai-watch`
  folder of its state folder, written whole and then renamed into place, tied to
  the editor's process, its start time and the boot), and the next editor to
  start reads it when the assistant is first opened or its first command runs,
  does the check the dead one never did, and says so in the pane (`the editor
  ended while an assistant command was running in ...`). Because you may have
  made files after the editor ended, the pane adds that you can release what it
  set aside in the review. A record that is cut short, too large (over 64 MiB),
  not yours, or that does not parse is never acted on: the pane says that
  workspace was not checked and nothing was moved, and you should look at its
  `.git`, hooks and config yourself. Tying the record to the editor's start
  time and to the boot holds on Linux, macOS, FreeBSD, NetBSD and OpenBSD, so a
  record is recovered even when another program has taken the dead editor's process number. On any
  other system the record is tied to the process number alone: while another
  program holds that number the record is taken for a running editor's, so open
  the assistant again after that program has ended. An editor older than this
  version, still running on FreeBSD, NetBSD or OpenBSD, leaves the record of a
  newer editor alone and does not recover it. The record of an editor that is
  still running is left alone. Until the next editor starts, git you run in the
  workspace can act on what the command left; while a git command runs the
  same holds. A command that is running when the editor ends can also,
  between its start and its end, make a `commondir`, `hooks`, `info` or
  `config.worktree` in a git folder: any git started while it runs, a shell
  prompt for instance, reads it before the check does. A socket that is in the
  workspace when a command starts (a file system monitor's
  `.git/fsmonitor--daemon.ipc` for example) can be reached from inside the
  sandbox. Git work needs the editor's state folder, which the record and
  what is set aside live in, so without one it is refused with a line, and a
  workspace that would show the state folder, or a part of it, makes the start
  refused. When you open a subfolder of your repository and git finds nothing
  there, the assistant can ask you to show it the whole repository, read only.
  After your yes to that folder (or with it in `AIContainRead`), `git status`,
  `diff`, `log` and `show` work, and so does git work: `add`, `commit` and the
  rest, with hooks, config and info read-only. Before that yes git work is
  refused, and the refusal says how to allow it. The assistant can then read
  the other files of the repository too, also those git does not hold (a
  `.env`, build output). The files outside the folder stay read-only to
  commands: a `git checkout` or `git switch` to a commit that differs there
  starts nothing and says to open the top. The same holds for a `git stash` or
  `git stash pop` that reaches files outside (`git stash push -- .` stashes the
  folder alone), for files outside taken from a commit, and for `git bisect`.
  `merge`, `rebase` and `reset --hard` that reach such a file end with git's own
  error and the same reason; they can leave files of the folder changed, so look
  with `git status`. Nothing of yours outside the folder is lost. When `HEAD`
  moved another way (an alias that starts a shell, a script, `git reset`) and
  files outside stay as they were before, the assistant and you are told
  which. Changes you had staged outside the folder
  go into a commit, as in your own shell. Below the top of a linked worktree or
  a submodule, or of a home kept as a repository, git work is not available.
  The review names the commits git work made; it does not take them back, and a
  command that deletes commits by hand is not reported. Setting
  `safe.bareRepository` to `explicit`
  in your own git config is recommended. A program on your `PATH` that is a
  link is followed only inside the folder tree its own `bin` folder belongs
  to (npm's `bin/x -> ../lib/node_modules/...`, ghcup, pipx, uv, Homebrew).
  When many such links lead into the children of one folder of that tree
  (Homebrew's `Cellar`) and most of what the folder holds is such packages,
  the folder is shown once, read-only, in place of them; a folder of which
  more than half is something else, or that holds hidden files or folders that
  no link leads to (`.env`, `.ssh`), is not shown whole, and neither is the
  folder above it. If the sandbox's command line would still be longer
  than bubblewrap takes (9000 words), the command is not started and the pane
  says so. A link that leads anywhere else (`~/.local/bin/tool -> ~/mytools/tool`,
  `~/bin/t -> ~/src/t/build/t`, a link in a folder in /tmp to a file of your
  home), or into a settings folder or a place your credentials are kept in,
  is not followed: the program is not found and the folder it leads to is
  not shown. When a command asks for such a program, or git's filter does
  (git-lfs), the pane names its folder, once per program. Add that folder to
  `AIContainRead` (the assistant's commands) or `AIHostRead`
  (a hosted program or engine); listing your home instead shows it read-only with its credential places hidden. A
  folder that holds your configuration, data, state or cache folder is never
  shown. The edit hook sees only the
  folder of your configuration named like its program (and `~/.clang-format`,
  `~/.editorconfig`, `~/.prettierrc*`), not the rest of it; a formatter that
  keeps its settings elsewhere formats in its default style, and
  `AIContainRead` shows more.
  The first command of a session flashes what holds it on the bar
  (`contained: namespaces, net off`); with the claude engine or your own hosted
  command the bar is about that program, in the header's words (`not sandboxed`,
  `contained (files; your network)`). The sandbox's first process is a small
  helper, `xwpe-contain`, found in the editor's libexec folder or beside the
  editor: it passes the editor's polite end to the command, reaps what it
  leaves, and reports how it ended. A helper that lies where a command can
  write it (an editor run from its build tree, with that tree as its
  workspace) is copied once per session into a folder of the editor's own that
  no view shows, and every start of the session runs that copy: a command can
  still replace the file it found, for a later session, but not the checker of
  the session it is running in. A copy that cannot be run stops every start
  with a row that names the helper and the copy; the file a command can write
  is never run instead. The copy is made once: if it goes away during the
  session, the next start is refused with the same row rather than copied
  again from a file the session's commands could write.
- **`xwpe-contain` on a command line.** The same program holds a command you
  name, by the same code the editor uses for its own commands, so an
  evaluation run and an editor run are contained alike:
  `xwpe-contain --workspace DIR [--shape tool|cli] [--rw PATH]... [--ro PATH]...
  [--mask PATH]... [--net off|open] [--env NAME=VALUE]... [--report] -- PROGRAM
  [ARGUMENT...]`. The workspace is where the command starts and what it may
  write; `--rw` and `--ro` show more folders, `--mask` hides a file or folder
  last, `--env` gives one variable (never what the loader or the C library reads to
  load code: `LD_*`, `GLIBC_*` such as `GLIBC_TUNABLES`, `DYLD_*`, `GCONV_PATH`,
  `LOCPATH`, `NLSPATH`; nor what a shell expands or starts from (`BASH_ENV`,
  `ENV`, `SHELLOPTS`, `PS4`, `PROMPT_COMMAND`, `ZDOTDIR`, `BASH_FUNC_*`), nor
  the options with which an interpreter loads code (`PYTHONSTARTUP`,
  `PERL5OPT`, `RUBYOPT`, `NODE_OPTIONS`, `JAVA_TOOL_OPTIONS`); search paths
  such as `PYTHONPATH` and `CLASSPATH`, `INPUTRC` and `BASHOPTS` pass; a name
  of your own AIContainEnv or AIHostEnv list that is left out is told at the
  start by its name; nor
  `PATH`, `HOME`, `TMPDIR`, `TERM`, a cache folder the sandbox sets, or any
  `GIT_*` variable but the author and committer name, email and date; the
  refusal names the variable, and a git variable is set inside the command
  itself, for example `sh -c 'GIT_TRACE=1 git status'`). `--shape tool` is a command of the
  assistant's tools; `--shape cli` is the `claude` engine's profile, which holds
  the environment and the limits only, so it takes no places. `--report`
  prints `xwpe-contain: mode=... shape=... fs=... net=...` first, the words of
  the containment report, then the command's output (its standard error is
  merged into it; its standard input is `/dev/null`). `AIContain` is read from
  `XWPE_AI_CONTAIN` (`strict` refuses a start the system cannot hold). The exit
  number is the command's (128+N for signal N) except 64 (the line cannot be
  read), 66 (a folder or place it names is not there), 69 (refused: this build
  cannot hold what was asked, Strict, or the sandbox would not hold the
  command), 126 and 127 (the program could not be run, or was not found).
  `--discard FILE` shows the file as one that takes writes and drops them (a
  program that must write its history somewhere the lane does not keep), `--swap
  SRC:DST` shows the folder SRC, read-write, at DST (where the program keeps its
  own state), and `--net endpoint --forward PORT` carries that one port of this
  machine's loopback into the command's network and nothing else (a local model
  server; the two options go together). They need the sandbox's mounts and its
  network wrapper: on a system that gives neither, and for `--shape cli`, a line
  that asks for one is refused with 69 and nothing runs. A swapped folder is as
  closed as the same folder at its own place: the credentials of a home, the
  hooks of a git folder and a `--mask` inside it are hidden or read-only at DST
  too, and a system place (`/usr`, `/proc`, `/dev`, `/run`) is neither a
  source nor a DST. A source or a `--discard` file that is not there is
  refused with 66. A swapped credential place says so, as a listed one does.
  A `--mask` that holds a `--rw`, `--ro` or `--swap` place, or is that place,
  is refused with 69 naming both (the view would drop the mask). A folder the sandbox never shows (`/`, your home's parent) is
  refused with the option, the folder and the reason, for example
  `--ro lists /, which is the whole file system.` `--ro` on your home shows it
  read-only with its credential places hidden. A credential place you name
  yourself (`--ro ~/.ssh`) is shown, and the standard error says so first in
  the pane's words: `xwpe-contain: [AI] shown to the command because you
  listed it: /home/you/.ssh (a place where credentials are kept).` Where bubblewrap is missing and
  only the helper holds the command, `--rw`, `--ro` and `--net off` are held by
  the helper (`fs=landlock` in the report); on a system that
  gives neither namespaces nor the helper's hold, a tool command that asks for
  `--net off` is refused and told that this kernel cannot hold the network
  without namespaces (the cli shape and the mode Off are told that the shape or
  system gives no sandbox view); `--mask` needs a mount and is
  refused there, and so is a `--ro` or `--rw` folder that holds a credential
  place (your home, for example), because only a mount can hide that place
  inside it. `tests/contain_probe.py proof ...` is the check a lane runs
  inside it: one line per check and `proof: N checks, M failed`.
- **A second wall inside the sandbox.** Before it starts the command the
  helper restricts itself, and so the command and everything it starts, and
  nothing can lift it: Landlock (the kernel's own file and socket rules)
  allows only the places the sandbox shows, refuses sockets and signals that
  reach outside, and a system call filter (seccomp) refuses what would undo
  that: a new `io_uring` (it answers `ENOSYS`, so libuv and Node take their
  ordinary path), a system call of another architecture's table (the 32-bit
  table, x32: the process is ended), `ptrace`, `mount`, `unshare`, a new
  namespace through `clone`, kernel keys and modules. So `strace`, `gdb`,
  `bwrap`, `unshare` and nested containers do not work inside an assistant
  command. The filter is built with libseccomp when the build found it
  (`./configure --without-libseccomp` builds the helper's own table instead).
  Inside the sandbox a kernel older than the one that gave a Landlock right
  loses only that right, and the containment report names it
  (`landlock=2(lacks truncate,tcp,ioctl-dev,...)`); this wall is then a
  second one behind the namespaces, which are the first.
- **Without bubblewrap, with Landlock.** Where the sandbox cannot be made (no
  bubblewrap, a system that refuses a user namespace, a container) but the
  kernel has Landlock version 6 or later (Linux 6.12; the first line of
  `xwpe-contain --probe` says `landlock=N`) and the helper has a system call
  filter, a tool's command and the post-edit hook are still held, by the
  helper alone. This step has a *floor*: the holds a command needs before it
  may run there. The helper proves each on a child of its own before every
  start (it tries to break it; a try that works is a hold that is missing). A
  start holds its floor or is refused with a row that names what is missing;
  it never runs with less. The holds: `outside` (no file outside the folders
  shown can be read, written, created, truncated, renamed or linked),
  `inside-ro` (a place shown read-only inside a writable one cannot be changed
  by any name), `net-off`, `host-ipc` (no host unix socket, shared memory or
  message queue), `signal` (no signal to a process that is not the command's
  own), `terminal` (none can be opened, none is held), `filter`, `nnp`, and
  `lifetime` (the helper ends every process of the command's own when it ends,
  even one that started a session of its own). `xwpe-contain --probe` prints
  what it measured (`held=`); `--probe --canaries` lists each attempt. What it
  tries to reach is its own and carries a random name, so the helpers of two
  editors on one host (even in two containers) never test against each
  other's, and no other program can take the name first. No attempt waits: a
  full listener or a named pipe where a protected place goes (a `.git` link to
  a pipe) is a hold not shown, and the start is refused instead of hanging. A
  protected program that is running (the editor's own, run from its build
  tree) cannot be opened for writing by anyone while it runs, so that attempt
  proves nothing: the helper tries to take its name and reads its own rules
  instead, and the hold is shown when the name cannot be taken and no rule
  lets the program be written. An editor run from inside its workspace starts
  commands; a program a rule lets be written is still a hold not shown. The
  `signal` hold is shown with a witness, a process of your own user that the
  helper makes before it restricts itself: a signal to it must work before and
  be refused after, so a refusal that was already there (a parent that belongs
  to root, as an orphan's does) is not taken for the hold. The helper ends
  everything at the end of a command only while its editor is still its parent;
  a helper left without one ends its command's group and no other process.
  The places are the host's (the system read-only, the workspace writable,
  your granted folders read-only), but the devices are five files (`null`,
  `zero`, `full`, `random`, `urandom`) and not the folder, so none of your
  terminals can be written; the host's `/tmp`, `/var/tmp` and `/dev/shm` are
  not given (other programs' files and sockets are there): the command has a
  scratch folder of its own, made inside the editor's temporary folder (below
  your `TMPDIR`, else `/tmp`), and `TMPDIR` names it for the command. The
  folders are checked here as in the sandbox ("only the folders it was
  planned to see", above): before it restricts itself, `xwpe-contain` looks
  again at every folder the editor planned (the scratch folder, the devices
  and `/proc` too) and gives the command the very folder it looked at, so a
  program that swaps one of them for a link while the command is being
  started gets nothing of the link's target: the command is not started and
  the row says the same sentence. The
  network is off by
  Landlock where the kernel has the rule (TCP from version 4, UDP from 10) and
  by the filter for the rest; the filter refuses every socket that is not
  unix, internet or netlink, and every internet one that is not TCP or UDP
  (SCTP, ping, raw, VSOCK, Bluetooth, ...). The bar says `contained: landlock,
  net off`; the report adds `signal=landlock-scope` and `dev=minimal`.
  A repository's own folder (`.git`, with hooks and configuration, and the
  hooks folder its configuration names) and the editor's own programs, when
  they lie inside the workspace, are read-only for the command. Landlock only
  allows, so the top of the workspace is opened up entry by entry: the command
  can change and make files below the existing folders and rewrite the files at
  the top, but it can make no new name at the top, rename nothing there, and
  so cannot `git add` or `git commit` (the editor's own git can). A link at the
  top is never followed and a file with other names is only read. More than
  4096 entries beside such a place refuses the start with a sentence that says
  so. The files your tools run later (Makefile, `xwperc`, CI files) stay
  writable: the review of the run marks them, as it marks the edit tool's own
  writes. A `.git` folder that is already inside a subfolder (a repository of
  its own below the top) is held like the top one: the folders on the way to
  it are opened up entry by entry too, so they take no new name either, and
  neither does the folder of a linked worktree inside the workspace. Not held, and said: a `.git` folder
  the command makes itself (in a workspace that is no repository, or in a new
  folder), which your shell's git would run, and `/proc`, whose command lines of your other programs of the same user can be
  read. What a namespace gave that this does not: your other processes are
  visible, the home folder is not shown (apart from the toolchain folders), and
  a workspace that holds a credentials folder (it is your home, say) is refused
  with a sentence that says so, since Landlock grants a folder whole and cannot
  hide `~/.ssh` inside it. The git of the checkpoint and the review, and the
  engines, are not held by this step.
  A system that cannot hold the floor (Landlock before version 6, no Landlock
  or no filter, a terminal on the standard descriptors) is not run lower: the
  command is not run and the row says `[AI] not started: without bubblewrap
  this system cannot hold ...`. A kernel older than 6.12 can still have
  bubblewrap and user namespaces, which hold the floor another way.
- **The engines start in an empty home with their own folder.** The `claude`
  backend and the built-in hosted engine run in a network of their own, in
  processes of their own. The system is read-only, and of your home they see
  what your own hosted command sees (below: the toolchains, the folders of
  `PATH`, what you list) plus your git settings (read-only) and the folder the
  engine keeps its login in, `~/.claude`, or `CLAUDE_CONFIG_DIR`. Git commits
  in a repository kept inside the workspace, and in a linked worktree whose
  repository lies elsewhere in your home, as for your own command. Of that
  folder:
  - its login, lock files, talks and their memory (`projects`), plans, history,
    caches and logs are written and kept;
  - what a session you have open runs (`shell-snapshots`, `session-env`,
    `jobs`, `daemon`, `ide`, `rm-guard`, `remote`, `backups`) is an empty folder
    of the engine's own;
  - everything else (`settings.json`, hooks, `CLAUDE.md`, commands, plugins, a
    local install) is read-only.

  `~/.claude.json` is a private copy, dropped when the engine ends. A
  `settings.json` or an engine folder that is not there is made empty before
  the start. `CLAUDE_CONFIG_DIR` naming `/`, your home, `~/.config` or a
  credential place is refused. A grant of a credential place or of the engine
  folder is not passed to an engine; a folder you allow while it runs is
  answered with `the engine cannot see <folder> until it is started again: type
  /clear, or list it in Host reads`. **The engine cannot use your ssh keys or
  logins: `git push`, `gh` and `npm publish` do not work from inside it. Run
  them in a terminal, or set `AIContain : off` in your own config file.** The
  pane says this once a session.

  A file the sandbox does not reach can still be changed when the engine asks
  with Write or Edit: the box shows the change at every dial, and after your
  `y` the editor writes that text itself, the way its own agent's writes are
  made (the old text is kept). The pane says `[agent] the editor wrote it for
  the engine: <file>`, and the engine is told that the file is on disk and that
  its own tools do not see it. A folder that is not there is made for the new
  file (`[agent] the editor made its folder: <folder>`). A Read you allow is answered with the text, at
  most its first 64 KiB. A file in a place of credentials (`~/.ssh`) is refused
  without a question, and so is a notebook cell: the engine is told to send
  the whole notebook. In a folder of `AIHostWrite`, and with `AIContain` off,
  the engine writes the file itself.

  Three things are told, not prevented: a `settings.json` that is a link can be
  replaced, a file you save by renaming while the engine runs becomes writable
  to it, and it can make new names in its folder, links among them. Your own links are followed, read-only: a file or
  folder of `~/.claude`, and those inside `skills`, `commands`, `agents` or
  `plugins`; a `projects` folder kept on another disk is writable. A link that
  came while an engine ran is not followed, also after a restart of the editor,
  and the pane names it. If you made it, list its target in `AIHostRead` or make
  the link again. A link that came among the talks is named too, because your
  next session would write through it: remove it if you did not make it. Each gets
  one line, such as `[agent] ~/.claude/settings.json changed while the engine ran: your next
  claude session obeys it. Look at it if you did not change it.` What else
  follows from the empty home: caches (`~/.cache`, those of Go and
  ccache) start empty and lie in memory, and `~/.cargo` and the downloads of
  npm, Maven, Gradle, sbt, Ivy and coursier are read-only (list one
  in Host writes to keep it); a login through `~/.aws` or gcloud (Bedrock,
  Vertex) and git over https with a stored password do not work inside; hooks
  and helpers your settings name outside `~/.claude` need Host reads; what the
  engine learns into `~/.claude.json` (trust, tips) is dropped. The talks and
  memory of all your projects in `~/.claude/projects` stay readable and
  writable, your next session obeys that memory, and the engine can read and
  replace its own login.

  `/run`, `/tmp` and `/var/tmp` are empty folders
  of their own (apart from a folder there that holds the engine's program or
  is on its `PATH`, shown read-only; for the hosted command of your own
  (`AIHostCommand`) also every folder its command line names by an absolute
  path, such as the folder of its script), and your runtime folder is hidden,
  so the sockets of the session bus, your user's systemd and an X server are
  not reachable. A folder shown that way is the whole folder, read-only, and
  only when it lies strictly below `/run`, `/tmp` or `/var/tmp`: a file
  directly in `/tmp` or `/var/tmp` is not shown, and neither is the folder.
  Nothing of your home is shown because a command names it: a script of your
  hosted command kept there (`python3 ~/engine.py`) is not found, and the line
  that says the engine could not run names the file, with the exit status and
  what to do (`could not run python3: the sandbox does not show
  ~/tools/engine.py (exit status 2). To let the engine read it, add its folder
  /home/you/tools to Host reads (Options > AI > Advanced), then Ok both
  boxes`). A script right in
  the home, or in a place your credentials are kept in, is not offered for
  listing, since the listing would show the whole home or be refused: the line
  says to move it to a folder of its own and list that. Only the program of the
  line, and for an interpreter its script, are ever named, and only when the
  engine ended with status 2, 126 or 127; an engine that ended with its own
  error says only that (`exit status 3`), whatever files the line holds.
  `~`, `$HOME` and a relative path are read for that sentence only, never to
  show anything. A
  socket in a folder that is shown stays connectable (read-only does not stop
  a connection). Your runtime folder is never shown, nor a folder that holds
  it or lies in it, whatever the command line names. A folder is shown once,
  where it really is. A name that reaches it through a link, with a `..`,
  in quotes with spaces, or inside a colon separated value
  (`A=/tmp/a:/tmp/b`) still works where it was written: the name is made a
  link to the folder. A name never shows more than the folder itself would.
  **Your own hosted
  command (`AIHostCommand`) starts with an empty home when it is contained
  (Linux with bwrap and passt)**, as the assistant's commands do: your login,
  settings and history are not there to read or send. Where it cannot be
  contained it runs as it would in a terminal and the status line says
  `not sandboxed` (plain colour, not the red of `UNCONTAINED`, which stays for
  the assistant's own commands running unheld); nothing is refused for a
  missing tool, and then the empty home,
  the hidden credential places and the names below do not apply. The pane
  says so once per session, and on Linux says to install bubblewrap and passt
  to sandbox it. The home is empty at every path where the same folder is
  mounted: a bind of it at another path, a part of it (`~/.ssh`) or one file
  of it (`~/.netrc`) mounted again is hidden there too, and a folder you list
  by such a second path is refused with the line naming the first path (list
  that one). A folder of the home that lives on its own file system (bound
  from a persistent volume, or a data disk mounted at `~/data`) is hidden at
  that file system's other mount too; a system folder bound again inside the
  home (a chroot's `/usr`, or `/` itself) is not. A file of the home mounted again and since replaced (an editor
  that saves `~/.netrc` by rename) can be hidden only with the folder that
  holds the mount; when that folder holds your workspace or a listed folder,
  the start is refused with a line naming the mount to remove. A copy of your home (a snapshot, a backup) is another folder and
  is not hidden; neither is a mirror made by another file system, a hard link,
  or a mount made while the command runs. `AIContain: off` in your own config file lets a hosted
  program go; `XWPE_AI_CONTAIN=off` in the environment does not, it only
  switches off the assistant's own commands.
  The programs under your home that its `PATH` names, and the toolchain folders
  (`~/.cargo`, `~/.rustup`, `~/.sdkman`, `~/.nvm`, `~/.local/bin`,
  `~/.local/share/pipx`, `~/.local/share/uv/tools`, `~/.local/share/uv/python`,
  `~/.pyenv`, `~/go`, `~/.local/lib`, `~/.asdf`, `~/.volta`, `~/.bun`,
  `~/.nodenv`, `~/.local/share/mise`, `~/.local/share/pnpm`, the file
  `~/.tool-versions`, Maven's `~/.m2/repository` and the caches of Gradle, npm,
  coursier, sbt and Ivy), are shown read-only, so its
  tools still run. When your workspace is the top folder of a linked worktree or
  a submodule whose repository lies elsewhere in your home, that repository is
  shown too: `git status`, `log`, `diff` and `show` work. In a linked worktree
  `add`, `commit`, `stash` and a new branch or tag work as well; its shared
  folder itself stays read-only (settings, hooks, the main checkout's state), so
  git may print `Unable to create packed-refs.lock` after a commit that landed,
  and deleting a branch, dropping the last stash and `worktree add` fail there.
  A submodule's repository is all read-only: every change fails. A line says why, and
  you commit in your own terminal, when one of these fails: `add`, `commit`,
  `stash`, `checkout`, `switch`, `reset`, `restore`, `revert`, `merge`, `rebase`,
  `cherry-pick`, `am`, `pull`, `fetch`, `mv`, `rm`, `gc`, `update-index`,
  `update-ref`, and `branch` or `tag` when they create, rename or delete. Every
  other command (`config`, `worktree add`, `notes` and `remote add` among them)
  and your aliases get git's own words only. The repository has to
  name your checkout itself, and a home kept as a repository is not opened this
  way. Know one limit: a bare repository that keeps your home's files under
  another name (`~/.dotfiles`) cannot be told from any other, so a linked
  worktree of it shows that history, read-only. Another: the stored git
  passwords and `~/.netrc` are hidden as they are when the command starts. If
  your home is in `AIHostRead` and one of them is written or replaced after
  that, the command can read it: start the session again.
  A folder below a checkout's top gets no repository. In a repository it may
  write (your workspace's own, or one inside an `AIHostWrite` folder) it can
  commit, add and stash. `config`, `config.worktree`, `hooks`, `info` and
  `modules` are read-only to it from the start of the session, so it cannot
  change `.git/hooks` or `.git/info/exclude`. Its own `git config`, `remote add`
  and `submodule add` work: xwpe shows you the command in a box and, on `y`,
  writes the settings itself. `n` or `Esc` leaves them as they were. A setting
  that names a program is marked `Careful`. After two noes in a turn it does not
  ask again. A command you have just allowed is not asked about a second time,
  unless it names a program; the tracking of a branch is written without asking.
  The pane names each setting that was changed. Where your `git` runs only from
  its own folder, the session has it as it is, and these fail. The box shows
  everything a `y` would write; a long one is read with `PgDn`, and `y` counts
  only after its last row.
  It can add a linked worktree, commit in it and remove it; the worktrees that
  were there when the session started stay read-only to it (one inside your
  workspace takes its commits).
  Those that were missing are made empty first and taken away at the end if
  still empty; no file is made in a bare repository. A session of the built-in
  hosted engine is held the same way. Nothing you or it wrote in your git
  folders is moved, removed or put back when the session ends, so what you did
  with your own `git` meanwhile stays. Three things are an exception. A
  `commondir` that appears directly in a repository is set aside and said, while
  the session goes on and at its end, since no `git` of yours makes one. So is a
  link that appears in the folders git writes (a reflog or a ref, for example),
  because your next commit would write through it; links that were there before
  the session stay. When there are very many, the further ones are removed and
  the file `ledger` in the folder that the pane names says where each led. A
  folder that another program keeps there as a link, and a link in a repository
  made during the session, are named and kept; the store of git-lfs or git-annex
  is set aside, since each `git add` of a file they filter writes there. After a
  kill of the editor the next start does this look. A link you made more than
  three seconds after the session or the chat's engine ended stays then. A
  `.git` folder that became a file or a link is set aside only when the old
  folder was deleted; otherwise it is kept and said. A repository that was not
  there at the start and whose hooks or settings could run a program is named in
  the pane and kept. While the session goes on, a project file your git runs or
  reads (a hook in the folder `core.hooksPath` names, an included config) that
  changes after a turn has ended is named in the pane too, whoever changed it,
  and stays as it is. What a quit or a kill left unsaid, the next editor says.
  Two limits. The read-only hold is on the file or folder that was there at the
  start: when your own `git` replaces one during the session (`git config`
  writes a new `config`), or you delete one and make it again, the new one is
  not held. The pane then names each setting or hook added or changed since the
  start, by you or by the command, and moves nothing. One that changes again and
  again is named three times, and after forty such lines the rest is not named.
  A held name that is a link to nothing is said too. And if `AIHostWrite` names a folder inside a `.git`
  (its `hooks`, say), that folder is written as you asked.
  A login kept inside an install is hidden: npm's in Volta, nvm and pnpm (its
  global folder too), `pip.conf` of a pyenv, mise, asdf or uv Python and of a
  pyenv virtualenv, and SDKMAN's Maven `settings.xml`. `~/.config/mise/config.toml` is shown read-only when its
  only table is `[tools]`; with anything else in it, it stays hidden. Anything
  else it needs from your home, a script or a data
  folder, you list: `AIHostRead` (folders, colon separated, read-only) and
  `AIHostWrite` (folders it may also change), in your own config file, as the
  fields **Host reads (Alt-R)** and **Host writes (Alt-T)** in Options > AI >
  Advanced, or as `XWPE_AI_HOST_READ` and `XWPE_AI_HOST_WRITE` for one session.
  They are checked as `AIContainRead` is: `/`, the folder that holds your home
  and other homes (your home itself is shown read-only with the credential
  places hidden), `/tmp`, `/var/tmp`, `/run`
  or a folder that holds them, and your runtime folder are refused, and the
  start is refused with a line that names the key, the folder and the reason
  in the pane. A folder that is one of your credential places, or lies inside
  one (`~/.ssh`, `~/.gnupg`, `~/.aws`, `~/.config/gh`, the editor's own
  configuration; the places are listed above), is refused in the same way. A
  folder that holds one is shown with that place hidden: what your credential
  places hold stays hidden, over any folder you list. A path on the command
  line that lies in your home is not shown by naming it: list its folder in
  `AIHostRead`. Both keys hold for the built-in engines too. A start folder's
  `xwperc` cannot set either key. What the engines can reach is the
  *endpoint*: one port of your machine's loopback that the editor forwards to
  a small proxy it runs itself. The proxy tunnels `CONNECT <host>:443` and
  nothing else, only for the hosts it lists (`api.anthropic.com`, the model host, and
  `platform.claude.com`, the host of the login and of the renewal of a
  subscription's token; the claude.ai connectors' host, which reaches your
  mail and drive, and every telemetry host are not on it), only with the
  credential the editor gave the engine in `HTTPS_PROXY` and `HTTP_PROXY` for
  this session (a request without it gets 407), and never to an address that is
  not public: loopback, private, shared, link-local, unique-local, multicast and
  the IPv6 special-use ranges are refused whatever name leads to them. It reads
  nothing of what it carries (the tunnel is the engine's own TLS), closes a
  request that does not arrive in fifteen seconds and a tunnel that is silent
  for two minutes, and serves at most six at once; it runs on the editor's own
  loop, so a slow or hostile client cannot hold the editor. Every request is a
  line in the trace (`egress allow host=... port=443`, or `egress refuse
  host=... reason=<not-listed|port|private-address|no-credential|...>`). A
  program of the engine that ignores the proxy variables has no other way out:
  every other route in its network is refused. The proxy variables you set
  yourself (`ALL_PROXY`, a corporate `HTTPS_PROXY`) are replaced inside the
  sandbox, where they would not be reachable, `NO_PROXY` is empty, and
  `CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC=1` asks the Claude engines to make
  no call besides their provider's (telemetry, update checks). While
  the web switch is on the engine's own web tools need the web, so it gets the
  open network (the machine and your LAN stay refused) and no proxy. Where
  pasta is missing the engine runs as it did before and the report says
  `net=uncontrolled`; it then has your files as in a terminal. Held, the header
  says `contained` and `AIContain : strict` starts them. **Your own hosted
  command (`AIHostCommand`)
  has the network it has in your terminal**: the internet, your LAN and this
  machine, so an `aider` that talks to a model server on `localhost` works, with
  your own proxy variables. Its files are held as before, and the header says
  `contained (files; your network)`. What no folder hides on that network, the
  sockets your desktop listens on by name (X11's), is closed to it where the
  kernel can (Landlock 6, Linux 6.12). To narrow it, name hosts in
  `AIEgressHosts` (below): it then reaches only those, through a proxy of its
  own. A host the list keeps an engine from is one line in the pane, once a
  session: `[AI] refused api.example.com: not in AIEgressHosts (Options > AI >
  Advanced)`. On Linux with the
  helper, a system that has neither the sandbox nor the floor of the step
  without bubblewrap does not run the assistant's commands at all (the row
  says what is missing). Where there is no helper (a system without Linux's
  Landlock and seccomp calls) or with `AIContain : off`, the commands have
  your files and your network too, the header says `UNCONTAINED`, and the
  first run of a session says in the error colour what is held, what is not
  and why (the missing package, or the setting that refused). `AIContain : strict` refuses every start of a profile
  the system cannot hold, saying so; `standard` (the default) runs the
  commands with what is held and says what is not; `off` keeps only the
  environment list. **Options > AI has a Containment radio** (Strict,
  Standard, Off) for `AIContain`, with one line under it that says what this
  machine can hold (`this system: namespaces, landlock 6, seccomp (libseccomp),
  pasta`, or `this system: none (FreeBSD): environment and limits only`, with
  `install bubblewrap` or `install passt` after a semicolon when that tool is
  missing, `passt fails here` when it is there and cannot make a network (the
  commands then have none), and `no helper` when `xwpe-contain` is not there). The dialog opens
  at once: the line says `checking the sandbox...` until the editor has asked
  the system (a separate process does that, so Esc, Ok and every field work
  meanwhile), and the answer is written on the line when it is known; the
  Containment info row of the Alt-A menu does the same in the pane. The radio shows
  the mode in force: a session started with `XWPE_AI_CONTAIN` shows it and
  labels the row `Containment (env):`, and Ok on a radio you did not touch
  keeps the file as it was, so the environment never becomes configuration. A
  value in `AIContain` that is none of the three words is read as `standard`,
  never as `off`. `XWPE_AI_CONTAIN_FORCE` (tests only, honoured for a hosted
  program only when the test guard `XWPE_TEST_SEAMS=1` is also set; words
  separated by commas) makes the system answer with less: `none` (no sandbox and no
  helper restrictions), `no-bwrap` (the helper alone), `abi=N` (Landlock no
  newer than version N: it masks what the kernel has, it is not an older
  kernel), `landlock=none` and `seccomp=none` (the helper loads no Landlock
  rules, or no filter), `start-abi=N` (the cap applies to the start only, not to
  the helper's probe), `no-pasta`, `no-layers`, `layers`, `naive-pid1`, `helper-noexec` (the session's
  copy of a helper that lies where a command can write it cannot be run, as in a
  run folder mounted noexec: every start is refused with a row that names the
  helper and the copy), `old-pasta` (the network wrapper is taken for one that
  does not know the options that forward names: commands get addresses only),
  `helper-word` (the helper writes one fixed line of its
  own before the command, `helper-word=N` writes
  N; it shows that the sandbox's words stay out of the result).
  `XWPE_AI_EGRESS_TEST_UPSTREAM=<host>=127.0.0.1:<port>` (tests only, the
  environment and never a config file) sends that one listed host name of the
  engine's proxy to a listener of the test's own, the only exception to the
  refusal of local addresses, and `XWPE_AI_EGRESS_TEST_IDLE_MS` and
  `XWPE_AI_EGRESS_TEST_SETUP_MS` shorten the proxy's two limits; the
  containment report names each that is set (`egress-seam=...`).
  An engine that talks to a model server on your machine (Ollama, or one that
  speaks its API) has a second kind of endpoint: its one port leads to an
  **Ollama filter** the editor runs, not to the server. The filter is a plain
  HTTP proxy on the editor's own loop, with the proxy's limits (a request that
  does not arrive in fifteen seconds is closed, at most six connections, a
  connection may be silent for ten minutes because a model that is loading says
  nothing). It relays only `POST /v1/chat/completions`, `GET /v1/models`, `POST
  /api/chat`, `POST /api/generate`, `GET /api/tags` and `POST /api/show` to the
  server named by `AIEndpoint` (a query is allowed after the path), and only
  when that server is plain `http://` on this machine (`localhost`, a
  `127.x.x.x` address or `[::1]`). Everything else is answered and never
  reaches the server: `/api/pull`, `/api/push`, `/api/create`, `/api/delete`
  and `/api/copy` (which would let code inside reach the network through the
  server, or destroy your models) and every other path get 403, a wrong method
  405, a path written to look like another one (`..`, `%`, `\`, `;`, `//`) or
  a whole URL or a `Host` that is not the filter's own get 403, a body of no
  known length 411 and a body over 16 MiB 413. The filter writes its own
  request to the server, with `Connection: close` and exactly the
  `Content-Length` bytes of the body, so a second request behind the first
  never reaches it, and answers are relayed as they arrive (a streamed chat
  reply is not held back). The engine is given `OPENAI_BASE_URL` for the filter
  and `OPENAI_API_KEY=local`: it has no secret, and the filter asks for none.
  Every request is a line in the trace (`ollama-filter allow path=/api/chat`, or
  `ollama-filter refuse path=... reason=<not-allowed|method|path-trick|absolute-uri|host-header|length|too-large|endpoint-not-local>`).
  Only the filter is in this step: the Qwen engine that selects it comes with
  its own profile, and `XWPE_AI_CONTAIN_TEST_ENDPOINT=ollama` (tests only, the
  environment and never a config file) gives the claude backend's profile the
  filter instead of the proxy so the filter can be tried; the report names it
  when set.
  The scope judges the paths tools name, not what is inside a command line.
- **What a sandboxed command still can do, and what the limits cost.** It can
  use the workspace and what you granted, the network when the web switch is
  on, and a socket inside the workspace. `no_new_privs` makes a set-user-ID
  program give no extra rights, so `sudo`, `su`, `pkexec`, `fusermount` (sshfs,
  AppImage) and `newuidmap` (rootless podman) do not work inside an assistant
  command. The file-size limit ends a writer that passes it with SIGXFSZ; raise
  it with `XWPE_AI_CONTAIN_FSIZE` (0 for none). A limit above the one the
  editor inherited is lowered to the inherited one.
  Where `xwpe-contain` is missing, the folders a command sees are the ones the
  sandbox bound and nothing looks at them again before the command runs: the
  report says `places are not checked (xwpe-contain is missing)`, and the first
  command of a session says it in the pane. A command can also change a file of
  the workspace for a later session, the helper the editor found there among
  them, and with bubblewrap the editor's own program too (without it that
  program is read-only, above); that is true of every file a command may write,
  and is no part of the sandbox's promise.
- **Working in your home folder.** Your home is not a project: the shell, the
  login and the desktop run files of it by themselves. When the workspace is
  your home (or a folder such as `~/.config` or `~/bin`), a command is asked
  about at `auto` too, and the header shows `edits`, the dial that holds.
  Whatever you answer, a command cannot write or make anything whose name
  begins with a dot at the top of your home, nor `~/bin`, `~/Desktop` and
  `~/snap`, nor what your start files and settings lead to: the target of a
  link, a file they run or read, a folder of your `PATH` and variables like it,
  with the rest of that installation (`~/miniconda3`, a venv). It cannot make a
  new entry at the top either (`mkdir ~/new`, `git clone` there); the
  assistant's own edit can. Other folders and files are writable as in any
  project. When such a file has a second name (a hard link), or your home has
  more than 1024 entries at its top, a command can write nothing there, and the
  pane says why. An edit of one of those files is put to you at every dial.
  Claude Code (`Alt-A g`) is held the same way. Where it cannot be contained
  (no bubblewrap or passt, or `AIContain : off`), each of its commands is asked
  about there, at every dial, and the question says so. The editor reads your start files and the small files below
  `~/.config` and `~/.ssh` to find what they name. It cannot follow a name that
  a script puts together (`D=~/dots; . $D/x.sh`) or a line of your crontab: keep
  those in a dot folder, or look at them in the review.
  A project that holds a file one of your start files is a link to (`~/dotfiles`
  with your `~/.bashrc`) is a project like any other, but at `auto` a command is
  asked about there, with that file's name; a yes may write it.
- **Engines and your home folder.** An engine (the `claude` backend, a hosted
  engine) never runs a program from a `PATH` folder inside the workspace: a
  project could have put it there. Your home folder is the exception. Start the
  editor there and an engine in `~/.local/bin`, `~/bin` or another dot folder of
  your `PATH` (`~/.nvm/...`) starts as it does from your shell, because no
  sandboxed command can write those places. It does not start, and the pane says
  why, when a command could have put or changed it: in a folder with an ordinary
  name (`~/project/bin`), through a link that leads to one, in a git repository
  below a dot folder (`~/.local/src/x`), when the file has a second name (a hard
  link), in a folder of `AIHostWrite`, with `AIContain` off, and where
  bubblewrap is missing or cannot work (macOS, the BSDs). Then name the folder in `AIContainPathAllow`
  (colon separated folders, your own config file only; `XWPE_AI_CONTAIN_PATH_ALLOW`
  for one session; a folder may be any length the system takes and may hold
  spaces, and one longer than that is ignored) or start the editor in a
  project folder instead. Starting
  the editor in `/` makes every `PATH` folder "inside the workspace", so every
  engine is refused; the message names the folder.

Whatever the dial says, a command the assistant runs **cannot reach your
screen**: it runs in a session of its own with no terminal attached, so its
output comes back only as text in the assistant pane. A command that writes to
`/dev/tty` used to paint straight over the editor -- the screen went black and
the command's lines scrolled across the file until the next repaint. The same
holds for the external agent CLI behind the *Claude Code* engine and for the
post-edit hook.

While a command or a web tool runs the editor goes on taking keys, and the
pane's last line says `[agent] running run_command ... (result follows)` (or
`web_search`, `web_fetch`) for the whole run; Esc ends the task and the command
with it. A command gets `AIToolTimeout` seconds (default 600, ten
minutes; *Command limit* in Options > AI > Advanced, or
`XWPE_AI_TOOL_TIMEOUT` for one session; whole seconds, at most 86400, and a
value that is not all digits, is 0, or is above that keeps the default); past
that its whole process group gets
SIGTERM, and SIGKILL two seconds later if it is still there, so a command that
ignores SIGTERM ends at the limit plus two seconds. The pane then says
`run_command timed out after N s` and the model reads
`TOOL ERROR: timed out after N s`. A command that ends with a status other
than 0 is said in the pane whatever the model answers:
`[agent] run_command failed, exit status N: ` and the first line it printed
with words, or the status alone when it printed none (status 127 and
`not found` for a program the sandbox does not show). The bound reaches the command's process
group. With a sandbox nothing runs on after its command: a detached program
(`setsid`, `nohup ... &`) and a background job (`server &`) end with it.
Without one, on Linux a program that detaches itself from the group is still the
command's: it is ended at the limit, by Esc and when you quit. It is known by a
word xwpe puts into the command's environment (`XWPE_START`), so a program
started with an emptied environment, or one that writes over its own, is beyond
reach, and so is one that hides its environment from every other program, as
`ssh-agent` does: it runs on until you end it (`ssh-agent -k`); on macOS and the
BSDs every detached program is, and runs on. An `ssh` connection that `git`
keeps open (`ControlPersist`) ends with the command that started it, as with the
sandbox on; one that ran before is not touched. If xwpe itself crashes or is killed, such
programs end too: they are asked first and killed a second later. A command
whose shell ends by itself and leaves a job in the background, detached or not,
leaves it running: the status row says
`the tool command left programs running; they end with the editor`, and
the job lives until you quit the editor, which asks it to end, kills one that
ignores that after two seconds, and kills it at once when the editor is ended
by a signal or a closed terminal. The assistant does not wait for such a job,
also when its output was sent nowhere else (`server &`): it is answered with
what was written until the shell ended and told that a program runs on. What the
job writes later is dropped; sent to a file it can be read. Esc and the time limit end the
command and everything it left in its group, as long as the command itself
runs. The post-edit hook and git are the editor's
own helpers: what they leave in the background is ended when they end
(`the edit hook left programs running: ended`). The
read-only tools (`list_dir`, `grep`, `glob`) run the
same way and share the limit; the post-edit hook shares the limit and runs
the same way: the editor takes keys while it runs, `Esc` ends it, and the
window it works on refuses your keys until its result is in.

A tool result is bounded, and the model is told how to ask for the rest.
`read_file` gives numbered lines, 200 unless the model names a range
(`read_file src/a.c:201-260`), and ends with `(file has 500 lines; read_file
src/a.c:201-400 for more)` when the window did not reach the end. A line
longer than the window carries is shown as several rows, each but the last
ending in `...(line cut)`, so a file that is one long line is read to its end.
`read_files a b c` reads several small files in one turn, each with an equal
share and its own note. `grep` gives its first 80 matching lines (binary files
skipped) and says when there were more; `grep_in <path> <pattern>` searches one
file or folder. A command's output over 6000 bytes reaches the model as its
head, a note and its last third, because the line a failing command ends with
says what failed; the whole output, up to 4 MiB, is kept in a private file
(0600, in a 0700 folder) under `<state>/ai-tool-results/`, and the note names
its number: `(7200 bytes omitted; read_result 3:120-319 for more)`.
`read_result <n>[:<from>-<to>]` reads only the results this run kept, by number,
never a path. The newest 200 are kept, Clear conversation removes them, and the
review never lists them. `read_file`, `read_files`, `read_result`, `grep`,
`grep_in` and `glob` sent with no argument answer `TOOL ERROR: <tool> needs an
argument` and run nothing. The chat's read-only investigation has the same
tools.

Every denial is visible: answering a request with `n` or `Esc` puts
`[agent] denied: <tool> <arg>` in the pane (and in the trace) for a command, a
web tool and a write alike; the model is told `(denied by user)` and the run
goes on. A write that cannot be made (its directory does not exist) is told the
same way: `[agent] write failed: <path>` in the pane, nothing created, the model
reads `(write failed)` and the run goes on.

A `write_file` body is the file, written verbatim: every line with its newline,
the last one included, so a file the agent writes ends with a newline as a saved
file does, and CRLF content lands as sent. `apply_patch` edits that text in
place and keeps the same ending. A reply with neither a `TOOL` line nor the
closing `DONE` is taken as the answer: shown whole, the run ends and the
follow-up prompt opens under it.

A turn that fails is reported as a failure, never as a finished task. A server
that answers an error shows `[agent] working: backend error: <message>` with the
server's own words; the run stops, no tool runs, the session is saved and the
review opens if files were written. A connection that dies (closed with no
bytes, an answer that is not HTTP, a reply cut before its end) shows
`[AI] transport error`: the run stops, nothing is applied, and neither
`[agent] done` nor the follow-up prompt appears. Chat, Edit and Complete report
the same failure under their own prefix.

## Configuration / environment

All of these mirror the Options > AI dialog and are handy for scripting or a
fixed setup:

| Variable | Meaning |
|----------|---------|
| `XWPE_AI_ENABLE=1` | turn the assistant on |
| `XWPE_AI_BACKEND` | `ollama` / `openai` / `claude` / `claudecli` / `mock` |
| `XWPE_AI_ENDPOINT` | backend URL (e.g. `http://localhost:11434`) |
| `XWPE_AI_MODEL` | model name/alias |
| `ANTHROPIC_API_KEY`, `OPENAI_API_KEY` | API key for the Claude and the OpenAI-compatible backend (which server gets it: Options > AI above) |
| `XWPE_AI_POLICY` | `ask` / `edits` / `auto` |
| `XWPE_AI_WEB` | `1` / `0`: web access for one session (`AIWeb`, asked once at first need, off by default). Governs the chat's and the agent's web tools, and what the browsing backends are launched with (see "Web access" above) |
| `XWPE_AI_TOOL_TIMEOUT` | seconds a tool command may run before it is ended (`AIToolTimeout`, default 600) |
| `XWPE_AI_CONTAIN` | `strict` / `standard` / `off` for one session (`AIContain`, default `standard`) |
| `XWPE_AI_CONTAIN_LOOKUPS` | `on` / `off` for one session: names looked up in commands on the open network (`AIContainLookups`, default `on`, your own file only) |
| `XWPE_AI_CONTAIN_ENV` | names of environment variables every assistant command keeps (`AIContainEnv`, comma separated) |
| `XWPE_AI_CONTAIN_PATH_ALLOW` | folders (colon separated) an engine's `PATH` may keep although they lie inside the workspace (`AIContainPathAllow`) |
| `XWPE_AI_HOST_ENV` | names the hosted command of your own keeps (`AIHostEnv`, comma separated) |
| `XWPE_AI_HOST_READ` | folders (colon separated) a hosted program, yours or a built-in engine, may read (`AIHostRead`) |
| `XWPE_AI_HOST_WRITE` | folders (colon separated) a hosted program, yours or a built-in engine, may read and change (`AIHostWrite`) |
| `XWPE_AI_EGRESS_HOSTS` | host names added to what the engines' proxy tunnels to (`AIEgressHosts`, comma or space separated; for the hosted command of your own it is the whole list) |
| `XWPE_AI_CONTAIN_FSIZE` | the file-size limit of an assistant command, in bytes (K, M or G allowed); default 8 GiB, 0 for none |
| `XWPE_AI_TIMEOUT` | whole seconds a request waits for the server's first byte: connect, TLS handshake and that byte (`AIAnswerTimeout`, default 600, at most 86400; a value that is not all digits, is 0, or is above that keeps the default). Once the answer streams, `XWPE_AI_STALL_LIMIT` is the only bound |
| `XWPE_AI_AGENT_MAX_STEPS` | tool calls an agent run may make before it stops (`AIAgentMaxSteps`, 1 to 1000, default 40; a plan run gets four more) |
| `XWPE_AI_STALL_NOTICE` | whole seconds of silence before a long wait is explained in a notice row (`AIStallNotice`; default: 15 before the first byte, 10 inside an answer; a value that is not all digits keeps the default). Only the notice depends on it; nothing ends |
| `XWPE_AI_STALL_POLICY` | what a notice nobody answers does (`AIStallPolicy`): `ask` (default, the user chooses with `Alt-A W` / `Alt-A L` / Esc), `wait`, `retry` (send the held turn again with less context, three times a run, then stop with `reason=stall`; never for a model that is loading) or `cancel`; anything else is `ask` |
| `XWPE_AI_TOOL_FORM` | how the agent asks for its calls (`AIToolForm`): `text` (default) uses the `TOOL` line, which every server reads; `native` sends the tools to a server of the OpenAI shape and reads its calls, falling back to the `TOOL` line when the server refuses or ignores them or its window is too small for them. Take `native` for a model that writes its calls in a form of its own. A llama-server needs `--jinja` to take tools |
| `XWPE_AI_STALL_LIMIT` | whole seconds a reply that has begun may go without a byte before the request ends, naming `AIStallLimit` (`AIStallLimit`, default 0 = never; HTTP backends only) |
| `XWPE_AI_PROJECT_INSTRUCTIONS` | where the project instructions file is folded in: `agent` (default), `all` or `off` (`AIProjectInstructions`) |
| `XWPE_AI_PROJECT_INSTRUCTIONS_MAX` | bytes of the project instructions file the prompt carries (`AIProjectInstructionsMax`; without it an eighth of the model's window, at least 4095; at most 65536) |
| `XWPE_AI_CONTEXT_TOKENS` | the window, in tokens, every request is sized for (`AIContextTokens`; digits or digits and `k`, `32k` = 32768; below 2048, or leaving no room beside `AIMaxOutputTokens` and 1024, it is ignored). Unset: the Modelfile's `num_ctx`, else 32768, never above what the model reports; a server that does not tell the model's window within a quarter of a second leaves the model on the default window for the whole session, so the window never changes between tasks. Ollama's own default of 4096 cuts a longer prompt silently, so xwpe sends this value with every request (and turns the server's cutting off); the header shows `ctx: 32k`; a model held partly on the CPU is named after its first reply |
| `XWPE_AI_MAX_OUTPUT_TOKENS` | most tokens one chat or agent reply may run to (`AIMaxOutputTokens`, default 4096); an Edit or a completion gets what the window leaves |
| `XWPE_AI_KEEP_ALIVE` | how long Ollama keeps the model loaded after the last request (`AIKeepAlive`, default `30m`; a duration like `5m` or `1h30m`, or seconds: `300`, `0` unloads, `-1` keeps; anything else means the default) |
| `XWPE_AI_TEMPERATURE` | sampling temperature 0 to 2 (`AITemperature`; `.5` and `+0.5` are sent as `0.5`); unset: 0.7 for the chat, 0.2 for agent turns, Edit and completion |
| `XWPE_AI_THINK` | whether an Ollama model that can think is asked to (`AIThink`: `auto` (default), `on` or `off`; auto thinks for a chat and a Multi-file edit, not for an agent turn, Edit or completion; a model that does not list the `thinking` capability is never sent the field) |
| `XWPE_AI_TRACE=path` | append a diagnostic trace (prompt built, tool run, one `agent turn=` line per agent turn with the tokens the server counted and why it stopped, one `agent end` line per run, ...); a trace past the session's `ulimit -f` loses the line, never the editor |

**An `xwperc` in the start folder.** The editor reads an `xwperc` it finds in
the folder it is started in, and a project you cloned, or the assistant, can
put one there. That file still sets the ordinary keys (tab width, colours,
compilers), but not the ones that start a program, decide what the assistant
reads, where its requests go, the dial or the web switch: `AIBackend`,
`AIEndpoint`, `AIProvider`, `AIProviderName`, `AICAFile`, `AISearchURL`,
`AIEditHook`, `AIHostCommand`, `AIHostAdapter`, `AIAgentEngine`, `AIReadRoots`,
`AIPolicy`, `AIWeb`, `AIContain`, `AIContainEnv`, `AIContainPathAllow`,
`AIContainRead`, `AIHostEnv`, `AIHostRead`, `AIHostWrite`, `AIEgressHosts`,
`DAPAdapter` and `InfoDir`. Those come
from your own `~/.config/xwpe/xwperc` and
the `XWPE_AI_*` variables, in every folder. When the folder's file names one,
the status line says so at start:
`./xwperc may not set (only your own config may): AIEditHook`. Saving the
options in such a folder (Options > AI Ok, `Alt-A y`, Save Options) writes
these keys to your own file and the rest to the folder's file, so your hook or
engine command never lands in a project you may share; they leave the folder's
file even when your own cannot be written, and the status line says so. Your
own file decides the switches that let the assistant act or read (the
assistant's bit in `Options2` and `AIProjectInstructions`); a folder can only
say no to them, for the time you are in it, and nothing of a folder is ever
written into your file or taken for your word. Ticking or clearing Enable in
Options > AI inside a folder writes your own file, whatever the folder's says. The
print command, compilers and debugger that file sets (and a `.prj`'s compiler
line and install lines, and a Scala project's `.bsp` build server) still run,
but the first time one differs from yours the editor shows it and asks Run it
/ Use mine / Cancel, remembering the answer in
`~/.local/state/xwpe/start-commands`; see "Commands a folder names are asked
about first" in the manual.

**Hosts an engine may reach.** `AIEgressHosts` in the `[Programming]` section
of your own `xwperc` (or `XWPE_AI_EGRESS_HOSTS` for one session) adds host names
to what the engines' proxy tunnels to: names separated by commas or spaces, for
example `AIEgressHosts : mcp-proxy.anthropic.com, api.example.com`. For the
Claude engines the names are added to the built-in list (`api.anthropic.com` and
`platform.claude.com`); `mcp-proxy.anthropic.com`, the connectors' host, is
refused until you list it. Your own hosted command has your terminal's network
until you write a list; it then reaches only the hosts in it (none, when no
word of the list is a host). Port 443 only and the refusal
of private addresses hold for your hosts too. An entry that would let through
more than one host is dropped, and the pane says which and why
(`AIEgressHosts: dropped *.example.com (wildcard), 10.0.0.5 (private address)`):
a wildcard, a port (`host:8443`), an address of your machine, your network or a
special range, anything that is not a host name. The field is **Only these
hosts (Alt-L)** in Options > AI > Advanced. A start folder's `xwperc` cannot set it.

**Post-edit hook.** `AIEditHook` in the `[Programming]` section of `xwperc`
(e.g. `clang-format -i`) runs on every file the assistant wrote, patched or
edited, with the path appended and quoted. After an agent write it runs on the
file on disk; after an accepted Edit, completion or multi-file change it runs
on a temporary copy beside the file, so nothing reaches the disk before you
save. Either way its rewrite joins the change's undo step: one `Ctrl-U` reverts
the change and the reformatting together. The hook runs while the editor goes
on taking keys: the window it works on refuses yours (the status row says the
assistant is working on it) until the rewrite is in, and `Esc`, closing the
window or the task's end stops the hook and leaves the text the assistant
wrote. A hook that exits non-zero is
reported in the pane with its exit status, and the buffer is left as the
assistant left it. The hook shares the tool time limit (`AIToolTimeout`): one
that hangs is ended after that many seconds and reported as failed. The hook
program must be on `PATH`, in the workspace, or in a folder added with
`AIContainRead`; status 127 in the Messages window means the sandbox did not
show it the program.

**Key file.** Every write of a key typed in Options > AI leaves the key file
readable by you alone (mode 0600), also when it already existed with a wider
mode.

**The current file.** A chat sends the current file with the question. A file
longer than the room the prompt has for it is cut at a whole line: the prompt
ends with `(current file cut at line N of M)` and the pane says
`[AI] <file>: N of M lines sent`.

**Build & fix without a build command.** With no makefile and no syntax check
for the file's type (C and C++ have one), Alt-A b says
`[fix-build] no build command for <file>: no makefile here, and only C and C++
have a syntax check` and runs nothing.

The file's name goes into the syntax-only command as one quoted word, so a
name with a space, a quote or a `;` in it is checked as that one file and
runs nothing else. A path too long to fit in the command is not cut to a
shorter name: the pane says `[fix-build] the file's path is too long to put in
a command; nothing ran`.

**Project instructions.** A `.xwpe-ai.md` (or, when it is absent, an
`AGENTS.md`, else `CLAUDE.md`, `QWEN.md` or `.cursorrules`) in the working directory is folded into the prompt under a
`PROJECT INSTRUCTIONS` heading, so a repository's standing rules are followed
without restating them. The editor's own file wins, so a repository whose
`AGENTS.md` serves other coding agents can still give this editor its own
instructions. A file that is a link is followed only when it leads to a regular
file inside the workspace; a link that leaves the workspace, a pipe or a device
is not read (a repository you cloned chose its name) and the pane names the
file and the reason, never in silence. The next file of the list is tried, and
without one the turn carries no instructions. Where the block goes is set by `AIProjectInstructions`
(`XWPE_AI_PROJECT_INSTRUCTIONS`): under `agent`, the default, the Agent, the
Multi-file edit and Build & fix carry it, and the chat carries it from the
turn in which it first uses a tool, for the rest of the session; a plain Ask
does not, because the file exists for work that acts on the repository and on
the current file it is context spent for nothing, a tenth of a local model's
window. `all` folds it into every chat turn as well; `off` never folds it.
A project folder's `xwperc` can only say `off` here, and can only clear the
assistant's switch in Options > AI: both come from your own file, so a project
you cloned never turns on what you turned off. A folder line that would is set
aside, and the status row at start names it once.
Edit and Complete never carry it: their prompts ask for file text only. The
pane says so: an agent run shows
`[agent] project instructions: .xwpe-ai.md (N bytes)` right after its task
line, and the chat shows the same line once per session, on the first turn
that carries the block. The prompt carries at most an eighth of the model's
window of the file (16384 bytes for 32768 tokens, never less than 4095; 65536
for Claude), or `AIProjectInstructionsMax` bytes when you set it (at most
65536); a longer one is cut and the line names the key:
`(N bytes, cut at M; AIProjectInstructionsMax raises it)`. The instructions
govern how the tools are used, never
which tools exist: the prompt states, right after the block, that the tool list
above stands, so a rule written for other coding agents ("do not open network
connections") does not make the model refuse the editor's own web search.

## Privacy and safety

- Off by default and absent from a non-`--enable-ai` build.
- **Local-first**: Ollama and localhost OpenAI-compatible servers keep your code
  on your machine; no key, no network beyond localhost.
- HTTPS backends **verify the server certificate** (chain + hostname); there is
  no insecure bypass. For an endpoint given as an address
  (`https://192.168.1.5`, `https://[fd00::5]`) the certificate must name that
  address, and the address is not sent as a server name (SNI).
- Every AI edit is preview-then-apply and undoable; agent writes/commands are
  gated by the permission dial, and unattended runs are checkpointed and
  reviewed at the end (`r` restores what the checkpoint holds a copy of).
- **Under *auto* a command the assistant runs is held in a sandbox where the
  system gives one (Linux with bubblewrap).** It sees the system, your
  workspace and what you granted, an empty home with no credentials, its own
  processes and no network (or the open network with your machine and your
  networks refused while the web switch is on), and its environment carries none of your
  provider keys, agent sockets or desktop variables. The pane header says
  `contained`. The `claude` backend and the built-in hosted engine run in a
  network of their own that reaches only their provider through the editor's
  proxy, in an empty home with their own folder (see Containment below), so they
  cannot use your ssh keys or logins. Without
  bubblewrap, a kernel with Landlock still holds a tool's command and the
  hook (files, network, sockets, signals; not the git of the checkpoint), and
  where neither can be had the commands have your files and your network and
  the header says `UNCONTAINED` in the error colour. Options > AI shows
  and sets the mode (Containment radio), and `Alt-A i` prints the report.
