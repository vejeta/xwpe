/* we_contain_proto.h -- what the editor and the helper inside a sandbox say
 * to each other.
 *
 * A command held in its own namespaces runs under a small helper
 * (xwpe-contain) that is the first process of the sandbox.  The editor and
 * the helper talk over one socket pair that the helper reads and writes on
 * its standard input: the pasta wrapper closes every other descriptor, so
 * the standard input is the one channel that reaches the helper whatever
 * wraps it.
 *
 *  editor -> helper: one byte, the number of a signal to send to the
 *                    command's group.  The polite end of a command is a byte
 *                    here, never a signal to the wrapper, because a signal to
 *                    the wrapper ends the sandbox at once and the command
 *                    never gets to catch it.
 *  helper -> editor: ints.  STARTED once the program was executed, then when
 *                    the command ended its raw wait status.  The wrapper's own
 *                    exit status says "exit 139" for a command that died of a
 *                    segmentation fault; this one says "killed by signal 11".
 *                    A start that did not run the command is told by one word
 *                    instead (NORUN with an errno, or REFUSED with the missing
 *                    holds), below.
 *  the editor closes its end (it died, or gave the command up): the helper
 *                    ends the command's group with SIGKILL and exits.
 *
 * Plain C with no editor header: the helper includes it.
 */
#ifndef WE_CONTAIN_PROTO_H
#define WE_CONTAIN_PROTO_H

#include <errno.h>
#include <stddef.h>
#include <string.h>

/* The helper's own command line: xwpe-contain --stage2 -- PROGRAM ARGS... */
#ifndef WPE_CONTAIN_HELPER_NAME       /* a sanitizer build names its own (tests/run-tests.sh) */
#define WPE_CONTAIN_HELPER_NAME   "xwpe-contain"
#endif
#define WPE_CONTAIN_HELPER_STAGE2 "--stage2"
#define WPE_CONTAIN_HELPER_SEP    "--"

/* The channel is the helper's standard input. */
#define WPE_CONTAIN_CHANNEL_FD 0

/* The exit status of a helper that ended because its command could not be run. */
#define WPE_CONTAIN_HELPER_EXEC_FAILED 127
/* The exit status of a helper that could not put the restrictions of its
   profile on itself: the command is not run un-restricted. */
#define WPE_CONTAIN_HELPER_LOCK_FAILED 126

/* The helper's other mode: print what it can restrict and end. */
#define WPE_CONTAIN_HELPER_PROBE "--probe"

/* What `xwpe-contain --probe` prints, one line: the editor asks the helper
   itself, so what it reports is what the helper will do inside the sandbox.
       landlock=<abi|0> seccomp=<libseccomp|table|none> held=<holds>
       [net=<words>] [ipc=<words>] [lacks=<rights>]
   `held` is what the helper measured on a child of its own with the profile of
   the no-bwrap step (see the holds below), not what a version number promises;
   the words after it are what the report prints, computed here so the editor
   never reads a version number itself.
   (an --abi-max N before it caps the ABI, to imitate an older kernel). */
#define WPE_CONTAIN_PROBE_LANDLOCK "landlock="
#define WPE_CONTAIN_PROBE_SECCOMP  "seccomp="
#define WPE_CONTAIN_PROBE_HELD     "held="
#define WPE_CONTAIN_PROBE_NET      "net="
#define WPE_CONTAIN_PROBE_IPC      "ipc="
#define WPE_CONTAIN_PROBE_LACKS    "lacks="        /* the rights the version lacks, for a profile that asks no network */
#define WPE_CONTAIN_PROBE_LACKS_NS "lacks-ns="     /* ... and for one whose network is a namespace's business */

/* A start's refusal travels over the channel as an int that no wait status can
   be: the flag is above every bit of a wait status, the low bits are the holds
   that were missing.  A command cannot write on the channel (it has no
   descriptor for it), so only the helper can say "refused" this way, and a
   command that merely exits 126 is not taken for one. */
#define WPE_CONTAIN_REFUSED_FLAG 0x40000000
#define WPE_CONTAIN_REFUSED_HOLDS_MASK 0xffff

/* The two other words only the helper writes, each above every wait status
   and below the refused flag:

     STARTED  the command's program was executed.  Written once, before the
              command's wait status, so a channel that holds a status but no
              STARTED cannot be a command that ran, and a channel that holds
              STARTED but no status is a command that ran and whose end was
              not seen (the helper was killed).
     NORUN    the helper could not execute the program (or fork for it).  The
              low bits are the errno.  Written instead of STARTED.

   With --layer-lock the command may be started once more when the helper said nothing, so there STARTED
   is written before the command's process is made (NORUN may then follow it and wins): a channel with no
   word means that there was never a command.

   The editor reads the words after the helper has ended and writes the
   sentence of a start that did not run the command itself
   (wpe_contain_outcome_text): the helper's own sentences below go to the
   helper's stream, never into what a command's result holds. */
#define WPE_CONTAIN_STARTED_FLAG 0x10000000
#define WPE_CONTAIN_NORUN_FLAG   0x20000000
#define WPE_CONTAIN_NORUN_ERRNO_MASK 0xffff

/* A place of the sandbox that is not the folder the editor planned.  The editor lists the identity
   of every place the host's tree gives the sandbox as one option each:

     --same DEV:INO:PATH

   in the order of the plan's list of pins.  Before it does anything else the helper opens each PATH
   inside the sandbox the way the editor did (we_pin.h) and compares the device and inode.  A
   difference means a program replaced the place between the plan and the mount: the helper writes
   CHANGED with the number (from 0) of the first entry that differs and ends, and the command is not
   run.  The word is above every wait status (16 bits), above no other flag and below STARTED, and
   only the helper can write it.  The number has 16 bits, so a view of more places than
   WPE_CONTAIN_SAME_MAX is refused when it is planned. */
#define WPE_CONTAIN_OPT_SAME         "--same"
#define WPE_CONTAIN_CHANGED_FLAG     0x08000000
#define WPE_CONTAIN_CHANGED_MASK     0xffff
#define WPE_CONTAIN_SAME_MAX         (WPE_CONTAIN_CHANGED_MASK + 1)

/* A held start.  An overlay's lower folder cannot be told from inside the sandbox, so the editor
   watches the way to it (we_contain_hold.h) and the helper waits for the editor's word:

     --hold   after every check of its own passed, and before it puts the restrictions on itself or
              runs anything, the helper writes READY and reads one order from the channel.

   The order is one byte, above every signal number so the helper's other reader never takes it for a
   signal: GO lets the command start, ABORT (or the end of the channel, the editor's death) ends the
   helper at once with no word, so the start is an unstarted one that the editor names itself.  READY
   is above every wait status and below CHANGED; only the helper writes it. */
#define WPE_CONTAIN_OPT_HOLD       "--hold"

/* --parent-first   the editor says that it is process 1 itself, the only program of a container
              (`docker run -it image wpe`).  Without the word a parent numbered 1 may be the adopter
              of a helper whose editor is gone, and the helper then ends its command's group only
              (wpe_contain_end_all_allowed). */
#define WPE_CONTAIN_OPT_PARENT_FIRST "--parent-first"

/* --layer-lock PATH   the sandbox mounts the session's layer over the build tools' caches.  The helper
              takes a shared lock on PATH, the editor's lock file bound read-only into the sandbox,
              and keeps it on a descriptor no command gets or can reach for as long as the sandbox
              lives.  The editor gives that layer to no second sandbox while the lock is held.  A
              helper that cannot take it starts nothing and ends with no word. */
#define WPE_CONTAIN_OPT_LAYER_LOCK   "--layer-lock"

/* Where the editor binds that lock file inside the sandbox. */
#define CONTAIN_LAYER_LOCK_INSIDE    "/dev/.xwpe-layer-lock"

/* --sweep DEV INO PATH   outside any sandbox: remove the folder at PATH, the one with that device and
              inode, however many entries it holds.  The program answers at once and goes on by itself. */
#define WPE_CONTAIN_HELPER_SWEEP     "--sweep"

/* A hosted engine's start.  The engine keeps its own standard input, output and signals, so the
   helper has no channel to it and does not stand between it and its parent:

     --exec   after the --same entries were compared inside the view, the helper becomes the program
              itself (exec), with nothing restricted and nothing changed.  A place that differs, or
              too few descriptors to compare them all, ends the start: the helper says which place
              on its standard error and exits with WPE_CONTAIN_HELPER_LOCK_FAILED, and the engine
              never starts. */
#define WPE_CONTAIN_OPT_EXEC       "--exec"
/*     --no-abstract   with --exec, for an engine in the user's own network: the helper first keeps itself from
              the abstract sockets made outside the sandbox (the desktop's, a bus), where the kernel can;
              where it can and fails, the engine does not start. */
#define WPE_CONTAIN_OPT_NO_ABSTRACT "--no-abstract"
#define WPE_CONTAIN_READY_FLAG     0x04000000
#define WPE_CONTAIN_ORDER_GO       0xa1
#define WPE_CONTAIN_ORDER_ABORT    0xa2

/* The helper's sentences about a command it did not run.  One text: the
   helper says them on its own stream, the editor builds the result of a start
   that did not run the command from them, and a child the editor starts
   without a sandbox says "cannot run" with the same words. */
#define WPE_CONTAIN_SAY_NO_LOCK "cannot hold the command: the restrictions could not be put on it, so it is not run\n"
#define WPE_CONTAIN_SAY_NOT_HELD "cannot hold the command: this system does not hold "
#define WPE_CONTAIN_SAY_NOT_HELD_END " for it (the sandbox's floor), so it is not run\n"
#define WPE_CONTAIN_SAY_NO_RUN "cannot run "
#define WPE_CONTAIN_SAY_NO_RUN_END ": "

/* The helper's own streams.  Every program the sandbox puts before the command
   (the network wrapper, the route shell, bubblewrap, the helper) writes its
   words on the descriptor 2 it was started with: the helper stream, which the
   editor reads apart and sends to its trace.  The command's own standard error
   is put somewhere else by the helper's last step before the program runs:

     --err-out   a copy of its standard output (the one stream a result reads)
     --err-null  /dev/null
     --err-own   the descriptor 2 it was started with, after one byte
                 WPE_CONTAIN_ERRORS_MARK written on it just before the exec

   With --err-own the editor reads descriptor 2 itself and shows what the
   command writes there: the bytes before the first mark are the sandbox's
   words (they go to the trace), all after it are the command's, a later mark
   byte included.  Without a sandbox there is no mark and every byte is the
   command's.

   No option: the command keeps the descriptor 2 it was started with (a
   helper run by hand).  --say-mark N makes the helper write N fixed lines on
   its own stream before the command starts: the test seam that shows words
   of the sandbox stay out of a result. */
#define WPE_CONTAIN_OPT_ERR_OUT   "--err-out"
#define WPE_CONTAIN_OPT_ERR_NULL  "--err-null"
#define WPE_CONTAIN_OPT_ERR_OWN   "--err-own"
#define WPE_CONTAIN_ERRORS_MARK   '\036'
#define WPE_CONTAIN_ERRORS_MARK_OCTAL "\\036"  /* the same byte, as a shell's printf takes it */
#define WPE_CONTAIN_OPT_SAY_MARK  "--say-mark"
#define WPE_CONTAIN_MARK_LINE     "xwpe-contain: a word of the sandbox's own\n"

/* The Landlock version that first gave each right the profile uses. */
#define WPE_LOCK_ABI_REFER      2
#define WPE_LOCK_ABI_TRUNCATE   3
#define WPE_LOCK_ABI_NET_TCP    4
#define WPE_LOCK_ABI_IOCTL_DEV  5
#define WPE_LOCK_ABI_SCOPE      6
#define WPE_LOCK_ABI_UNIX_PATH  9
#define WPE_LOCK_ABI_NET_UDP    10

/**
 * wpe_contain_lost_text - The Landlock rights an older kernel lacks.
 * @abi: the Landlock version in use (0: none); @net_off: the profile asks for
 * no network; @out, @n: receive the names, comma separated, or "".
 *
 * The one place that knows which version gave which right, so the report the
 * user reads ("landlock=2 lacks truncate,ioctl-dev,...") and the helper agree.
 * The rights are those the profile uses: the network ones only when it asks
 * for no network.
 */
static inline void wpe_contain_lost_text(int abi, int net_off, char *out, size_t n)
{
 static const struct { int abi; int net; const char *name; } rights[] = {
  { WPE_LOCK_ABI_REFER, 0, "refer" }, { WPE_LOCK_ABI_TRUNCATE, 0, "truncate" },
  { WPE_LOCK_ABI_NET_TCP, 1, "tcp" }, { WPE_LOCK_ABI_IOCTL_DEV, 0, "ioctl-dev" },
  { WPE_LOCK_ABI_SCOPE, 0, "scope" }, { WPE_LOCK_ABI_UNIX_PATH, 0, "unix-path" },
  { WPE_LOCK_ABI_NET_UDP, 1, "udp" }
 };
 size_t i, used = 0;

 if (n == 0)
  return;
 out[0] = '\0';
 if (abi <= 0)
  return;
 for (i = 0; i < sizeof rights / sizeof rights[0]; i++) {
  size_t len, need;

  if (abi >= rights[i].abi || (rights[i].net && !net_off))
   continue;
  len = strlen(rights[i].name);
  need = used + len + 1;            /* the name and the end of the text */
  if (used)
   need++;                          /* and the comma before it */
  if (need > n)
   break;
  if (used)
   out[used++] = ',';
  memcpy(out + used, rights[i].name, len + 1);
  used += len;
 }
}

/* ---- the floor of each step: what a command needs held before it may run ----------

   One table, one judge.  A step of the ladder (the namespaces, or the helper
   alone) lists the holds a command needs before it may run there; the helper
   puts the restrictions on, measures what it holds, and asks the judge
   wpe_contain_floor_missing.  A start either holds its floor and what it asked
   for, or is refused: there is no third outcome (a lower step chosen for that
   start, or "run with what the kernel has").  Every other reader (the editor's
   gate, the report, the status row) reads what the judge reads; a version
   number is an input of wpe_contain_predict and nobody else's. */

/* The holds.  Each is one sentence a test can try to break. */
#define WPE_HOLD_OUTSIDE   (1u << 0)   /* no file outside the view can be read, written, created, truncated, renamed or linked */
#define WPE_HOLD_INSIDE_RO (1u << 1)   /* a place the view names read-only inside a writable one cannot be changed by any name */
#define WPE_HOLD_NET_OFF   (1u << 2)   /* (asked) no TCP, UDP, raw, SCTP or other network socket works */
#define WPE_HOLD_HOST_IPC  (1u << 3)   /* no host unix socket, shared memory or message queue is reachable */
#define WPE_HOLD_SIGNAL    (1u << 4)   /* no process that is not its own can be signalled */
#define WPE_HOLD_TERMINAL  (1u << 5)   /* no terminal can be opened and none is held as a descriptor */
#define WPE_HOLD_FILTER    (1u << 6)   /* the system call filter is on (io_uring, a foreign call table, ptrace, mounts) */
#define WPE_HOLD_NNP       (1u << 7)   /* running a file never gains privileges */
#define WPE_HOLD_LIFETIME  (1u << 8)   /* nothing the command started outlives it */

/* The steps that have a floor. */
#define WPE_STEP_NAMESPACES 0
#define WPE_STEP_NOBWRAP    1
#define WPE_STEP_COUNT      2

/* The step's floor.  The namespaces step's walls are the namespaces
   themselves, proved when the system is probed; the helper's layer there is a
   second wall that reports what it holds and refuses nothing.  The step
   without bubblewrap has only the helper, so each of its holds is a
   requirement. */
static inline unsigned wpe_contain_floor(int step)
{
 static const unsigned floor_of[WPE_STEP_COUNT] = {
  0,
  WPE_HOLD_OUTSIDE | WPE_HOLD_INSIDE_RO | WPE_HOLD_HOST_IPC | WPE_HOLD_SIGNAL | WPE_HOLD_TERMINAL |
  WPE_HOLD_FILTER | WPE_HOLD_NNP | WPE_HOLD_LIFETIME
 };

 if (step < 0 || step >= WPE_STEP_COUNT)
  return ~0u;
 return floor_of[step];
}

/** The first process of a process namespace, and of a machine: nothing of the user's is its child's sibling. */
#define WPE_CONTAIN_INIT_PID 1

/**
 * wpe_contain_witness_proved - Did a witness show that the signal scope is on?
 * @control: what kill(witness, 0) gave before the restrictions went on (0 or
 * an errno); @after: what it gave once they were on.
 * Return: 1 only when the witness could be signalled before and was refused
 * with EPERM after.
 *
 * The witness is a process of the same user that stays outside the helper's
 * domain.  Only the signal scope of Landlock can refuse the helper a signal to
 * it, so the refusal proves the scope.  An EPERM that was already there before
 * (the target belonged to root or to another user) proves nothing and is not
 * taken for it: that mistake is what let a "signal held" be measured against
 * a parent that was root's.
 */
static inline int wpe_contain_witness_proved(int control, int after)
{
 return control == 0 && after == EPERM;
}

/**
 * wpe_contain_end_all_allowed - May the helper end every process it can signal?
 * @step: the step; @held: the holds this very helper proved on itself;
 * @witnessed: the witness proof of wpe_contain_witness_proved, made by this
 * helper on itself; @ppid: its parent's number now; @start_ppid: its parent's
 * number when it started; @first_editor: the editor said that it is the first
 * process itself (WPE_CONTAIN_OPT_PARENT_FIRST).
 * Return: 1 only for the step without namespaces, with the signal scope shown
 * by the witness, the lifetime hold, and the same parent it started with
 * (which is not the first process, unless the editor said it is that one).
 *
 * What it protects the user from: kill(-1) reaches every process the sender
 * may signal, and without the scope that is all of the user's programs, the
 * desktop included.  A helper whose parent has gone has lost the editor that
 * would show the command's end to the user, so it ends its command's group
 * only and leaves the rest of the processes alone.  The parent is compared
 * with the one the helper started with: the adopter of an orphan is the first
 * process, or a user subreaper (a desktop session) whose number is above 1.
 * An editor that is the only program of a container is the first process, and
 * no helper of its outlives it: the kernel ends everything there with it.
 */
static inline int wpe_contain_end_all_allowed(int step, unsigned held, int witnessed, int ppid, int start_ppid,
                                              int first_editor)
{
 const unsigned need = WPE_HOLD_SIGNAL | WPE_HOLD_LIFETIME;
 const int lowest = first_editor ? WPE_CONTAIN_INIT_PID : WPE_CONTAIN_INIT_PID + 1;

 return step == WPE_STEP_NOBWRAP && (held & need) == need && witnessed && ppid >= lowest && ppid == start_ppid;
}

static const struct { unsigned bit; const char *name; } wpe_contain_hold_names[] = {
 { WPE_HOLD_OUTSIDE, "outside" }, { WPE_HOLD_INSIDE_RO, "inside-ro" }, { WPE_HOLD_NET_OFF, "net-off" },
 { WPE_HOLD_HOST_IPC, "host-ipc" }, { WPE_HOLD_SIGNAL, "signal" }, { WPE_HOLD_TERMINAL, "terminal" },
 { WPE_HOLD_FILTER, "filter" }, { WPE_HOLD_NNP, "nnp" }, { WPE_HOLD_LIFETIME, "lifetime" }
};
#define WPE_HOLD_NAME_COUNT ((int)(sizeof wpe_contain_hold_names / sizeof wpe_contain_hold_names[0]))
#define WPE_HOLDS_TEXT_MAX 96

/**
 * wpe_contain_holds_text - The holds of a set as words, comma separated.
 * @h: the set; @out, @n: receive the text ("" for none), cut at a whole word.
 *
 * What the user reads in the report and in the refusal row, so a hold is named
 * the same way wherever it appears.
 */
static inline void wpe_contain_holds_text(unsigned h, char *out, size_t n)
{
 size_t used = 0;
 int i;

 if (n == 0)
  return;
 out[0] = '\0';
 for (i = 0; i < WPE_HOLD_NAME_COUNT; i++) {
  size_t len = strlen(wpe_contain_hold_names[i].name);

  if (!(h & wpe_contain_hold_names[i].bit))
   continue;
  if (used + len + 2 > n)
   break;
  if (used)
   out[used++] = ',';
  memcpy(out + used, wpe_contain_hold_names[i].name, len + 1);
  used += len;
 }
}

/**
 * wpe_contain_holds_parse - The set that a comma separated word list names.
 * @text: words up to a space, a newline or the end; a word that is no hold is ignored.
 *
 * The editor reads the helper's `held=` words with this, so a hold the helper
 * did not name is not held.
 */
static inline unsigned wpe_contain_holds_parse(const char *text)
{
 unsigned h = 0;
 int i;

 while (*text && *text != ' ' && *text != '\n') {
  size_t word = 0;

  while (text[word] && text[word] != ',' && text[word] != ' ' && text[word] != '\n')
   word++;
  for (i = 0; i < WPE_HOLD_NAME_COUNT; i++)
   if (strlen(wpe_contain_hold_names[i].name) == word &&
       strncmp(text, wpe_contain_hold_names[i].name, word) == 0)
    h |= wpe_contain_hold_names[i].bit;
  text += word;
  if (*text == ',')
   text++;
 }
 return h;
}

/**
 * wpe_contain_floor_missing - The judge: which holds a start lacks.
 * @step: the step; @asked: the holds the start asked for beyond the floor;
 * @held: what the helper measured; @out, @n: receive the missing ones as words.
 * Return: the missing holds as a set (0 when the start may run).
 */
static inline unsigned wpe_contain_floor_missing(int step, unsigned asked, unsigned held, char *out, size_t n)
{
 unsigned missing = (wpe_contain_floor(step) | asked) & ~held;

 if (out)
  wpe_contain_holds_text(missing, out, n);
 return missing;
}

/**
 * wpe_contain_predict - The holds a Landlock version and a filter can give.
 * @abi: the version in use (0: none); @filter: a system call filter is there;
 * @fs: the profile restricts the files (the rules were loaded).
 * Return: the set of holds, not counting the ones no kernel version decides
 * (the lifetime, the privileges).
 *
 * The one place that knows which version gave which hold, as the lost-rights
 * text above is for the rights: signals and the abstract sockets need the
 * scopes of version 6; the file holds need truncation (3) and no
 * folder rule for the devices; the network and the host's other sockets and
 * shared memory need the filter.  Below the floor's version no filter can make
 * up for it: a filter cannot tell whose process a kill names.
 */
static inline unsigned wpe_contain_predict(int abi, int filter, int fs)
{
 unsigned h = 0;

 if (fs && abi >= WPE_LOCK_ABI_TRUNCATE)
  h |= WPE_HOLD_OUTSIDE | WPE_HOLD_INSIDE_RO | WPE_HOLD_TERMINAL;
 if (abi >= WPE_LOCK_ABI_SCOPE)
  h |= WPE_HOLD_SIGNAL;
 if (fs && abi >= WPE_LOCK_ABI_SCOPE && filter)
  h |= WPE_HOLD_HOST_IPC;
 if (filter)
  h |= WPE_HOLD_FILTER | WPE_HOLD_NET_OFF;
 return h;
}

/**
 * wpe_contain_net_word - How the network is held, for the report.
 * @abi: the version in use.  Return: the word after `net=`.
 */
static inline const char *wpe_contain_net_word(int abi)
{
 if (abi >= WPE_LOCK_ABI_NET_UDP)
  return "off";
 if (abi >= WPE_LOCK_ABI_NET_TCP)
  return "off(tcp-landlock,udp-seccomp)";
 return "off(seccomp)";
}

/**
 * wpe_contain_ipc_word - How the host's sockets are held, for the report.
 * @abi: the version in use.  Return: the word after `ipc=`.
 */
static inline const char *wpe_contain_ipc_word(int abi)
{
 if (abi >= WPE_LOCK_ABI_UNIX_PATH)
  return "landlock-scope";
 return "seccomp-no-unix";
}

/* The keeper's mode (xwpe-keep.c): xwpe-contain --keep <group> [<word>], a
   member of the group of an assistant's command.  <word> is what the command
   carries in its environment (WPE_KEEP_WORD_NAME and a value of its own),
   where it has one.  The editor holds one end of a socket
   pair and the keeper the other, on WPE_KEEP_FD.  The program that was
   started forks the keeper, writes the keeper's pid on it (a pid_t) and ends
   with status 0, so its starter has no child left when it goes on.
     editor -> keeper, one byte each:
       a signal's number: send it to the group, and to what of its session
                     took a group of its own;
       WPE_KEEP_ASK: is anybody left but you?  With members, in its group or
                     in one of their own in its session, it answers
                     WPE_KEEP_MEMBERS; alone it answers WPE_KEEP_ALONE and
                     ends.  That answer is final: a look at the group would not
                     show what left it.  A keeper with a <word> answers the
                     same, whatever still carries the word elsewhere, and
                     stays until it is let go: the editor looks for that
                     itself, and it is to end with the editor;
       WPE_KEEP_LET_GO: the group is let go: it ends and signals nothing;
       WPE_KEEP_NOTE: with it comes an open file (SCM_RIGHTS), in the place of
                     one that came before: when the editor is gone the keeper
                     adds a line there, and one more when nothing of the
                     command that it can see is left (we_ai_gone.h).  Alone it
                     takes the last file back: no run is open;
       WPE_KEEP_NOTE_OWN: the same with the file of this command alone, while
                     no run is open.  The keeper then sleeps until the next
                     order, where with a run's file it looks several times a
                     second whether the editor is there.
     The editor's end closes with no let go: the editor is gone, and the keeper
     ends the group, and what carries the word outside it (SIGTERM, then
     SIGKILL after the grace). */
#define WPE_CONTAIN_HELPER_KEEP "--keep"
#define WPE_KEEP_WORD_NAME "XWPE_START="
#define WPE_KEEP_FD       3
#define WPE_KEEP_ASK      'q'
#define WPE_KEEP_MEMBERS  'm'
#define WPE_KEEP_ALONE    'a'
#define WPE_KEEP_LET_GO   0
#define WPE_KEEP_NOTE     0xf0          /* above every signal's number */
#define WPE_KEEP_NOTE_OWN 0xf1
#define WPE_KEEP_GRACE_MS      1000     /* what a command has to end once its editor has gone */
#define WPE_KEEP_GRACE_STEP_MS 50       /* and how often the keeper looks meanwhile */

/**
 * wpe_keep_main - Run as the keeper of a group.
 * @argc, @argv: the helper's own command line.
 * Return: the helper's exit status, 2 when the line is not a keeper's or the
 * process is not in the group it names.
 */
int wpe_keep_main(int argc, char **argv);

/** wpe_sweep_main - `--sweep`: start the removal of a folder of the editor's and answer at once (xwpe-sweep.c). */
int wpe_sweep_main(int argc, char **argv);

#endif /* WE_CONTAIN_PROTO_H */
