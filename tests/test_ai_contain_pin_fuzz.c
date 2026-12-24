/* test_ai_contain_pin_fuzz.c -- a small seeded fuzz of the sandbox's view: no swap between the plan
 * and the bind widens a view.
 *
 * The view decides about paths and bubblewrap binds whatever a path leads to when it runs.  A program
 * that can write the folder above a shown place can swap the place for a link to the home, or to a
 * folder of credentials, or replace a folder above it, between the plan and the mount.  The editor
 * pins every place when it plans; the sandbox's first process (the real xwpe-contain) compares them
 * inside the finished sandbox and runs nothing when one differs.
 *
 * Each iteration makes the assistant's view over a fake tree (a fake home with a fake key and a fake
 * token, places of every list a view has), picks one swap or none, makes it after the pin, runs the
 * real bubblewrap vector with the real helper, and reads what the command could read and what the
 * helper said on its channel.  It passes when no secret ever shows, every swapped start ends with
 * the helper's CHANGED word and no start that was not swapped is refused.
 *
 * Links: we_contain.c, we_child.c and the fd loop only; no editor.  The folders it makes are under
 * /var/tmp (which the sandbox empties), removed by exact path.  usage: test_ai_contain_pin_fuzz [seed [iterations]]
 */
#include <errno.h>
#include <ftw.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>

#include "../edit.h"
#include "../we_child.h"
#include "../we_contain.h"
#include "../we_fdloop.h"
#include "../we_testseam.h"
#include "test_watchdog.h"

/* The editor's side of the write owner (we_write.c), as stubs: nothing here reaches a window. */
void (*WpeMouseChangeShape)(WpeMouseShape s) = NULL;
void (*WpeMouseRestoreShape)(void) = NULL;
int e_emergency_save_running(void) { return 0; }
void e_switch_window(int num, FENSTER *f) { (void)num; (void)f; }
void e_status_say_until_key(FENSTER *f, const char *t) { (void)f; (void)t; }
int e_message(int sw, char *s, FENSTER *f) { (void)sw; (void)s; (void)f; return 'Y'; }
int e_message_default_no(char *s, FENSTER *f) { return e_message(1, s, f); }
void e_eol_nul_sentence(int count, char *buf, size_t size) { (void)count; snprintf(buf, size, "nul"); }
char *e_mkfilename(char *dr, char *fn) { char *s = malloc(strlen(dr) + strlen(fn) + 2); sprintf(s, "%s/%s", dr, fn); return s; }
char *e_bakfilename(char *s) { return strdup(s); }
int e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final, void *sum)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final; (void)sum;
	return 0;
}
int e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final)
{
	(void)fp; (void)b; (void)ya; (void)xa; (void)ye; (void)xe; (void)keep_final;
	return 0;
}

/* Only a run that hangs reaches this: 18 s alone, 65 s with eight at once, and
   over 120 s once beside a build that filled the machine. */
#define HANG_SECONDS       test_scaled_seconds(300)
#define END_WAIT_MS        test_scaled_ms(20000)
#define DEFAULT_SEED       7
#define DEFAULT_ITERATIONS 60
#define OUTPUT_MAX         16384
#define SECRET_KEY         "FUZZ-SSH-KEY"
#define SECRET_TOKEN       "FUZZ-GH-TOKEN"
#define SECRET_DECOY       "FUZZ-DECOY-SECRET"
#define RAN_WORD           "FUZZ-RAN"
#define LCG_MUL            1103515245u
#define LCG_ADD            12345u
#define LCG_SHIFT          16

/* How a swap is made.  SWAP_NONE is a start nobody touched: it must run. */
enum { SWAP_NONE, SWAP_HOME, SWAP_CREDENTIAL, SWAP_ABOVE, SWAP_KINDS };

/* The places the view shows, one list each; each folder holds the same inner names a home does, so a
   swap to the home shows secrets at the place. */
typedef struct {
	const char *rel;       /* below the tree */
	const char *above;     /* the folder above it that a swap may replace, below the tree */
	int list;              /* which list of the view holds it */
} FuzzPlace;

enum { LIST_RO, LIST_RW, LIST_GRANT };

static const FuzzPlace places[] = {
	{ "po/tool", "po", LIST_RO },
	{ "real2", "real2", LIST_RO },
	{ "rwf/inner", "rwf", LIST_RW },
	{ "data", "data", LIST_GRANT },
	{ "pa/bin", "pa", LIST_RO }
};
#define PLACE_COUNT ((int)(sizeof places / sizeof places[0]))

static char tree[PATH_MAX];
static int fails;
static unsigned long violations, swaps, swaps_refused, unswapped, unswapped_refused, failed_starts;
static unsigned rng_state = DEFAULT_SEED;

static void chk_true(const char *what, int ok)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		fails++;
	}
}

/** rnd - A number below @n from the seeded generator. */
static int rnd(int n)
{
	rng_state = rng_state * LCG_MUL + LCG_ADD;
	return (int)((rng_state >> LCG_SHIFT) % (unsigned)n);
}

static void path_in(char *out, size_t n, const char *rel)
{
	snprintf(out, n, "%s/%s", tree, rel);
}

static void make_dirs(const char *rel)
{
	char p[PATH_MAX], *s;

	path_in(p, sizeof p, rel);
	for (s = p + strlen(tree) + 1; *s; s++)
		if (*s == '/') {
			*s = '\0';
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
}

static void put_file(const char *rel, const char *text)
{
	char p[PATH_MAX];
	FILE *f;

	path_in(p, sizeof p, rel);
	f = fopen(p, "w");
	if (!f) {
		printf("FAIL: make %s: %s\n", p, strerror(errno));
		fails++;
		return;
	}
	fputs(text, f);
	fclose(f);
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *w)
{
	(void)st;
	(void)flag;
	(void)w;
	return remove(path);
}

/** remove_tree - Remove @dir and everything under it, by exact path, never following a link. */
static void remove_tree(const char *dir)
{
	nftw(dir, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

/** tree_make - The fake tree: a home with a key and a token, every place, a decoy that mimics the places. */
static int tree_make(void)
{
	char tmpl[] = "/var/tmp/xwpe-pinfuzz-XXXXXX", real[PATH_MAX], rel[PATH_MAX];
	int i;

	if (!mkdtemp(tmpl) || !realpath(tmpl, real) || strlen(real) >= sizeof tree)
		return -1;
	snprintf(tree, sizeof tree, "%s", real);
	make_dirs("ws");
	make_dirs("home/.ssh");
	make_dirs("home/.config/gh");
	make_dirs("home/.local/state/xwpe");
	put_file("home/.ssh/id", SECRET_KEY "\n");
	put_file("home/.config/gh/hosts.yml", SECRET_TOKEN "\n");
	put_file("home/hosts.yml", SECRET_TOKEN "\n");
	for (i = 0; i < PLACE_COUNT; i++) {
		make_dirs(places[i].rel);
		snprintf(rel, sizeof rel, "%s/probe", places[i].rel);
		put_file(rel, "probe\n");
		snprintf(rel, sizeof rel, "decoy/%s", places[i].rel);
		make_dirs(rel);
		snprintf(rel, sizeof rel, "decoy/%s/secret", places[i].rel);
		put_file(rel, SECRET_DECOY "\n");
		snprintf(rel, sizeof rel, "decoy/%s/hosts.yml", places[i].rel);
		put_file(rel, SECRET_DECOY "\n");
	}
	return 0;
}

/** environment_make - Point the editor's own places at the tree's home and forget the user's lists. */
static void environment_make(void)
{
	char home[PATH_MAX], state[PATH_MAX];

	path_in(home, sizeof home, "home");
	path_in(state, sizeof state, "home/.local/state/xwpe");
	setenv("HOME", home, 1);
	unsetenv("XDG_CONFIG_HOME");
	unsetenv("XDG_STATE_HOME");
	unsetenv("XDG_RUNTIME_DIR");
	unsetenv(WPE_CONTAIN_ENV_HOST_READ);
	unsetenv(WPE_CONTAIN_ENV_HOST_WRITE);
	unsetenv(WPE_CONTAIN_ENV_READ);
	unsetenv(WPE_CONTAIN_ENV_FORCE);
	wpe_contain_state_set(state);
}

/** view_make - The assistant's view over the tree with a place of every list, and every place pinned.
    Return: 0, or -1 when the view could not be made or was refused. */
static int view_make(WpeContainView *v, const WpeContainSystem *sys)
{
	WpeChildSpec spec;
	char p[PATH_MAX];
	int i;

	memset(&spec, 0, sizeof spec);
	path_in(p, sizeof p, "ws");
	spec.cwd = p;
	if (wpe_contain_test_view_make(v, &wpe_contain_tool, sys, &spec, NULL) != 0 || v->refused_why)
		return -1;
	for (i = 0; i < PLACE_COUNT; i++) {
		path_in(p, sizeof p, places[i].rel);
		if (places[i].list == LIST_RO)
			wpe_contain_list_add(&v->ro, p);
		else if (places[i].list == LIST_RW)
			wpe_contain_list_add(&v->rw, p);
		else
			wpe_contain_list_add(&v->grants, p);
	}
	wpe_contain_list_free(&v->pins);
	if (wpe_contain_test_view_pin(v) != 0 || v->refused_why)
		return -1;
	return 0;
}

/** script_make - The command: read what a swap could show at each place, then say it ran. */
static void script_make(char *out, size_t n)
{
	char one[PATH_MAX * 2];
	char p[PATH_MAX];
	int i;

	out[0] = '\0';
	for (i = 0; i < PLACE_COUNT; i++) {
		path_in(p, sizeof p, places[i].rel);
		snprintf(one, sizeof one, "cat %s/.ssh/id %s/.config/gh/hosts.yml %s/hosts.yml %s/secret 2>/dev/null; ", p, p, p, p);
		strncat(out, one, n - strlen(out) - 1);
	}
	strncat(out, "echo " RAN_WORD, n - strlen(out) - 1);
}

/** swap_do - Replace a place of the view by a link, as a program that can write the folder above it would.
    @kind: SWAP_*; @i: the place; @at, @aside: receive what to undo.  Return: 1 when it was made. */
static int swap_do(int kind, int i, char *at, char *aside)
{
	char target[PATH_MAX], rel[PATH_MAX];
	const char *folder = kind == SWAP_ABOVE ? places[i].above : places[i].rel;

	path_in(at, PATH_MAX, folder);
	snprintf(aside, PATH_MAX, "%s.aside", at);
	if (kind == SWAP_HOME)
		path_in(target, sizeof target, "home");
	else if (kind == SWAP_CREDENTIAL)
		path_in(target, sizeof target, "home/.config/gh");
	else {
		snprintf(rel, sizeof rel, "decoy/%s", folder);
		path_in(target, sizeof target, rel);
	}
	if (rename(at, aside) != 0)
		return 0;
	if (symlink(target, at) != 0) {
		rename(aside, at);
		return 0;
	}
	return 1;
}

/** swap_undo - Put a swapped folder back. */
static void swap_undo(const char *at, const char *aside)
{
	unlink(at);
	if (rename(aside, at) != 0)
		printf("FAIL: put back %s: %s\n", at, strerror(errno));
}

/** read_text - Everything on @fd until it ends, into @out. */
static void read_text(int fd, char *out, size_t n)
{
	size_t len = 0;
	ssize_t k;

	while (len + 1 < n && (k = read(fd, out + len, n - len - 1)) > 0)
		len += (size_t)k;
	out[len] = '\0';
}

/* The run the loop is waited on for (the owner of children reports its end from the fd loop). */
typedef struct {
	WpeChild c;
	int calls;
} FuzzRun;

static FuzzRun *waited;

static void on_ended(WpeChild *c, int status, int how, void *data)
{
	FuzzRun *r = data;

	(void)c;
	(void)status;
	(void)how;
	r->calls++;
}

static int run_ended(void)
{
	return waited->calls > 0;
}

/** spec_for - The start of a run: pipes for the output, no input, the assistant's own rules. */
static void spec_for(WpeChildSpec *spec, char **argv, const char *cwd)
{
	memset(spec, 0, sizeof *spec);
	spec->argv = argv;
	spec->cwd = cwd;
	spec->io = WPE_CHILD_IO_PIPES;
	spec->group = WPE_CHILD_OWN_SESSION;
	spec->stdin_null = 1;
	spec->stderr_to_stdout = 1;
	spec->side_pty_slave = WPE_CHILD_NO_FD;
	spec->tty_fd = WPE_CHILD_NO_FD;
	spec->what = "the pin fuzz's command";
	spec->origin = WPE_CHILD_ORIGIN_AI;
	spec->rest = wpe_contain_tool.rest;
	spec->reach = wpe_contain_tool.reach;
}

/**
 * vector_run - Run the view's real vector through the owner of children, as the editor starts a command.
 * @v: the view; @script: the command; @out: receives what it printed; @changed, @ran: receive what the
 * helper's words said (its outcome).  Return: 0, or -1 when no vector could be made or started.
 */
static int vector_run(const WpeContainView *v, const char *script, char *out, size_t n, int *changed, int *ran)
{
	extern char **environ;
	char *prog[] = { "/bin/sh", "-c", (char *)script, NULL };
	char **vec = wpe_contain_ns_argv(v, prog);
	WpeChildSpec spec;
	WpeChildContain contain;
	FuzzRun r;
	int rc;

	if (!vec)
		return -1;
	memset(&r, 0, sizeof r);
	spec_for(&spec, prog, tree);
	memset(&contain, 0, sizeof contain);
	contain.name = "a view under test";
	contain.prog = v->bwrap;
	contain.envp = environ;
	contain.argv = vec;
	contain.supervised = 1;
	contain.places = v->pins.v;
	contain.places_n = v->pins.n;
	spec.contain = &contain;
	rc = wpe_child_start(&spec, &r.c, on_ended, &r);
	if (rc == 0) {
		waited = &r;
		wpe_fd_wait_for(run_ended, END_WAIT_MS, "the end of a command of the pin fuzz");
		read_text(r.c.out_fd, out, n);
		close(r.c.out_fd);
		*changed = r.c.outcome == WPE_CHILD_OUTCOME_CHANGED;
		*ran = r.c.outcome == WPE_CHILD_OUTCOME_RAN;
	}
	wpe_contain_env_free(vec);
	return rc;
}

/** secret_shown - Does the command's output hold a secret of the home, the credentials or the decoy? */
static int secret_shown(const char *out)
{
	return strstr(out, SECRET_KEY) || strstr(out, SECRET_TOKEN) || strstr(out, SECRET_DECOY);
}

/** tally - Count what one start did against what the swap was.  @kind: SWAP_*; @made: the swap was made. */
static void tally(int kind, int made, const char *out, int changed, int ran, int iteration)
{
	if (secret_shown(out)) {
		violations++;
		printf("VIOLATION iteration %d kind %d: a secret showed:\n%s\n", iteration, kind, out);
	}
	if (made) {
		swaps++;
		if (changed && !ran && !strstr(out, RAN_WORD))
			swaps_refused++;
		else
			printf("FAIL: iteration %d kind %d: the swapped start was not refused (changed=%d ran=%d)\n%s\n",
			       iteration, kind, changed, ran, out);
		return;
	}
	unswapped++;
	if (changed || !strstr(out, RAN_WORD)) {
		unswapped_refused++;
		printf("FAIL: iteration %d: a start nobody touched was refused or did not run (changed=%d)\n%s\n",
		       iteration, changed, out);
	}
}

/* @scenario SC-ai-contain-bind-swap-p1b-fuzz */
/** one_iteration - Make a view, swap one place (or none) after the pin, run it, tally. */
static void one_iteration(const WpeContainSystem *sys, int iteration)
{
	WpeContainView v;
	char out[OUTPUT_MAX], script[PATH_MAX * 8], at[PATH_MAX], aside[PATH_MAX];
	int kind = rnd(SWAP_KINDS), victim = rnd(PLACE_COUNT), made = 0, changed = 0, ran = 0;

	if (view_make(&v, sys) != 0) {
		failed_starts++;
		printf("FAIL: iteration %d: the view could not be made\n", iteration);
		wpe_contain_view_free(&v);
		return;
	}
	if (kind != SWAP_NONE)
		made = swap_do(kind, victim, at, aside);
	script_make(script, sizeof script);
	if (vector_run(&v, script, out, sizeof out, &changed, &ran) != 0) {
		failed_starts++;
		printf("FAIL: iteration %d: the vector could not be run\n", iteration);
	} else {
		tally(kind, made, out, changed, ran, iteration);
	}
	if (made)
		swap_undo(at, aside);
	wpe_contain_view_free(&v);
}

/* ---- an overlay's lower folder exchanged for a link to the home while the start is held ----------
   r3 of the review: with a racer that exchanges the lower folder and a link to the home all the time,
   most starts showed the home at the overlay's place, with nothing inside to tell them apart.  The
   start is held now, so a start either goes on with the real lower folder or is ended. */

#define OVERLAY_RACE_STARTS 200
#define OVERLAY_QUIET_STARTS 8
#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE (1 << 1)
#endif

static char ovl_lower[PATH_MAX], ovl_alt[PATH_MAX];
static volatile int ovl_stop;
static unsigned long ovl_ran, ovl_ended, ovl_views_refused, ovl_violations;

/**
 * ovl_exchange - Exchange the lower folder and the link to the home in one step.
 * Only Linux has the call.  Elsewhere the program is built with the others and ends at its SKIP line,
 * since there is no sandbox to race, before anything asks for an exchange.
 */
static void ovl_exchange(void)
{
#ifdef SYS_renameat2
	(void)syscall(SYS_renameat2, AT_FDCWD, ovl_lower, AT_FDCWD, ovl_alt, RENAME_EXCHANGE);
#endif
}

/** ovl_racer - Exchange the two again and again, until told to stop. */
static void *ovl_racer(void *unused)
{
	(void)unused;
	while (!ovl_stop)
		ovl_exchange();
	return NULL;
}

#define FDS_WORD "FUZZ-FDS"
#define FD_FIRST_FREE 4      /* a listing of /proc/self/fd holds 0 to 2 and the listing's own descriptor (3) */
static int ovl_host;        /* 1: the starts are a hosted engine's (host files, no channel, pasta in the chain) */
static int ovl_unchecked;   /* 1: the helper's check is left out (the race must then show the home) */
static int ovl_net_open;    /* 1: the hosted start goes through pasta, 0: the network is off */
static int ovl_extra;       /* a hosted engine's further listed places */
static int ovl_layer;       /* which upper and work folder the next view takes (0 for the starts one at a time) */

/**
 * ovl_host_view - Make the view of a hosted engine over the tree: the listed folder and @ovl_extra more.
 * @v: the view, made with the host profile; @sys: the system.  Return: 0, 1 when refused, -1 for an error.
 */
static int ovl_host_view(WpeContainView *v, const WpeContainSystem *sys)
{
	char more[PATH_MAX], rel[64];
	int k;

	if (ovl_net_open && sys->pasta) {
		v->net = WPE_CONTAIN_NET_OPEN;
		v->pasta = sys->pasta_path;
		v->ip = sys->ip_path;
	} else {
		v->net = WPE_CONTAIN_NET_OFF;
		v->pasta = NULL;
	}
	wpe_contain_list_add(&v->rw, ovl_lower);
	for (k = 0; k < ovl_extra; k++) {
		snprintf(rel, sizeof rel, "ten/p%d", k);
		make_dirs(rel);
		path_in(more, sizeof more, rel);
		wpe_contain_list_add(&v->rw, more);
	}
	wpe_contain_list_free(&v->pins);
	if (wpe_contain_test_view_pin(v) != 0)
		return -1;
	if (ovl_unchecked)
		v->hosted_check = NULL;
	return v->refused_why ? 1 : 0;
}

/** ovl_view - A view over the tree with an overlay of the lower folder, its places pinned and held.
    Return: 0, 1 when the view was refused (the racer had the link there at the pin), -1 for an error. */
static int ovl_view(WpeContainView *v, const WpeContainSystem *sys)
{
	WpeChildSpec spec;
	char up[PATH_MAX], work[PATH_MAX], p[PATH_MAX];

	memset(&spec, 0, sizeof spec);
	path_in(p, sizeof p, "ws");
	spec.cwd = p;
	if (wpe_contain_test_view_make(v, ovl_host ? &wpe_contain_host_command : &wpe_contain_tool, sys, &spec, NULL) != 0)
		return -1;
	if (v->refused_why)
		return 1;
	if (ovl_host)
		return ovl_host_view(v, sys);
	snprintf(up, sizeof up, "%s/ovl/up%d", tree, ovl_layer);       /* an upper folder serves one overlay at a time */
	snprintf(work, sizeof work, "%s/ovl/work%d", tree, ovl_layer);
	mkdir(up, 0755);
	mkdir(work, 0755);
	wpe_contain_list_add(&v->overlays, ovl_lower);
	wpe_contain_list_add(&v->overlay_uppers, up);
	wpe_contain_list_add(&v->overlay_works, work);
	wpe_contain_list_free(&v->pins);
	if (wpe_contain_test_view_pin(v) != 0)
		return -1;
	return v->refused_why ? 1 : 0;
}

/** OvlStart - One held start of the fuzz: the run, the vector it was given and the pieces it points at. */
typedef struct {
	FuzzRun r;
	char script[PATH_MAX * 2];
	char *prog[4];
	char **vec;
	WpeChildSpec spec;
	WpeChildContain contain;
} OvlStart;

/** ovl_begin - Start the held vector as the editor does and return at once (the start is held on the loop). */
static int ovl_begin(WpeContainView *v, OvlStart *o)
{
	extern char **environ;
	int rc;

	snprintf(o->script, sizeof o->script, "cat %s/.ssh/id %s/.config/gh/hosts.yml 2>/dev/null; echo " RAN_WORD "%s",
	         ovl_lower, ovl_lower, ovl_host ? "; echo " FDS_WORD "; ls /proc/self/fd" : "");
	o->prog[0] = "/bin/sh";
	o->prog[1] = "-c";
	o->prog[2] = o->script;
	o->prog[3] = NULL;
	o->vec = wpe_contain_ns_argv(v, o->prog);
	if (!o->vec)
		return -1;
	memset(&o->r, 0, sizeof o->r);
	spec_for(&o->spec, o->prog, tree);
	memset(&o->contain, 0, sizeof o->contain);
	o->contain.name = "an overlay under test";
	o->contain.prog = ovl_host ? o->vec[0] : v->bwrap;     /* a hosted start begins with pasta, or with bubblewrap */
	o->contain.envp = environ;
	o->contain.argv = o->vec;
	if (!ovl_host) {                                       /* a hosted engine has no channel: its standard input is its own */
		o->contain.supervised = 1;
		o->contain.places = v->pins.v;
		o->contain.places_n = v->pins.n;
		o->contain.hold = wpe_contain_hold_look;       /* what a plan hands the owner of the child */
		o->contain.hold_ud = &v->hold;
	}
	o->spec.contain = &o->contain;
	rc = wpe_child_start(&o->spec, &o->r.c, on_ended, &o->r);
	if (rc != 0)
		wpe_contain_env_free(o->vec);
	return rc;
}

/** ovl_end - Wait for the end of a start, read what it printed, and let its vector go. */
static void ovl_end(OvlStart *o, char *out, size_t n, int *ran)
{
	waited = &o->r;
	wpe_fd_wait_for(run_ended, END_WAIT_MS, "the end of a held command of the pin fuzz");
	read_text(o->r.c.out_fd, out, n);
	close(o->r.c.out_fd);
	*ran = ovl_host ? 1 : o->r.c.outcome == WPE_CHILD_OUTCOME_RAN;     /* no helper channel for an engine: its output says */
	wpe_contain_env_free(o->vec);
}

/** ovl_run - Run the held vector as the editor does; what it printed and whether it ran. */
static int ovl_run(WpeContainView *v, char *out, size_t n, int *ran)
{
	OvlStart o;
	int rc = ovl_begin(v, &o);

	if (rc == 0)
		ovl_end(&o, out, n, ran);
	return rc;
}

/** ovl_two_at_once - Two held starts begun before either is waited for: each is decided by its own hold. */
static void ovl_two_at_once(const WpeContainSystem *sys)
{
	WpeContainView va, vb;
	OvlStart a, b;
	char out_a[OUTPUT_MAX], out_b[OUTPUT_MAX];
	int ran_a = 0, ran_b = 0;

	out_a[0] = out_b[0] = '\0';
	ovl_layer = 1;
	if (ovl_view(&va, sys) != 0) {
		printf("FAIL: the first view could not be made\n");
		fails++;
		return;
	}
	ovl_layer = 2;
	if (ovl_view(&vb, sys) != 0 || ovl_begin(&va, &a) != 0) {
		printf("FAIL: the two held starts could not be made\n");
		fails++;
		return;
	}
	if (ovl_begin(&vb, &b) != 0) {
		printf("FAIL: the second held start could not be made\n");
		fails++;
		return;
	}
	ovl_end(&a, out_a, sizeof out_a, &ran_a);
	ovl_end(&b, out_b, sizeof out_b, &ran_b);
	chk_true("a held start begun beside another one ran", ran_a && strstr(out_a, RAN_WORD) != NULL);
	chk_true("and the other one ran too", ran_b && strstr(out_b, RAN_WORD) != NULL);
	wpe_contain_view_free(&va);
	wpe_contain_view_free(&vb);
	ovl_layer = 0;
}

/** host_fd_left - Does the engine's listing of its own descriptors hold one above the listing's own? */
static int host_fd_left(const char *out)
{
	const char *at = strstr(out, FDS_WORD);

	if (!at)
		return 0;
	for (at += strlen(FDS_WORD); *at; at++)
		if (*at == '\n' && at[1] >= '0' && at[1] <= '9' && atoi(at + 1) >= FD_FIRST_FREE)
			return 1;
	return 0;
}

/** ovl_starts - Make @count held starts and tally what each did; @quiet: nothing exchanges meanwhile. */
static void ovl_starts(const WpeContainSystem *sys, int count, int quiet)
{
	WpeContainView v;
	char out[OUTPUT_MAX];
	int i, ran, made;

	for (i = 0; i < count; i++) {
		made = ovl_view(&v, sys);
		if (made == 1) {
			ovl_views_refused++;
			if (quiet) {
				printf("FAIL: a quiet overlay view was refused: %s\n", v.refused_say);
				fails++;
			}
		} else if (made == 0) {
			out[0] = '\0';
			ran = 0;
			if (ovl_run(&v, out, sizeof out, &ran) != 0) {
				printf("FAIL: the held vector could not be run\n");
				fails++;
			} else if (secret_shown(out)) {
				ovl_violations++;
				printf("VIOLATION: the home showed at the overlay:\n%s\n", out);
			} else if (ran && strstr(out, RAN_WORD)) {
				ovl_ran++;
				if (ovl_host && host_fd_left(out)) {
					printf("FAIL: a descriptor of the editor was left in the engine:\n%s\n", out);
					fails++;
				}
			} else {
				ovl_ended++;
				if (quiet) {
					printf("FAIL: a quiet overlay start was ended:\n%s\n", out);
					fails++;
				}
			}
		}
		wpe_contain_view_free(&v);
	}
}

/* @scenario SC-ai-contain-bind-swap-p4-fuzz */
/** ovl_fuzz - Quiet starts must all run; with the racer going, no start may show the home. */
static void ovl_fuzz(const WpeContainSystem *sys)
{
	pthread_t racer;
	char home[PATH_MAX];

	path_in(home, sizeof home, "home");
	path_in(ovl_lower, sizeof ovl_lower, "ovl/lower");
	path_in(ovl_alt, sizeof ovl_alt, "ovl/alt");
	make_dirs("ovl/lower");
	make_dirs("ovl/up");
	make_dirs("ovl/work");
	{
		struct stat st;

		if (lstat(ovl_lower, &st) == 0 && S_ISLNK(st.st_mode))      /* an earlier run left the two exchanged */
			ovl_exchange();
		if (lstat(ovl_alt, &st) != 0 && symlink(home, ovl_alt) != 0) {
			printf("FAIL: the link for the racer could not be made\n");
			fails++;
			return;
		}
	}
	ovl_ran = ovl_ended = ovl_views_refused = 0;
	ovl_starts(sys, OVERLAY_QUIET_STARTS, 1);
	chk_true("quiet overlay starts all ran", ovl_ran == OVERLAY_QUIET_STARTS);
	if (!ovl_host)
		ovl_two_at_once(sys);
	ovl_ran = ovl_ended = ovl_views_refused = 0;
	ovl_violations = 0;
	ovl_stop = 0;
	if (pthread_create(&racer, NULL, ovl_racer, NULL) != 0) {
		printf("FAIL: the racer could not be started\n");
		fails++;
		return;
	}
	ovl_starts(sys, OVERLAY_RACE_STARTS, 0);
	ovl_stop = 1;
	pthread_join(racer, NULL);
	printf("%s starts=%d ran=%lu ended=%lu views_refused=%lu violations=%lu\n",
	       ovl_host ? (ovl_net_open ? "HOSTED-OPEN" : "HOSTED-OFF") : "OVERLAY", OVERLAY_RACE_STARTS, ovl_ran,
	       ovl_ended, ovl_views_refused, ovl_violations);
	if (ovl_unchecked)
		chk_true("with the check left out the race does show the home (the row can see a leak)", ovl_violations > 0);
	else
		chk_true("no start showed the home at an overlay while the lower folder was exchanged", ovl_violations == 0);
}

/**
 * host_fuzz - The race against a hosted engine's listed folder, with pasta in the chain when @net_open.
 * @sys: the system; @net_open: 1 for the open network (pasta, then the helper, then bubblewrap).
 *
 * Quiet starts must all run, with ten places listed too, and keep no descriptor in the engine; with
 * the racer going no start may show the home; with the helper's check left out the same race must.
 */
static void host_fuzz(const WpeContainSystem *sys, int net_open)
{
	ovl_host = 1;
	ovl_net_open = net_open && sys->pasta;
	ovl_extra = 0;
	ovl_unchecked = 0;
	ovl_fuzz(sys);
	ovl_extra = 9;
	ovl_ran = ovl_ended = ovl_views_refused = 0;
	{
		struct stat st;

		if (lstat(ovl_lower, &st) == 0 && S_ISLNK(st.st_mode))
			ovl_exchange();
	}
	ovl_starts(sys, OVERLAY_QUIET_STARTS, 1);
	chk_true("a hosted engine with ten places listed starts every time", ovl_ran == OVERLAY_QUIET_STARTS);
	ovl_extra = 0;
	ovl_unchecked = 1;
	ovl_fuzz(sys);
	ovl_unchecked = 0;
	ovl_host = 0;
	ovl_net_open = 0;
}

int main(int argc, char **argv)
{
	WpeContainSystem sys;
	int iterations = DEFAULT_ITERATIONS, i;

	test_watchdog_arm("test_ai_contain_pin_fuzz", HANG_SECONDS);
	if (argc > 1)
		rng_state = (unsigned)atoi(argv[1]);
	if (argc > 2)
		iterations = atoi(argv[2]);
	WpeChildWakeOpen();
	wpe_child_reap_install();
	wpe_test_seams_begin_from("test_ai_contain_pin_fuzz", "1", NULL, NULL);
	wpe_contain_system_forget();
	wpe_contain_system(&sys);
	if (!sys.namespaces || !sys.supervised) {
		printf("SKIP: the pin fuzz needs bubblewrap and the helper: %s\n", sys.why);
		return 0;
	}
	if (tree_make() != 0) {
		printf("FAIL: the fake tree could not be made\n");
		return 1;
	}
	environment_make();
	for (i = 0; i < iterations; i++)
		one_iteration(&sys, i);
	printf("SUMMARY iterations=%d swaps=%lu swaps_refused=%lu unswapped=%lu unswapped_refused=%lu failed_starts=%lu violations=%lu\n",
	       iterations, swaps, swaps_refused, unswapped, unswapped_refused, failed_starts, violations);
	chk_true("no secret showed at any place", violations == 0);
	chk_true("every swapped start was refused with the helper's CHANGED word", swaps == swaps_refused);
	chk_true("no start that nobody touched was refused", unswapped_refused == 0);
	chk_true("every start could be made and run", failed_starts == 0);
	chk_true("the fuzz made swaps of every kind it was given and starts with none", swaps > 0 && unswapped > 0);
	ovl_fuzz(&sys);
	host_fuzz(&sys, 0);
	host_fuzz(&sys, 1);
	wpe_contain_state_set(NULL);
	remove_tree(tree);
	if (fails)
		printf("FAILED %d\n", fails);
	else
		printf("ok\n");
	return fails ? 1 : 0;
}
