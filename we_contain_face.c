/* we_contain_face.c -- the command line of xwpe-contain and the run it asks for.
 * See we_contain_face.h.  The words are read here; what they ask for is held by
 * we_contain.c, the same code that holds the assistant's own commands.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include "we_child.h"
#include "we_contain.h"
#include "we_contain_face.h"
#include "we_contain_proto.h"
#include "we_fdloop.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_shown.h"
#include "we_testseam.h"

#define FACE_SWAP_SEP       ':'     /* SRC:DST */
#define FACE_READ_CHUNK     4096    /* bytes of the command's output relayed at once */
#define FACE_SAY_MAX        1024    /* one sentence of the face's or the owner's */
#define FACE_END_SIGNAL     SIGTERM /* what a lane's own interrupt asks of the command */
#define FACE_PORT_BASE      10
#define FACE_FIRST_PRINTABLE 0x20   /* the first byte that is not a control */
#define FACE_DELETE_BYTE    0x7f    /* DEL, the one control above the printable bytes */
#define FACE_HEX_ROOM       4       /* the room one escaped byte takes: \xNN */
#define FACE_HEX_DIGITS     "0123456789abcdef"
#define FACE_NIBBLE_BITS    4
#define FACE_NIBBLE_MASK    0x0f

/* Which options of the line were read already: the ones that may be given once. */
typedef struct {
 int shape, net, forward;
} FaceSeen;

/**
 * face_bad - Say what is wrong with the command line.
 * @err, @n: where the sentence goes; @opt: the option (or word) at fault; @what: why.
 * Return: WPE_FACE_BAD.
 */
static int face_bad(char *err, size_t n, const char *opt, const char *what)
{
 wpe_fmt_shown(err, n, "%s: %s", opt, what);
 return WPE_FACE_BAD;
}

/**
 * face_path_ok - Is @path an absolute path of a length the editor can hold?
 * @opt: the option it came with; @path: its value; @err, @n: the sentence when it is not.
 * Return: WPE_FACE_PARSED, or WPE_FACE_BAD.
 */
static int face_path_ok(const char *opt, const char *path, char *err, size_t n)
{
 if (path[0] != '/')
  return face_bad(err, n, opt, "needs an absolute path");
 if (strlen(path) >= WPE_PATH_SIZE) {
  wpe_path_say_too_long(err, n, opt);
  return WPE_FACE_BAD;
 }
 return WPE_FACE_PARSED;
}

/**
 * face_add_path - Read one place of a repeated option.
 * @l: the list; @opt: the option; @path: its value; @err, @n: the sentence.
 * Return: WPE_FACE_PARSED, or WPE_FACE_BAD.
 */
static int face_add_path(WpeContainList *l, const char *opt, const char *path, char *err, size_t n)
{
 if (face_path_ok(opt, path, err, n) != WPE_FACE_PARSED)
  return WPE_FACE_BAD;
 if (l->n >= WPE_FACE_PLACES_MAX)
  return face_bad(err, n, opt, "too many places");
 if (wpe_contain_list_add(l, path) != 0)
  return face_bad(err, n, opt, "out of memory");
 return WPE_FACE_PARSED;
}

/**
 * face_add_swap - Read one "SRC:DST" of --swap: two absolute paths and one colon between them.
 * Return: WPE_FACE_PARSED, or WPE_FACE_BAD.
 */
static int face_add_swap(WpeContainList *l, const char *value, char *err, size_t n)
{
 const char *colon = strchr(value, FACE_SWAP_SEP);

 if (!colon || strchr(colon + 1, FACE_SWAP_SEP) || value[0] != '/' || colon[1] != '/')
  return face_bad(err, n, WPE_LANE_OPT_SWAP, "needs SRC:DST, two absolute paths");
 return face_add_path(l, WPE_LANE_OPT_SWAP, value, err, n);
}

/**
 * face_set_once - Mark an option as read; the second time is an error.
 * @seen: its flag; @opt: its spelling; @err, @n: the sentence.
 */
static int face_set_once(int *seen, const char *opt, char *err, size_t n)
{
 if (*seen)
  return face_bad(err, n, opt, "given twice");
 *seen = 1;
 return WPE_FACE_PARSED;
}

/** face_read_shape - --shape tool|cli. */
static int face_read_shape(WpeContainLane *lane, FaceSeen *seen, const char *value, char *err, size_t n)
{
 if (face_set_once(&seen->shape, WPE_LANE_OPT_SHAPE, err, n) != WPE_FACE_PARSED)
  return WPE_FACE_BAD;
 if (strcmp(value, WPE_FACE_SHAPE_TOOL) == 0)
  lane->shape = WPE_CONTAIN_SHAPE_TOOL;
 else if (strcmp(value, WPE_FACE_SHAPE_CLI) == 0)
  lane->shape = WPE_CONTAIN_SHAPE_CLI;
 else
  return face_bad(err, n, WPE_LANE_OPT_SHAPE, "is tool or cli");
 return WPE_FACE_PARSED;
}

/** face_read_net - --net off|endpoint|open. */
static int face_read_net(WpeContainLane *lane, FaceSeen *seen, const char *value, char *err, size_t n)
{
 if (face_set_once(&seen->net, WPE_LANE_OPT_NET, err, n) != WPE_FACE_PARSED)
  return WPE_FACE_BAD;
 lane->net_asked = 1;
 if (strcmp(value, WPE_FACE_NET_OFF) == 0)
  lane->net = WPE_CONTAIN_LANE_NET_OFF;
 else if (strcmp(value, WPE_FACE_NET_ENDPOINT) == 0)
  lane->net = WPE_CONTAIN_LANE_NET_ENDPOINT;
 else if (strcmp(value, WPE_FACE_NET_OPEN) == 0)
  lane->net = WPE_CONTAIN_LANE_NET_OPEN;
 else
  return face_bad(err, n, WPE_LANE_OPT_NET, "is off, endpoint or open");
 return WPE_FACE_PARSED;
}

/** face_read_forward - --forward PORT: a whole decimal number from 1 to 65535. */
static int face_read_forward(WpeContainLane *lane, FaceSeen *seen, const char *value, char *err, size_t n)
{
 char *end;
 long port;

 if (face_set_once(&seen->forward, WPE_LANE_OPT_FORWARD, err, n) != WPE_FACE_PARSED)
  return WPE_FACE_BAD;
 errno = 0;
 port = strtol(value, &end, FACE_PORT_BASE);
 if (value[0] == '\0' || *end != '\0' || errno != 0 || port < 1 || port > WPE_FACE_PORT_MAX)
  return face_bad(err, n, WPE_LANE_OPT_FORWARD, "needs a port from 1 to 65535");
 lane->forward_port = port;
 return WPE_FACE_PARSED;
}

/** face_env_name_given - Has a variable of the first @len characters of @entry been given already? */
static int face_env_name_given(const WpeContainList *l, const char *entry, size_t len)
{
 size_t i;

 for (i = 0; i < l->n; i++)
  if (strncmp(l->v[i], entry, len) == 0 && l->v[i][len] == '=')
   return 1;
 return 0;
}

/**
 * face_env_reason - The words for why --env cannot carry a name.
 * @reason: what wpe_contain_env_name_refused said; @name: the name it judged.
 *
 * What the user reads after the variable's name, so the line says which variable and what to do
 * instead; every sentence keeps "cannot be given".  Any of git's variables gets the way out (set
 * it inside the command), whether the sandbox sets that very name or only owns the family.
 */
static const char *face_env_reason(int reason, const char *name)
{
 if (reason == WPE_CONTAIN_ENV_SANDBOX_SETS && wpe_contain_env_in_owned_family(name))
  reason = WPE_CONTAIN_ENV_GIT_FAMILY;
 switch (reason) {
 case WPE_CONTAIN_ENV_NOT_A_NAME:
  return "not a plain name (letters, digits and _), so it cannot be given to a command";
 case WPE_CONTAIN_ENV_RUNS_CODE:
  return "it makes the loader or a shell run code, so it cannot be given to a command";
 case WPE_CONTAIN_ENV_GIT_FAMILY:
  return "git's variables belong to the sandbox (they choose git's config, folders and programs), "
         "so it cannot be given to a command; set it inside the command itself";
 default:
  return "the sandbox sets this variable itself, so it cannot be given to a command";
 }
}

/**
 * face_name_visible - Write a name so that no byte in it can act on the user's terminal.
 * @name: what the user typed; @out, @n: receive it, a control byte as \xNN, cut to fit.
 *
 * What the user gets: a refused name such as "A<escape>[2J" is read as text in the sentence, never
 * obeyed by the terminal that shows it.
 */
static void face_name_visible(const char *name, char *out, size_t n)
{
 size_t used = 0;

 for (; *name && used + FACE_HEX_ROOM < n; name++) {
  unsigned char c = (unsigned char) *name;

  if (c < FACE_FIRST_PRINTABLE || c == FACE_DELETE_BYTE) {
   out[used++] = '\\';
   out[used++] = 'x';
   out[used++] = FACE_HEX_DIGITS[c >> FACE_NIBBLE_BITS];
   out[used++] = FACE_HEX_DIGITS[c & FACE_NIBBLE_MASK];
  } else {
   out[used++] = (char) c;
  }
 }
 out[used] = '\0';
}

/** face_env_refused - Say that --env cannot carry @name, and why.  Return: WPE_FACE_BAD. */
static int face_env_refused(char *err, size_t n, const char *name, int reason)
{
 char opt[WPE_PATH_SIZE + sizeof WPE_LANE_OPT_ENV + 1];
 char shown[WPE_PATH_SIZE];

 face_name_visible(name, shown, sizeof shown);
 WPE_FMT_SHOWN(opt, "%s %s", WPE_LANE_OPT_ENV, shown);
 return face_bad(err, n, opt, face_env_reason(reason, name));
}

/**
 * face_read_env - --env NAME=VALUE.
 * The name is judged by the owner (wpe_contain_env_name_refused): a name that makes the loader or a shell
 * run code, one the sandbox sets itself or one of git's, is refused with the reason; a name is given once.
 */
static int face_read_env(WpeContainLane *lane, const char *value, char *err, size_t n)
{
 size_t len = strcspn(value, "=");
 char name[WPE_PATH_SIZE];
 int reason;

 if (value[len] != '=' || len >= sizeof name)
  return face_bad(err, n, WPE_LANE_OPT_ENV, "needs NAME=VALUE");
 memcpy(name, value, len);
 name[len] = '\0';
 reason = wpe_contain_env_name_refused(name);
 if (reason != 0)
  return face_env_refused(err, n, name, reason);
 if (face_env_name_given(&lane->env, value, len))
  return face_bad(err, n, WPE_LANE_OPT_ENV, "that name is given twice");
 if (lane->env.n >= WPE_FACE_PLACES_MAX || wpe_contain_list_add(&lane->env, value) != 0)
  return face_bad(err, n, WPE_LANE_OPT_ENV, "too many variables");
 return WPE_FACE_PARSED;
}

/** face_read_workspace - --workspace DIR: once, absolute. */
static int face_read_workspace(WpeContainLane *lane, const char *value, char *err, size_t n)
{
 if (lane->workspace[0])
  return face_bad(err, n, WPE_LANE_OPT_WORKSPACE, "given twice");
 if (face_path_ok(WPE_LANE_OPT_WORKSPACE, value, err, n) != WPE_FACE_PARSED)
  return WPE_FACE_BAD;
 if (wpe_path_copy(lane->workspace, sizeof lane->workspace, value) != 0) {
  wpe_path_say_too_long(err, n, WPE_LANE_OPT_WORKSPACE);
  return WPE_FACE_BAD;
 }
 return WPE_FACE_PARSED;
}

/**
 * face_read_value_option - Read an option that takes a value.
 * @lane, @seen: what is read so far; @opt, @value: the option and its word; @err, @n: the sentence.
 * Return: WPE_FACE_PARSED, WPE_FACE_BAD, or -1 when @opt is not an option with a value.
 */
static int face_read_value_option(WpeContainLane *lane, FaceSeen *seen, const char *opt, const char *value,
                                  char *err, size_t n)
{
 if (strcmp(opt, WPE_LANE_OPT_WORKSPACE) == 0)
  return face_read_workspace(lane, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_SHAPE) == 0)
  return face_read_shape(lane, seen, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_RW) == 0)
  return face_add_path(&lane->rw, opt, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_RO) == 0)
  return face_add_path(&lane->ro, opt, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_MASK) == 0)
  return face_add_path(&lane->mask, opt, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_DISCARD) == 0)
  return face_add_path(&lane->discard, opt, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_SWAP) == 0)
  return face_add_swap(&lane->swap, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_NET) == 0)
  return face_read_net(lane, seen, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_FORWARD) == 0)
  return face_read_forward(lane, seen, value, err, n);
 if (strcmp(opt, WPE_LANE_OPT_ENV) == 0)
  return face_read_env(lane, value, err, n);
 return -1;
}

/** face_is_help - Is @word the request for the usage? */
static int face_is_help(const char *word)
{
 return strcmp(word, WPE_FACE_HELP_LONG) == 0 || strcmp(word, WPE_FACE_HELP_SHORT) == 0;
}

/**
 * face_read_option - Read the option at @argv[*i] and its value.
 * @i: moved past what was read.  Return: WPE_FACE_PARSED, WPE_FACE_BAD or WPE_FACE_HELP.
 */
static int face_read_option(WpeContainLane *lane, FaceSeen *seen, int argc, char **argv, int *i,
                            char *err, size_t n)
{
 const char *opt = argv[*i];
 int rc;

 if (face_is_help(opt))
  return WPE_FACE_HELP;
 if (strcmp(opt, WPE_LANE_OPT_REPORT) == 0) {
  lane->report = 1;
  (*i)++;
  return WPE_FACE_PARSED;
 }
 if (*i + 1 >= argc || strcmp(argv[*i + 1], WPE_LANE_OPT_END) == 0)
  return face_bad(err, n, opt, strncmp(opt, "--", 2) == 0 ? "needs a value" : "is not an option");
 rc = face_read_value_option(lane, seen, opt, argv[*i + 1], err, n);
 if (rc < 0)
  return face_bad(err, n, opt, "is not an option");
 *i += 2;
 return rc;
}

/**
 * wpe_face_wanted - Is this command line the face's (and not the sandbox helper's own)?
 * @argc, @argv: main's.  Return: 0 for the helper's own "--stage2" and "--probe", which the helper reads itself.
 */
int wpe_face_wanted(int argc, char **argv)
{
 if (argc < 2)
  return 1;
 return strcmp(argv[1], WPE_CONTAIN_HELPER_STAGE2) != 0 && strcmp(argv[1], WPE_CONTAIN_HELPER_PROBE) != 0;
}

/**
 * wpe_face_parse - Read the command line of a lane.
 * @lane: receives what was asked for (free it with wpe_contain_lane_free); @argc, @argv: main's;
 * @first: receives the index of the command's first word; @err, @n: receive the sentence when it is wrong.
 * Return: WPE_FACE_PARSED, WPE_FACE_BAD or WPE_FACE_HELP.
 *
 * Strict: a word that is not an option, an option with no value or a value of the wrong kind, an option given
 * twice where once is meant, a relative path, and a command line with no workspace or no command are all
 * refused, never guessed at.  Nothing here looks at the file system.
 */
int wpe_face_parse(WpeContainLane *lane, int argc, char **argv, int *first, char *err, size_t n)
{
 FaceSeen seen;
 int i = 1, rc = WPE_FACE_PARSED;

 memset(lane, 0, sizeof *lane);
 memset(&seen, 0, sizeof seen);
 err[0] = '\0';
 while (i < argc && strcmp(argv[i], WPE_LANE_OPT_END) != 0 && rc == WPE_FACE_PARSED)
  rc = face_read_option(lane, &seen, argc, argv, &i, err, n);
 if (rc != WPE_FACE_PARSED)
  return rc;
 if (i >= argc)
  return face_bad(err, n, WPE_LANE_OPT_END, "is missing: the command follows it");
 if (i + 1 >= argc || argv[i + 1][0] == '\0')
  return face_bad(err, n, WPE_LANE_OPT_END, "must be followed by the command");
 if (!lane->workspace[0])
  return face_bad(err, n, WPE_LANE_OPT_WORKSPACE, "is required");
 *first = i + 1;
 return WPE_FACE_PARSED;
}

/* ---- the run ------------------------------------------------------------------------------------ */

typedef struct {
 int ended;                  /* the owner reported the command's end */
 int status;                 /* its wait status */
 int how;                    /* WPE_CHILD_ENDED, or _UNKNOWN for one given up on */
} FaceRun;

static volatile sig_atomic_t face_interrupted;
static int face_end_asked;
static int face_output_lost;    /* a write to the standard output failed for good: some output is gone */

/*
 * The stop pipe: a signal that asks the lane to stop also writes one byte here, and every wait of the
 * face (the loop's and the wait for room on the output) has its read end in the set it sleeps on.  A
 * signal that lands between a look at the flag and the sleep leaves a byte in the pipe, so the sleep
 * ends at once instead of missing the signal.  A pipe, not ppoll: ppoll is not on every system the
 * face builds for (macOS has none), and the loop's own wait is a poll the face does not own.
 */
#define FACE_STOP_NONE (-1)
static int face_stop_rd = FACE_STOP_NONE;
static int face_stop_wr = FACE_STOP_NONE;

/** face_on_signal - The lane itself was asked to stop: the command is ended in the loop, not here. */
static void face_on_signal(int sig)
{
 static const char wake = 1;
 int saved_errno = errno;

 (void)sig;
 face_interrupted = 1;
 if (face_stop_wr != FACE_STOP_NONE && write(face_stop_wr, &wake, 1) < 0)
  ;     /* a full pipe already holds a wake-up */
 errno = saved_errno;
}

/**
 * face_on_stop_byte - The loop saw the stop pipe readable: empty it.
 * @fd: the read end; @data: unused.
 *
 * The flag is what says a stop was asked; the byte only woke the sleep, so it is thrown away and the
 * wait looks at the flag again.
 */
static void face_on_stop_byte(int fd, void *data)
{
 char buf[FACE_READ_CHUNK];

 (void)data;
 while (read(fd, buf, sizeof buf) > 0)
  ;
}

/**
 * face_stop_open - Make the stop pipe and give its read end to the loop.
 *
 * Without a pipe (no descriptor left) the flag alone is kept, as before: the window between a look at
 * the flag and the sleep stays open then, and nothing else is lost.
 */
static void face_stop_open(void)
{
 int fds[2];

 if (pipe(fds) < 0)
  return;
 if (wpe_child_fd_private(fds[0]) < 0 || wpe_child_fd_private(fds[1]) < 0) {
  close(fds[0]);
  close(fds[1]);
  return;
 }
 face_stop_rd = fds[0];
 face_stop_wr = fds[1];
 wpe_fd_add(face_stop_rd, POLLIN, face_on_stop_byte, NULL);
}

/** face_on_ended - The owner reports the command's end. */
static void face_on_ended(WpeChild *c, int status, int how, void *data)
{
 FaceRun *run = data;

 (void)c;
 run->ended = 1;
 run->status = status;
 run->how = how;
}

/** face_say - A sentence of the owner's or the face's, on the standard error. */
static void face_say(const char *line)
{
 fputs(WPE_FACE_REPORT_HEAD, stderr);
 wpe_print_shown_units(stderr, line);
 fputc('\n', stderr);
}

/**
 * face_wait_writable - Wait until the standard output takes more bytes.
 *
 * A reader that is slower than the command (a pipe on a non-blocking descriptor, a busy terminal) would
 * otherwise lose the bytes it had no room for.  The wait ends when the reader makes room or goes away,
 * and a signal that asks the lane to stop ends it at once, even one that landed just before the wait
 * began (its byte is in the stop pipe): the caller looks at the flag again.
 */
static void face_wait_writable(void)
{
 struct pollfd p[2];
 nfds_t n = 1;

 memset(p, 0, sizeof p);
 p[0].fd = STDOUT_FILENO;
 p[0].events = POLLOUT;
 if (face_stop_rd != FACE_STOP_NONE) {
  p[1].fd = face_stop_rd;
  p[1].events = POLLIN;
  n = 2;
 }
 poll(p, n, -1);
}

/**
 * face_put - Write @len bytes of the command's output to the standard output.
 * @buf, @len: the bytes.  Return: 0 when all were written, -1 when they were not.
 *
 * Once the lane was asked to stop it writes nothing more: a reader that never reads would otherwise
 * hold the lane in write() and the stop could never end the command.  The signal that asked
 * interrupts a write that waits, and the flag is looked at before every write.
 */
static int face_put(const char *buf, ssize_t len)
{
 ssize_t put, off = 0;

 if (face_output_lost)
  return -1;
 while (off < len) {
  if (face_interrupted)
   return -1;
  put = write(STDOUT_FILENO, buf + off, (size_t)(len - off));
  if (put < 0 && errno == EINTR)
   continue;
  if (put < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
   face_wait_writable();
   continue;
  }
  if (put <= 0) {
   face_output_lost = 1;
   return -1;
  }
  off += put;
 }
 return 0;
}

/**
 * face_relay - Copy what is readable of the command's output to this program's standard output.
 * @fd: the pipe; @data: unused.
 *
 * After a stop was asked the output is still read (the command must be able to end) and thrown away.
 */
static void face_relay(int fd, void *data)
{
 char buf[FACE_READ_CHUNK];
 ssize_t got;

 (void)data;
 while ((got = read(fd, buf, sizeof buf)) > 0)
  if (face_put(buf, got) != 0)
   return;      /* back to the loop: a stop asked is seen there, and what is still in the pipe is thrown away a chunk at a time */
 if (got == 0)
  wpe_fd_del(fd);      /* the end of the stream: nothing more to wait for */
}

static FaceRun *face_waited;

/** face_over - The wait is over: the command ended, or the lane was asked to stop and has not yet ended it. */
static int face_over(void)
{
 return face_waited->ended || (face_interrupted && !face_end_asked);
}

/**
 * face_wait - Serve the loop until the command's end is reported.
 * @c: the child; @run: where the end lands.
 *
 * A signal sent to the lane (Ctrl-C, a timeout) ends the command through the owner's ladder, polite
 * signal first, so the sandbox's process group and its leftovers end with it.
 */
static void face_wait(WpeChild *c, FaceRun *run)
{
 face_waited = run;
 while (!run->ended) {
  wpe_fd_wait_for(face_over, WPE_WAIT_FOREVER, "the lane's command");
  if (face_interrupted && !face_end_asked && !run->ended) {
   face_end_asked = 1;
   wpe_child_end(c, FACE_END_SIGNAL);
  }
 }
}

/** face_install_signals - The lane's own interrupts reach the loop as a flag. */
static void face_install_signals(void)
{
 struct sigaction sa;

 face_stop_open();
 memset(&sa, 0, sizeof sa);
 sa.sa_handler = face_on_signal;
 sigemptyset(&sa.sa_mask);
 sigaction(SIGINT, &sa, NULL);
 sigaction(SIGTERM, &sa, NULL);
 sigaction(SIGHUP, &sa, NULL);
}

/**
 * face_spec - The start of the lane's command.
 * @spec: receives it; @argv: the command and its arguments.
 *
 * Its output and error come back on one stream (the sandbox's last stage makes the command's error a
 * copy of its output), its input is /dev/null, and it ends with this program.
 */
static void face_spec(WpeChildSpec *spec, char **argv)
{
 memset(spec, 0, sizeof *spec);
 spec->argv = argv;
 spec->io = WPE_CHILD_IO_PIPES;
 spec->group = WPE_CHILD_OWN_SESSION;
 spec->stdin_null = 1;
 spec->stderr_to_stdout = 1;
 /* A command that cannot start is told by the child's report as the owner's
    outcome "not run", and face_outcome_code writes the one sentence on the
    standard error and ends 127 or 126, as every shell does, with a sandbox
    or none. */
 spec->outcome_from_report = 1;
 spec->die_with_editor = 1;
 spec->side_pty_slave = WPE_CHILD_NO_FD;
 spec->tty_fd = WPE_CHILD_NO_FD;
 spec->what = "the lane's command";
}

/**
 * face_drain - After the end: relay what is still in the pipe, then close it.
 * @c: the child.
 */
static void face_drain(WpeChild *c)
{
 if (c->out_fd == WPE_CHILD_NO_FD)
  return;
 face_relay(c->out_fd, NULL);
 close(c->out_fd);
 c->out_fd = WPE_CHILD_NO_FD;
}

/**
 * face_exit_code - The exit number of a command whose end was seen.
 * @status: its wait status.  Return: its own number, or 128+N for signal N, as a shell reports it.
 */
static int face_exit_code(int status)
{
 if (WIFEXITED(status))
  return WEXITSTATUS(status);
 if (WIFSIGNALED(status))
  return 128 + WTERMSIG(status);
 return WPE_FACE_EXIT_END_LOST;
}

/**
 * face_outcome_code - The exit number of a run, after the owner's word about its start.
 * @c: the ended child; @run: how it ended; @prog: the program's name.
 * Return: 69 for a command the sandbox would not hold, 126 or 127 for one that could not be executed (the
 * sentence is on the standard error, written by the owner), else the command's own.
 */
static int face_outcome_code(const WpeChild *c, const FaceRun *run, const char *prog)
{
 char said[FACE_SAY_MAX];

 if (run->how != WPE_CHILD_ENDED)
  return WPE_FACE_EXIT_END_LOST;
 if (wpe_contain_outcome_text(c, prog, said, sizeof said)) {
  fputs(said, stderr);
  if (c->outcome == WPE_CHILD_OUTCOME_NORUN)
   return wpe_child_exec_exit(prog, c->outcome_arg);   /* 127 or 126: the child's own rule */
  return WPE_FACE_EXIT_REFUSED;
 }
 return face_exit_code(run->status);
}

/**
 * face_output_code - Never let a run whose output was lost look like a good one.
 * @code: the exit number the command and the owner gave.  Return: @code, or WPE_FACE_EXIT_OUT_LOST
 * when it is 0 and some of the output could not be delivered, so a caller that trusts the exit
 * number does not take a cut-short output for the whole of it.
 */
static int face_output_code(int code)
{
 if (code == 0 && face_output_lost)
  return WPE_FACE_EXIT_OUT_LOST;
 return code;
}

/**
 * face_loop_prepare - Let a child's end reach the loop and the owner's sentences reach the user.
 *
 * There is no editor around to take SIGCHLD, and the owner asks the system what it can hold by
 * starting a child of its own before the lane's command, so this comes first.
 */
static void face_loop_prepare(void)
{
 WpeChildWakeOpen();
 wpe_child_reap_install();
 wpe_child_say_set(face_say);
}

/**
 * face_check - Judge the lane before anything is started.
 * @lane: what was asked for.  Return: 0, or the exit number of a lane that cannot be started
 * (the owner's sentence is on the standard error).
 */
static int face_check(WpeContainLane *lane)
{
 char why[FACE_SAY_MAX];
 int rc = wpe_contain_lane_check(lane, why, sizeof why);

 if (rc == WPE_CONTAIN_LANE_OK)
  return 0;
 face_say(why);
 return rc == WPE_CONTAIN_LANE_MISSING ? WPE_FACE_EXIT_NO_PLACE : WPE_FACE_EXIT_REFUSED;
}

/** face_report - Print the report line first, when asked: what the command will be held as. */
static void face_report(const WpeContainLane *lane)
{
 char line[FACE_SAY_MAX];

 if (!lane->report)
  return;
 wpe_contain_lane_report(lane, line, sizeof line);
 fputs(WPE_FACE_REPORT_HEAD, stdout);
 wpe_print_shown_units(stdout, line);
 fputc('\n', stdout);
 fflush(stdout);
}

/**
 * face_credential_note - Say on the standard error that a credential place the lane named is shown.
 * @lane: what was asked for (checked).
 *
 * What the user gets: `--ro ~/.ssh` shows the keys because it was asked for, and the command line says
 * so in the same words as the editor's pane, so nobody reads a credential place by surprise.
 */
static void face_credential_note(const WpeContainLane *lane)
{
 char line[FACE_SAY_MAX];

 if (wpe_contain_lane_credential_note(lane, line, sizeof line))
  face_say(line);
 if (wpe_contain_env_refused_note(line, sizeof line))
  face_say(line);                    /* a name of the user's list that is never given is told, by its name */
}

/**
 * face_canonical_workspace - Make the workspace its real path.
 * @lane: its workspace is read and replaced.  Return: 0, or -1 when there is no such place.
 */
static int face_canonical_workspace(WpeContainLane *lane)
{
 char real[WPE_PATH_SIZE];

 if (!realpath(lane->workspace, real) || wpe_path_copy(lane->workspace, sizeof lane->workspace, real) != 0)
  return -1;
 return 0;
}

/**
 * face_run - Start the command and wait for its end.
 * @lane: what it asked for (checked); @argv: the command.
 * Return: the exit number of the run.
 */
static int face_run(const WpeContainLane *lane, char **argv)
{
 WpeChildSpec spec;
 WpeChild c;
 FaceRun run;
 int err;

 memset(&c, 0, sizeof c);
 memset(&run, 0, sizeof run);
 face_spec(&spec, argv);
 wpe_child_say_set(face_say);
 if (wpe_contain_lane_start(lane, &spec, &c, face_on_ended, &run) != 0) {
  err = errno;
  if (err != EPERM)
  {
   fputs(WPE_FACE_REPORT_HEAD "cannot start ", stderr);
   wpe_print_shown_units(stderr, argv[0]);
   fprintf(stderr, ": %s\n", strerror(err));
  }
  return WPE_FACE_EXIT_REFUSED;
 }
 if (c.out_fd != WPE_CHILD_NO_FD)
  wpe_fd_add(c.out_fd, POLLIN, face_relay, NULL);
 face_install_signals();
 face_wait(&c, &run);
 face_drain(&c);
 return face_output_code(face_outcome_code(&c, &run, argv[0]));
}

/**
 * face_test_seams_start - Read the test variables once, as the editor does, so a row can hold a start at a point.
 * Return: 0, or WPE_TEST_SEAMS_EXIT after the reason on stderr.
 *
 * What a test gets: the same seams of the owner (a place swapped for a link between the check and the start) in
 * this program as in the editor.  Without the harness's guard nothing is read, so a stray variable changes nothing.
 */
static int face_test_seams_start(void)
{
 return wpe_test_seams_begin("xwpe-contain");
}

/**
 * wpe_face_main - xwpe-contain as a command: hold PROGRAM as a lane's shape says and run it.
 * @argc, @argv: main's.  Return: the exit number (see we_contain_face.h).
 */
int wpe_face_main(int argc, char **argv)
{
 WpeContainLane lane;
 char err[FACE_SAY_MAX];
 int first = 0, rc;

 if (face_test_seams_start() != 0)
  return WPE_FACE_EXIT_USAGE;
 rc = wpe_face_parse(&lane, argc, argv, &first, err, sizeof err);
 if (rc == WPE_FACE_HELP) {
  fputs(WPE_FACE_USAGE, stdout);
  rc = 0;
 } else if (rc == WPE_FACE_BAD) {
  face_say(err);
  fputs(WPE_FACE_USAGE, stderr);
  rc = WPE_FACE_EXIT_USAGE;
 } else if (face_canonical_workspace(&lane) != 0) {
  face_say("--workspace: no such folder");
  rc = WPE_FACE_EXIT_NO_PLACE;
 } else {
  face_loop_prepare();
  rc = face_check(&lane);
  if (rc == 0) {
   face_report(&lane);
   face_credential_note(&lane);
   rc = face_run(&lane, argv + first);
  }
 }
 wpe_contain_lane_free(&lane);
 return rc;
}
