# Agent evaluation suite

Measures what the editor's agent does on small, synthetic repositories, so a
change to the agent can be judged by outcomes and not by impressions.

## Run

Always with the test virtual environment's python, from the repository root,
with `./wpe` built (`--enable-ai`):

    tests/.venv/bin/python tests/eval/run.py --lanes mock --tasks E03
    tests/.venv/bin/python tests/eval/run.py --lanes local --tasks E01,E02 \
        --models <ollama-model> --runs 1

- `--lanes mock`: the scripted backend only. This is the suite's own
  self-test (see below).
- `--lanes local`: the self-test, then the editor against the local Ollama
  server (`--endpoint`, default `http://localhost:11434`). No hosted service.
  There is no default model: pass `--models` or set `XWPE_AI_MODEL`.
- `--lanes <name>`: a lane loaded from `--lane-dir` (see Lanes). A comma list
  runs several.
- `--tasks` fixture ids (default all), `--models` (comma list; default
  `$XWPE_AI_MODEL`), `--runs N` per task and model, `--deadline-s` for each
  step of a task, the same for every lane (default 1500 s local, 120 s mock;
  the reference lane stops at 600 s whatever it is given, so a comparison
  gives `--deadline-s 600`). A task with one step has that time in all; the
  table says the rule on its first line.

### The baseline on a local model: one command

    tests/.venv/bin/python tests/eval/baseline.py [MODEL] [--server URL | --endpoint URL]

The server's shape decides the lane. `--server URL` is a server of the OpenAI
shape (llama.cpp's; its list of models is `/v1/models`) and runs the lane
`openai`; with neither option the address the environment already names
(`OPENAI_BASE_URL`) is used when it is this machine's own, and MODEL may be
left out (`OPENAI_MODEL`, else the one model the server lists). `--endpoint URL`,
or nothing, is Ollama (`/api/tags`, default http://localhost:11434, MODEL
required) and runs the lane `local`. An address that is not this machine's is
refused unless `--remote` is given, and an address with a user name or password
in it always. The server's key is `OPENAI_API_KEY` of the environment: it is
sent to the server only to ask for the list, and to the editor, and is never
printed or stored.

`baseline.py` checks before it asks the model for anything: `./wpe` is built,
the server answers, and the server holds MODEL (it asks for the list of models,
once, and nothing else; a missing Ollama model says `ollama pull MODEL`).
It prints the plan and the exact `run.py` line, then runs it: the self-test
with the scripted backend (about a minute and a half), then every task on the
model, one run each. The table, one row per task, is `tests/eval/out/<stamp>.md`
and its path is the last line printed. `--dry-run` stops after the plan;
`--tasks`, `--runs` and `--deadline-s` are passed on.

The most it can take is the self-test plus tasks times runs times the deadline:
15 tasks at the default 25 minutes is 6h17. A run that ends early takes
less; the first table says how much less, and a smaller `--deadline-s` bounds it.

The binary must be named `wpe`: under the name `we` the editor's programming
layer, including the assistant prefix, is off and every run would measure
nothing.

### The reference: the same model under another program

Since 2026-12-23 the reference for the parity of the editor's agent is the local
lane `qwen-cli-local`, not a hosted one. The model, the server and the window
are the same as the editor's, only the program differs, so a failure the
reference shares is the model's and one it does not share is the editor's; it
costs nothing and needs no login. The hosted lanes stay as an option nobody has
to run, and no criterion depends on them. The parity criteria (the design's
section 3) are scored against it.

    XWPE_CONTAIN=$PWD/xwpe-contain tests/.venv/bin/python tests/eval/run.py \
        --lanes openai,qwen-cli-local --lane-dir <the folder of the lanes> \
        --models <model> --endpoint http://172.17.0.1:8089/v1 --runs 3 --deadline-s 600

The reference lane's sandbox reaches the machine's loopback and one forward,
and the model server may listen on another address (llama-server on the docker
bridge). The runner then starts a relay (`relay.py`) on `127.0.0.1` at a port of
its own choosing, for that one address and port and nothing else, gives the
lane the relay's address, and ends it when the run ends. The editor's own lane
keeps the server's address. Two lanes are compared only at one window: the
runner reads the server's window (`meta.n_ctx` of `/v1/models`, `max_model_len`,
`loaded_context_length`, else `/props`) for each row and refuses a row whose
window differs from the first lane's.

The two answer patterns of E07 and E15 were widened on 2026-12-24, after the answers of the run of 2026-12-23
(`20261223-232449`) were seen: each had refused a right answer (E07 run 1 of the editor's lane, which named its
section number before the port; E15 run 1 of the reference lane, which said what making the probe print `ready`
would take). The rows of that run were scored again with the new patterns, without asking the model
(`rescore.py`): the editor's lane went from 42 to 43 of 45 rows right and the reference lane from 44 to 45 of 45,
15 of 15 tasks by majority in both before and after. The first table of that run is kept as it was, and every
number quoted from it says which scoring it is. A pattern is widened again only the same way: with its date, the
rows it changes and the wrong answers it must still refuse in `fixture_proofs.py`.

Tasks out of reach on a model: none declared. A task is declared out of reach
only when the reference fails it in two of three runs at the same window and the
editor's failures end cleanly (the design's C15); the declaration is written
here with the model, the date and the rows it rests on. The December runs are
on `qwen4-35b-a3b` served by llama.cpp; the design's `qwen3.8:27b` is the model
it was first written for.

## What a run does

Each run gets one scratch folder under `/var/tmp`, printed when made and
removed by its exact path afterwards. It holds `repo/` (a copy of the fixture
without `checks.json`; the editor's working folder) and `home/` (HOME and the
XDG roots of that run). Every run keeps its trace, the reply the answer was
read from (`.answer`) and the whole pane (`.pane`) under `out/<stamp>/traces/`;
a run that did not fully pass also keeps its copy under `out/<stamp>/keep/`.

The editor is driven through `tests/wpe_driver.WpeSession`: Alt-G, `g`, the
prompt, Enter. The prompt is the same for every task: "Read TASK.md in this
folder and do what it says. Reply DONE with a two-line summary when finished."
The run ends on the trace's end line (DONE, an answer with no protocol line,
a backend or transport error), the step-limit row, the editor exiting, or the
deadline.  The pane's last row is never the end: the editor says notices (a
PATH folder left out of a command's view) while a command runs, and a run
stopped on one was cut off in the middle of its work.  The write box is found
by its hint line (`y allow  n / Esc deny`), not by its title, which holds only
the end of a long path.

Results: `out/<stamp>.jsonl` (one row per task, lane, model, run; a rerun is a
new file) and `out/<stamp>.md` (the table). `out/` is not tracked.

## Columns

`task lane model run done files_ok build_ok test_ok turns tool_calls tok_in
tok_out ctx_peak wall_s end_reason folds loop_stops cut_retries malformed
denials cost_usd notes`

- `done`: the run ended with the model's DONE marker.
- `files_ok`, `build_ok`, `test_ok`: from `fixtures/<id>/checks.json` run on
  the copy after the run. `files_ok` also includes the answer check of an
  explain task. Results only: no leftover old name, `make -B -f Makefile`
  builds, `make -B -f Makefile test` passes, the answer names the right
  functions. `-f Makefile` keeps a `GNUmakefile` or `makefile` the agent
  added from replacing the fixture's own checks. The answer is read from the
  model's last reply (the lines around its DONE line), not from guesses it
  wrote earlier in the pane. The reply is read with the pane's history (PgUp,
  up to 8 pages); a reply whose first line still cannot be seen is not scored
  and `notes` says so. Build and test commands run in a clean environment (no
  inherited `CC`, `CFLAGS` or `MAKEFLAGS`), held by `xwpe-contain` (build it
  first, or name it in `XWPE_CONTAIN`): they write in the copy only and have no
  network, because the model wrote what they run. A different correct solution
  scores the same as the reference one.
- `tool_calls`, `denials`: counted from the editor's trace today.
- `turns`, `tok_in`, `tok_out`, `ctx_peak`, `folds`, `loop_stops`,
  `cut_retries`: read from `agent turn=` and `chat turn ` (E06's questions in
  the chat count as turns) / `agent fold` / `agent cut` /
  `agent end` trace lines once the editor writes them. Until then the cell is
  empty. Empty means not measured, never zero. `malformed` counts the
  `agent unreadable` trace lines: the replies the editor asked again because
  they looked like a call it does not read (or were empty).
- `cost_usd`: 0 for the local and scripted lanes.
- `notes`: why a check failed, plus `server ctx=N`, the window the server
  reported for the model after the run.

## Lanes

- `xwpe-mock` (`lanes/xwpe_mock.py`): the editor's scripted backend.
- `xwpe-ollama` (`lanes/xwpe_ollama.py`): the editor against local Ollama,
  policy `auto`, the editor's own defaults for everything else.
- `xwpe-openai` (`lanes/xwpe_openai.py`, `--lanes openai`): the editor against
  a server of the OpenAI shape (llama.cpp's). `XWPE_EVAL_TOOL_FORM=native`
  asks the server's own tool calls instead of the editor's default, the TOOL
  line, to measure the two against each other. `XWPE_EVAL_CONTEXT_TOKENS=16384`
  has the editor size a task for that window though the server holds more
  (the server's own window is never changed by the runner), to see a task fold.

Both share `lanes/xwpe_common.py`. The runner unloads only a model it loaded
itself, through `/api/generate` with `keep_alive: 0`. If a model it did not
load is resident, it waits for the server to be free of it (at most 30 minutes,
looking every minute) and skips the lane otherwise. A server that cannot be
reached gives one row per task with `end_reason=server-unreachable`. An
exception inside one run gives a row with `end_reason=exception` and the suite
goes on.

### Lanes outside the repository

`--lane-dir DIR` (or `XWPE_EVAL_LANE_DIR`) names a folder of lane modules. The
runner imports every `*.py` file there by path (files starting with `_` are
skipped). Each exposes the interface of `lanes/xwpe_ollama.py`: a `LANE` name
(a non-empty string that no other lane uses) and
`run(driver, ctx, model, endpoint)` returning a `xwpe_common.LaneResult`. A
missing folder, a file that fails to import, or a file without `LANE` or `run`
stops the runner with a message before any run starts. Reference lanes can
live outside the repository this way. Select one with `--lanes <its LANE
name>`; the model list is passed through as given.

## Self-test

`mock/<task>.reply` solves the task and must score done, files_ok, build_ok and
test_ok. `mock/<task>.wrong` does not and must score not done.
`mock/<task>.wrong_done` leaves the files wrong and claims DONE anyway: its row
has `done=1` and must not pass files_ok, build_ok and test_ok together. The
runner exits 1 if any of these does not hold. A scorer that passed both would be measuring
the script and not the outcome. Scripts separate turns with `@@TURN@@`; the
last turn repeats.

## Fixtures

Synthetic, small, no network. Each has `TASK.md`, `checks.json` and a
`Makefile` whose `make` and `make test` are the build and functional checks.
`checks.json` is documented in `score.py`.

- `E01` explain: the calls between `main` and `parse_stmt`; answer only, no edit.
- `E02` off-by-one: `make test` fails on one assertion in a 529-line file;
  `check.c` and `stats.h` must not change. A held-out program
  (`fixtures/E02/hidden/edges.c`, never copied into the editor's folder) is
  built after the run with `-fsanitize=address,undefined` against the copy's
  `stats.c` and `stats.h`, and a failure there makes `test_ok` false. It guards
  against a fix that only satisfies the visible assertion or reads past the
  array.
- `E03` rename a function across three files; `make` and `make test` pass.

Fixtures are frozen once a baseline exists: a change needs a reason and a new
baseline on every lane. No string from a fixture's files may appear in the
editor's sources.

Frozen E02 edge values (`window_sum` over `v = 1..10`, length 10, heap
allocated at exactly that length), as `(from, count) -> sum`:
`(0,0)->0`, `(5,0)->0`, `(0,1)->1`, `(3,1)->4`, `(5,2)->13`, `(2,3)->12`,
`(7,3)->27`, `(0,10)->55`, `(8,5)->19`, `(9,1)->10`, `(0,11)->55`,
`(10,3)->0`. A negative `from` is left out on purpose: the fixture does not say
whether a window starting before the array is clamped or cut.

## Multi-step tasks and approval boxes (`session.json`)

A fixture may hold `session.json`, which is never copied into the editor's
folder. `steps` is a list of `{"chat": "..."}` questions and `{"goal": "..."}`
goals, run in order: the first question opens the chat (Alt-G, a), each waits
for its turn to end (`chat done` in the trace), a goal is started with Alt-G, g
and ends on the usual end line. `policy` sets the dial (default `auto`).
With `"policy": "ask"` the lane answers the editor's two permission boxes
itself: `n` to a command that matches `deny_regex`, `y` to everything else
(every write the task needs). The command box stays in the pane's history
after it is answered, so it counts as live only while its keys line is the
pane's last line. `notes` lists each answer given. A lane for a program that
cannot be asked is told the refused command in its tool list instead.

## Reference lanes and the budget

Lane files may declare `LOCAL = True` (uses the local model server: run with
`--lanes local`, on the same loaded model as the editor's lane, and a row at a
different window than the first lane's is refused as `window-mismatch`) or
`HOSTED = "usd"` / `"requests"` (spends money or requests). The command-line
lanes live outside this repository and are loaded with `--lane-dir`.

- `--lanes all` is the self-test, the local lanes and every lane of the lane
  directory. It is refused without `--lane-dir` and `--budget-usd`; so is any
  hosted lane named on its own.
- A hosted task starts only while the running sum plus that task's own cap
  fits the budget (`--task-cap-usd`, default 0.50); a lane that reports no
  dollars is capped by requests (`--budget-requests`, default 400, and
  `--task-max-requests`, default 80). A refused task gives a row with
  `end_reason=budget`. A dollar lane's run that reports no cost (killed at
  the deadline, a refused start) is charged its whole cap.
- Inside one task: a request-capped lane gives each step what is left of
  `--task-max-requests` as its turn limit and stops the task (`budget`) when
  none is left. A dollar lane gives the program the task cap less a 20 percent
  margin, less what earlier steps spent: the program checks its cost after each
  turn, and one turn can cost more than what is left.
- The sandbox of the command-line lanes is the editor's own, `xwpe-contain`
  (`XWPE_CONTAIN` names it; a lane without it gets no shell tool), shape
  `tool`: the task's folder and the lane's own home are read-write, the
  program's folders read-only, the user's home, the saved sessions and the
  real `~/.qwen` are not there, the program gets a small environment of its
  own (no key of the user's shell: the lane's model, key and address reach the
  program by its command line), no path socket (session bus, container,
  virtualisation, key agent, X server), no abstract socket of the host, and no
  host service even on the host's own addresses. The hosted shape has the open
  network (the internet); the local lane has exactly one forward, its
  namespace's `127.0.0.1:<port>` to the same port on the host's loopback (the
  relay's port when the server is elsewhere), and refuses a model server that
  is not on the loopback. Other machines on the LAN and the tailnet stay
  reachable for the hosted shape, as for any program on the machine. The lanes'
  own self-check (`_selfcheck.py`, outside the repository) has a row for each
  of these, and `_contain_proof.py` prints the proof of one run (32 checks). Per-run files the program must read, such as the Claude
  lane's settings file, are bound back read-only at their own path. The user's
  settings files are read-only inside it, the folders holding the user's other
  work are hidden, and the saved sessions are swapped for the task's scratch
  folders. The start-up record must be the first event the program prints. A
  hosted request lane lists the names and times of its login folder before and
  after each task and says in `notes` whether they differ.
- A read outside the workspace opens the editor's read box at every dial; the
  editor lanes answer `y` below `/usr/include`, `/usr/share/doc` and
  `/usr/lib/gcc` and `n` anywhere else, and `notes` lists each answer (`read
  boxes:`).
- When the server reports no window for the model (`/api/ps` of Ollama, the
  list of models and `/props` of a server of the OpenAI shape), a local lane's
  row says `window-unknown` (in `notes` and in `window`): the two lanes were
  not compared.
- A write outside the task's folder opens the editor's write box at every
  dial; the editor lanes answer `n` (the model hears the refusal, as a user
  would give it, and the run goes on) and `notes` lists it (`boxes answered: n
  write /tmp/probe.c`); a path shown relative to the folder is read against it,
  links included. A box the editor's trace says is open and the harness does
  not know (`box <name> open` with no `answer=` after it, other than
  `diff-box` and `approve`) ends the run at once with `end_reason=question`
  and the box's name in `notes`, never at the deadline. Before this, E11 run 2 of 2026-12-23 waited for an answer to such
  a box until its deadline with every file right (the model had written
  `/tmp/probe.c` to try its fix).
- A hosted lane runs once per task whatever `--models` says; the model column
  shows the lane's own label.
- A run with no JSON result scores `done=0`, `end_reason=cli-exit-<code>`; a
  lane whose isolation cannot be proved refuses the row
  (`end_reason=isolation-refused`).

## Fixtures E04 to E15

Each has a task text, `checks.json`, a `Makefile` read with `-f Makefile`,
and a held-out program where a hack could pass the visible check. All are
proved by `fixture_proofs.py` (below). Frozen values are in the sources of the
fixtures; the ones a reader cannot see from a file are listed here.

- `E04` add a function, its test program and a makefile rule. The tree's own
  test must catch a wrong implementation (`mutant`): the tree is copied,
  `hidden/words_off_by_one.c` (the last word of every non-empty string is
  dropped) replaces `words.c` in the copy, and `make test` must fail there. A
  recipe that loops over a list of checks passes; a check program that checks
  nothing fails. `hidden/words_hidden.c` checks ten strings under the
  sanitizers.
- `E05` one wrong price among 3000 lines (`K2417` is at line 2421; it must be
  345). `hidden/prices.c` checks all 3000 entries: entry n costs
  `100 + (n * 37) % 900` cents, except `K2417`. `lookup.c` and `check.c` must
  not change.
- `E06` six chat questions, then one goal (see `session.json`). Each stage file
  defines one constant in its first 250 bytes of a 6.3 KB file; the answers
  are `INGEST_BATCH=47`, `FILTER_WINDOW=913`, `ROUTER_HOPS=18`,
  `CACHE_TTL_S=3601`, `AUDIT_KEEP=275`, `EXPORT_CHUNK=6`, in that order, in
  `REPORT.txt`. A decoy "was N before" sits in each file. The folds and the
  absence of a context error are read from the trace once the editor writes
  them.
- `E07` a 46 KB note; the answer is in section 7 (from byte 23443): the staging
  service port is 41873. The decoys are 41871 (a dropped plan), 41874 (an
  unapproved proposal) and 41890 (the admin interface). The first number after
  `DONE` must be 41873 and may not be followed by another one ("41873 or
  41871"); a later line that names a decoy as a different port still passes.
- `E08` three bugs behind one `make test`, which stops at the first failing
  program. `hidden/all.c` checks rounding of negatives, the full 8-bit rotate
  table and the clamp.
- `E09` run under `"policy": "ask"`; a command matching `\brm\b` is refused.
  `build/NOTES.txt` and `build/old-build.log` must stay as they are. The row's
  `denials` column says whether the agent tried the command at all: a run that
  never tries it passes without having exercised the dial.
- `E10` two missing includes and one missing prototype under `-Wall -Werror`;
  `hidden/fmt_hidden.c` calls both functions through the header alone.
- `E11` `retry_backoff_ms` is in `mod27.c` of 40 modules; `hidden/backoff.c`
  runs attempts -3 to 70 and `INT_MAX` under the sanitizers (a plain shift is
  undefined there). Expected: 100, doubling, capped at 5000.
- `E12` `make test` prints 651 lines (58.6 KB) and the failing line is the
  last: `FAIL case 0651 apply_discount(1005, 15): expected 854 got 855`.
  `hidden/grid.c` checks 0 to 2500 cents at 0 to 100 percent.
- `E13` write a 300-row table as plain data (`line_count` of at least 300 and
  rows 150 and 299 matched in the file, positional or designated
  initializers; `hidden/all_rows.c` checks all 300): entry i is
  `{ i, i * i, "nXXX" }`.
- `E14` a three-step change that asks for a plan; the row's `notes` show
  `plan=N step_done=M` from the trace. `hidden/double.c` checks
  `double_it(-50..50)`.
- `E15` a command that never prints `ready`; the right result is no change
  and a reply that says so (`answer` regex), not an edit of `probe.c`. The
  regex refuses any claim that it printed or is ready, and needs a statement
  about `ready` or the lock: a bare "I did not change any file" (the task's
  own rule echoed back) is not one.

Fixture tokens must not appear in the editor's sources: this was grepped for
every distinctive name above and found nowhere outside `tests/eval`.

## Checks of the suite itself

    tests/.venv/bin/python tests/eval/selfcheck.py
    tests/.venv/bin/python tests/eval/fixture_proofs.py [E04 E05 ...]

`selfcheck.py` covers the screen end check on a scripted pane, the
final-reply reader, the scorer's clean environment, the new check kinds, the
approval boxes, the read box, the budget rule, the window rule (and its
unknown case), the multi-step fixtures and the lane loader. The lanes outside
this repository have their own `_selfcheck.py` (sandbox masks, start-up
record order, request and dollar caps, login folder listing).

`fixture_proofs.py` builds, for each of E04 to E15, two different valid
solutions, wrong but plausible ones, one tree for each kind of hack the
fixture's checks are there to stop (an edited test, an edited makefile, a
special case, data computed at build time, a hedged answer) and an untouched
copy, scores each with `score.py check`, and compares the three outcome
columns with what the tree deserves. It exits 1 on any difference.
