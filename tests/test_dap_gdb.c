/* test_dap_gdb.c -- integration test for the DAP engine's STDIO transport
 * (we_dap.c, e_dap_open_stdio) against a REAL `gdb --interpreter=dap`, debugging
 * a rustc-built binary.  This is the Rust vertical slice: gdb is a first-class
 * Rust debugger (rust-gdb IS gdb) and ships a DAP interpreter over stdio.
 *
 * Sequence: compile (rustc -g) -> open stdio adapter -> line breakpoint -> run
 * to the breakpoint -> evaluate a variable -> continue and watch it change.
 *
 * SKIPs (exit 77) when `gdb` or `rustc` is missing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>

#include "../we_dap.h"
#include "test_watchdog.h"

#define MAIN_GUARD_S 300        /* the sum of the waits below (rustc, start, run, stop) with room; a hang is reported by name */

/* Line 4 is the loop body; `f` is in scope and grows 1,1,2,6,24,120. */
static const char *RUST_SRC =
 "fn main() {\n"
 "    let n = 5;\n"
 "    let mut f = 1;\n"
 "    for i in 1..=n { f *= i; }\n"     /* line 4: the breakpoint */
 "    println!(\"result: {}\", f);\n"
 "}\n";

struct rec {
 int  stops;
 int  last_line;
 int  ended;
 char last_out[64];
};

static void on_stopped(const char *file, int line, const char *reason, void *ud)
{
 struct rec *r = ud;
 (void)file; (void)reason;
 r->stops++;
 r->last_line = line;
}

static void on_output(const char *text, void *ud)
{
 struct rec *r = ud;
 if (text)
  snprintf(r->last_out, sizeof(r->last_out), "%s", text);
}

static void on_terminated(void *ud) { ((struct rec *)ud)->ended = 1; }

static int have_tools(void)
{
 return system("sh -c 'command -v gdb >/dev/null 2>&1 && "
               "command -v rustc >/dev/null 2>&1'") == 0;
}

static int fail(const char *msg) { printf("FAIL: %s\n", msg); return 1; }

/* ---- a breakpoint set while the program runs ---------------------------- */

#define START_LINE     2       /* the first stop                          */
#define LIVE_LINE      4       /* the loop body: set while the loop runs  */
#define LIVE_BUDGET_MS 30000   /* for the adapter to place it and stop    */
#define RUNNING_MS     1500    /* the program runs this long, unstopped   */

/* Loops for minutes unless stopped, so the breakpoint goes in mid-run. */
static const char *LOOP_SRC =
 "fn main() {\n"
 "    let mut n: u64 = 0;\n"
 "    loop {\n"
 "        n += 1;\n"
 "        std::thread::sleep(std::time::Duration::from_millis(5));\n"
 "        if n > 100000 { break; }\n"
 "    }\n"
 "    println!(\"{}\", n);\n"
 "}\n";

struct live {
 int stops;
 int line;
 int told;           /* on_breakpoints calls naming LIVE_LINE        */
 int first_verified; /* what the setBreakpoints answer itself said  */
 int verified;       /* the latest word: answer or breakpoint event */
};

static void live_stopped(const char *file, int line, const char *reason,
                         void *ud)
{
 struct live *l = ud;

 (void)file;
 (void)reason;
 l->stops++;
 l->line = line;
}

static void live_note(struct live *l, int verified)
{
 if (l->told == 0)
  l->first_verified = verified;
 l->told++;
 l->verified = verified;
}

static void live_breakpoints(const char *file, const int *line,
                             const int *verified, const char *const *message,
                             int n, void *ud)
{
 int i;

 (void)file;
 (void)message;
 for (i = 0; i < n; i++)
  if (line[i] == LIVE_LINE)
   live_note(ud, verified[i]);
}

/* The run is followed on the loop as the editor does, until it stops or
   ends or the budget passes: e_dap_wait_stop (we_dap_sync.c). */

/* @scenario SC-debug-08 */
static int live_breakpoint_row(const char *dir)
{
 static const int lines[] = { LIVE_LINE };
 char *argv[] = { "gdb", "--interpreter=dap", NULL };
 char src[300], bin[300], cmd[800];
 struct live l;
 e_dap_host host;
 e_dap_session *s;
 FILE *f;
 int rc = 0;

 snprintf(src, sizeof(src), "%s/loop.rs", dir);
 snprintf(bin, sizeof(bin), "%s/loop", dir);
 if (!(f = fopen(src, "w"))) return fail("write loop.rs");
 fputs(LOOP_SRC, f); fclose(f);
 snprintf(cmd, sizeof(cmd), "rustc -g -o %s %s 2>/dev/null", bin, src);
 if (system(cmd) != 0) { rc = fail("rustc -g build of loop.rs"); goto out; }

 memset(&l, 0, sizeof(l));
 memset(&host, 0, sizeof(host));
 host.on_stopped = live_stopped;
 host.on_breakpoints = live_breakpoints;
 host.ud = &l;
 s = e_dap_open_stdio(argv, bin, NULL, dir, &host);
 if (!s) { rc = fail("e_dap_open_stdio for the live row"); goto out; }
 e_dap_add_breakpoint(s, src, START_LINE);
 if (e_dap_run(s) != 0 || l.line != START_LINE)
 { rc = fail("the live row did not stop at its start line"); goto close; }
 if (e_dap_resume(s, "continue") != 0)
 { rc = fail("resume refused at a stop"); goto close; }
 if (e_dap_wait_stop(s,RUNNING_MS) != E_DAP_RUN_GOING || !e_dap_running(s))
 { rc = fail("the program was not running when the breakpoint was set");
   goto close; }
 if (e_dap_set_file_breakpoints_async(s, src, lines, 1) != 0)
 { rc = fail("setBreakpoints refused while running"); goto close; }
 if (e_dap_wait_stop(s,LIVE_BUDGET_MS) != E_DAP_RUN_STOPPED ||
     l.line != LIVE_LINE)
 { printf("  (stopped at %d)\n", l.line);
   rc = fail("the program did not stop on the breakpoint set while it ran");
   goto close; }
 if (!l.verified)
 { rc = fail("gdb never verified the breakpoint set while running");
   goto close; }
 printf("PASS: gdb-dap setBreakpoints while running: answered verified=%d, "
        "told %d time(s), stopped at line %d\n",
        l.first_verified, l.told, l.line);
close:
 e_dap_close(s);
out:
 unlink(src);
 unlink(bin);
 return rc;
}

/* ---- what the program prints before its first stop ---------------------- */

/* Line 3 is the breakpoint; line 2 prints while the program still runs. */
#define EARLY_LINE      3
#define EARLY_WORD      "early:"   /* the program's own first word          */
#define GDB_BANNER      "GNU gdb"  /* the adapter's own first line          */
#define GDB_PENDING     "pending"  /* its word for a mark it has not placed */
#define SEEN_TEXT_MAX   512        /* what the host was given, kept in order */

static const char *EARLY_SRC =
 "fn main() {\n"
 "    println!(\"early: before the stop\");\n"
 "    let n = 5;\n"                            /* line 3: the breakpoint */
 "    println!(\"late: {}\", n);\n"
 "}\n";

/* What the host was told, and when: the order of the program's own line
   and of the first stop is what these rows are about. */
struct out_seen {
 int  stops;
 int  line;
 int  ended;
 int  before_stop;      /* on_output calls while nothing had stopped yet */
 char text[SEEN_TEXT_MAX];
};

static void out_stopped(const char *file, int line, const char *reason,
                        void *ud)
{
 struct out_seen *o = ud;

 (void)file;
 (void)reason;
 o->stops++;
 o->line = line;
}

static void out_output(const char *text, void *ud)
{
 struct out_seen *o = ud;
 size_t have = strlen(o->text);

 if (!text)
  return;
 if (o->stops == 0)
  o->before_stop++;
 if (have < sizeof(o->text) - 1)
  snprintf(o->text + have, sizeof(o->text) - have, "%s", text);
}

static void out_ended(void *ud) { ((struct out_seen *)ud)->ended = 1; }

static void out_host(e_dap_host *host, struct out_seen *o)
{
 memset(o, 0, sizeof(*o));
 memset(host, 0, sizeof(*host));
 host->on_stopped = out_stopped;
 host->on_output = out_output;
 host->on_terminated = out_ended;
 host->ud = o;
}

/**
 * build_early - Write and compile the program the output rows debug.
 * @dir: the scratch dir; @src, @bin: its two paths, told back to the caller.
 * Return: 0 when the binary is there, -1 when it could not be built.
 */
static int build_early(const char *dir, char *src, char *bin)
{
 char cmd[800];
 FILE *f;

 snprintf(src, 300, "%s/early.rs", dir);
 snprintf(bin, 300, "%s/early", dir);
 if (!(f = fopen(src, "w")))
  return -1;
 fputs(EARLY_SRC, f);
 fclose(f);
 snprintf(cmd, sizeof(cmd), "rustc -g -o %s %s 2>/dev/null", bin, src);
 if (system(cmd) != 0)
  return -1;
 return 0;
}

/**
 * early_output_row - What a program prints before it stops reaches the host,
 * and reaches it before the stop is told.
 * @dir, @src, @bin: the scratch dir and the program's source and binary.
 *
 * gdb has no pty for the program: its words arrive as "output" events, and
 * the event that says the debuggee runs comes before the first of them, so
 * the user reads in Messages what the program printed on its way to the
 * breakpoint instead of losing it.
 * Return: 0 when the row passed.
 */
static int early_output_row(const char *dir, const char *src, const char *bin)
{
 char *argv[] = { "gdb", "--interpreter=dap", NULL };
 struct out_seen o;
 e_dap_host host;
 e_dap_session *s;
 int rc = 0;

 out_host(&host, &o);
 s = e_dap_open_stdio(argv, bin, NULL, dir, &host);
 if (!s)
  return fail("e_dap_open_stdio for the early-output row");
 e_dap_add_breakpoint(s, src, EARLY_LINE);
 if (e_dap_run(s) != 0)
 { rc = fail("the early-output row did not run"); goto close; }
 if (o.line != EARLY_LINE)
 { printf("  (stopped at %d)\n", o.line);
   rc = fail("the early-output row did not stop at its breakpoint");
   goto close; }
 if (o.before_stop == 0)
 { rc = fail("output printed before the first breakpoint never reached "
             "the host"); goto close; }
 if (!strstr(o.text, EARLY_WORD))
 { printf("  (the host was given: %s)\n", o.text);
   rc = fail("the host did not get the program's own early line");
   goto close; }
 printf("PASS: gdb-dap, output printed before the first breakpoint reaches "
        "the host: %d call(s) before the stop\n", o.before_stop);
close:
 e_dap_close(s);
 return rc;
}

/**
 * banner_row - The adapter's own start-up words are not program output.
 * @dir, @src, @bin: the scratch dir and the program's source and binary.
 *
 * gdb tags its banner and its word for a mark it has not placed yet as
 * category "stdout", the program's own category, and sends both before it
 * says the debuggee runs; neither belongs in Messages.
 * Return: 0 when the row passed.
 */
static int banner_row(const char *dir, const char *src, const char *bin)
{
 char *argv[] = { "gdb", "--interpreter=dap", NULL };
 struct out_seen o;
 e_dap_host host;
 e_dap_session *s;
 int rc = 0;

 out_host(&host, &o);
 s = e_dap_open_stdio(argv, bin, NULL, dir, &host);
 if (!s)
  return fail("e_dap_open_stdio for the banner row");
 e_dap_add_breakpoint(s, src, EARLY_LINE);
 if (e_dap_run(s) != 0)
 { rc = fail("the banner row did not run"); goto close; }
 if (strstr(o.text, GDB_BANNER) || strstr(o.text, GDB_PENDING))
 { printf("  (the host was given: %s)\n", o.text);
   rc = fail("the adapter's start-up words, its banner or its pending mark, "
             "reached the host as program output"); goto close; }
 printf("PASS: gdb-dap, the adapter's start banner is not program output\n");
close:
 e_dap_close(s);
 return rc;
}

/**
 * ended_output_row - A program that ends without ever stopping keeps its
 * output.
 * @dir, @bin: the scratch dir and the program's binary.
 *
 * With no breakpoint there is no stop to open the output on, and the
 * program's whole output would be lost; the user reads it in Messages like
 * any other program's.
 * Return: 0 when the row passed.
 */
static int ended_output_row(const char *dir, const char *bin)
{
 char *argv[] = { "gdb", "--interpreter=dap", NULL };
 struct out_seen o;
 e_dap_host host;
 e_dap_session *s;
 int rc = 0;

 out_host(&host, &o);
 s = e_dap_open_stdio(argv, bin, NULL, dir, &host);
 if (!s)
  return fail("e_dap_open_stdio for the ended row");
 /* As the editor names gdb: the engine then asks for what gdb still holds
    before it lets gdb leave. */
 e_dap_set_exit_query(s, "p $_exitsignal");
 if (e_dap_run(s) != 0)
 { rc = fail("the ended row did not run to the program's end"); goto close; }
 if (!o.ended)
 { rc = fail("the adapter never said the program ended"); goto close; }
 if (o.stops != 0)
 { rc = fail("a program with no breakpoint stopped anyway"); goto close; }
 if (!strstr(o.text, EARLY_WORD))
 { printf("  (the host was given: %s)\n", o.text);
   rc = fail("a program that ended without a stop lost its output");
   goto close; }
 printf("PASS: gdb-dap, a program that ends without a stop keeps its "
        "output\n");
close:
 e_dap_close(s);
 return rc;
}

/**
 * output_rows - The rows about what a program prints under gdb's DAP.
 * @dir: the scratch dir they build their program in.
 * Return: 0 when all three passed.
 */
static int output_rows(const char *dir)
{
 char src[300], bin[300];
 int rc = 0;

 if (build_early(dir, src, bin) != 0)
  rc = fail("rustc -g build of early.rs");
 if (rc == 0)
  rc = early_output_row(dir, src, bin);
 if (rc == 0)
  rc = banner_row(dir, src, bin);
 if (rc == 0)
  rc = ended_output_row(dir, bin);
 unlink(src);
 unlink(bin);
 return rc;
}

int main(void)
{
 char dir[] = "/tmp/xwpe-dapgdb-XXXXXX";
 char rs[300], bin[300], cmd[800], path[400];
 FILE *f;
 struct rec rec;
 e_dap_host host;
 e_dap_session *s;
 char *argv[] = { "gdb", "--interpreter=dap", NULL };
 char *val;
 int rc = 0;

 if (!have_tools())
 {
  printf("SKIP: gdb and rustc are required for the DAP stdio (Rust) test\n");
  return 77;
 }
 test_watchdog_arm("test_dap_gdb (the adapter session)", MAIN_GUARD_S);
 if (!mkdtemp(dir))
  return fail("mkdtemp");

 snprintf(rs, sizeof(rs), "%s/main.rs", dir);
 snprintf(bin, sizeof(bin), "%s/main", dir);
 if (!(f = fopen(rs, "w"))) return fail("write main.rs");
 fputs(RUST_SRC, f); fclose(f);
 snprintf(cmd, sizeof(cmd), "rustc -g -o %s %s 2>/dev/null", bin, rs);
 if (system(cmd) != 0) { rc = fail("rustc -g build"); goto out; }

 memset(&rec, 0, sizeof(rec));
 memset(&host, 0, sizeof(host));
 host.on_stopped = on_stopped;
 host.on_output = on_output;
 host.on_terminated = on_terminated;
 host.ud = &rec;

 /* entry_func NULL: a function breakpoint on "main" stops at the C runtime stub
    (no source) for Rust; rely on the line breakpoint instead. */
 s = e_dap_open_stdio(argv, bin, NULL, dir, &host);
 if (!s) { rc = fail("e_dap_open_stdio (gdb --interpreter=dap handshake)"); goto out; }

 snprintf(path, sizeof(path), "%s/main.rs", dir);
 e_dap_add_breakpoint(s, path, 4);

 if (e_dap_run(s) != 0) { rc = fail("e_dap_run"); goto close; }
 if (rec.last_line != 4)
 { printf("  (stopped at line %d)\n", rec.last_line);
   rc = fail("did not stop at the line-4 breakpoint"); goto close; }

 val = e_dap_evaluate(s, "f");
 if (!val || strcmp(val, "1") != 0)
 { printf("  (f = %s)\n", val ? val : "(null)");
   rc = fail("evaluate(f) at first stop should be 1"); free(val); goto close; }
 free(val);

 /* continue around the loop until f exceeds 1 (gdb evaluates f BEFORE the
    iteration's multiply, so it lags by one: 1,1,2,6,...). */
 {
  int i, grew = 0;
  for (i = 0; i < 6 && !e_dap_ended(s); i++)
  {
   e_dap_step(s, "continue");
   val = e_dap_evaluate(s, "f");
   if (val && atoi(val) > 1) grew = 1;
   free(val);
   if (grew) break;
  }
  if (!grew) { rc = fail("watch on f never grew past 1 while continuing"); goto close; }
 }

 printf("PASS: DAP stdio engine vs real gdb (Rust: run -> line 4 -> watch f grows)\n");

close:
 e_dap_close(s);
 if (rc == 0)
  rc = live_breakpoint_row(dir);
 if (rc == 0)
  rc = output_rows(dir);
out:
 unlink(rs);
 unlink(bin);
 rmdir(dir);
 return rc;
}
