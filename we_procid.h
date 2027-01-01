/* we_procid.h -- the one owner of "which process is this pid now, and of which boot".
 *
 * A record of an editor that ended without its end (we_journal.c) names its editor by pid, start
 * time and boot.  Each of those facts is read from the system the editor runs on, and only
 * this owner knows how that system gives it.  The journal asks; nothing else reads them.
 *
 * Premise: the editor never ends its main thread alone (no product source calls pthread_exit),
 * so WPE_PROCID_ENDED, "the process has ended and nobody waited for it", means the whole process.
 *
 * What a fact the system cannot give is: a start of value 0, a boot word "" or WPE_PROCID_NO_BOOT,
 * a state of WPE_PROCID_UNKNOWN.  An unknown fact never makes an editor look dead or alive; the
 * checks that need it are left out and the others decide.
 */
#ifndef WE_PROCID_H
#define WE_PROCID_H

#include <stddef.h>
#include <sys/types.h>   /* pid_t */

#define WPE_PROCID_BOOT_MAX    64      /* the boot id the system gives, with its NUL */
#define WPE_PROCID_NO_BOOT     "-"     /* this system gives no boot id */
#define WPE_PROCID_NOT_COMPARED (-1)   /* same_start: a start is unknown or of another shape */

/* What the system says of a pid now.  GONE and UNKNOWN both mean "no start, no state": the
   table can leave out a process that runs (a hidden /proc), so only kill(pid, 0) says a pid
   does not exist. */
typedef enum {
 WPE_PROCID_RUNNING,
 WPE_PROCID_ENDED,     /* the whole process has ended and has not been waited for */
 WPE_PROCID_GONE,      /* the table has no such process */
 WPE_PROCID_UNKNOWN    /* this system has no reader, or it could not read */
} WpeProcidState;

/* A start time and the shape of the reader that gave it: shape 0 is the Linux tick count since
   the boot; value 0 is "not known".  Two starts are compared only when their shapes are equal. */
typedef struct {
 char               shape;
 unsigned long long value;
} WpeProcidStart;

typedef struct {
 WpeProcidState state;
 WpeProcidStart start;
} WpeProcid;

/* What the system says of @pid now: whether it runs and when it started.  A start the system
   does not give is value 0. */
void wpe_procid_read(long pid, WpeProcid *out);

/* Has every process of the group @pgid ended, with only entries nobody waited for left in the table?
   1 only when members were seen and all of them have ended, or where the system lists a group's
   members and the list is empty.  0 while one runs, for a group a walk over the table does not show,
   and whenever something could not be read (a hidden /proc): a group is never called ended on a doubt.  The user meets it where the first process waits for nobody (a container
   started without an init): what he stopped there is over, and does not hold his workspace for good.
   @runs is the caller's note of the member that ran at the last look, 0 at first: while that one runs a
   look reads one process, and only when it is over the whole table (tens of milliseconds on a busy machine).
   @except is a member that does not count (0 for none): the helper that stays in a command's group
   and ends by itself once it is alone there, so that a group holding only it has ended.
   Read on Linux, and on NetBSD and macOS, which give a group's members by one call (@runs is then
   only written); elsewhere the answer is 0. */
int  wpe_procid_group_ended(long pgid, long *runs, long except);

/* A word of this editor's own for the environment of a command, "@name<pid>.<start>.@count", so that
   what the command starts can be known by it.  @word: @n bytes.  0, or -1 (and "") where no program's
   environment can be read (all but Linux), where this editor's start is not known, or when it does
   not fit. */
int  wpe_procid_own_word(char *word, size_t n, const char *name, unsigned long count);

/* Was the process @pid, of this editor's user, started with the word @entry ("NAME=value") in its
   environment?  0 for the editor itself, for the first process, and whenever it cannot be read:
   nothing is taken on a doubt. */
int  wpe_procid_carries(long pid, const char *entry);

/* The processes that run, in another group than @except (0 for none), and carry @entry: at most
   @max of their numbers into @pids.  Return: how many.  One walk over the table. */
int  wpe_procid_tagged(const char *entry, long except, long *pids, int max);

/* The start of this editor, for the owner line of a record; value 0 when it is not known. */
void wpe_procid_own_start(WpeProcidStart *out);

/* A start as the word a record's owner line holds, and back.  On Linux the word is the bare
   decimal it has always been.  Off Linux it is the letter of the reader's shape and the decimal
   (f FreeBSD, n NetBSD, o OpenBSD, m macOS), so an editor that does not know the shape cannot
   read it as a Linux tick count and replay a record of an editor that still runs.  @word
   holds WPE_PROCID_START_MAX bytes at most.  _put: 0, or -1 when the shape is no shape or the
   word does not fit.  _take: 0, or -1 for a word that is no start. */
#define WPE_PROCID_START_MAX 24
int  wpe_procid_start_put(char *word, size_t n, const WpeProcidStart *s);
int  wpe_procid_start_take(const char *word, WpeProcidStart *out);

/* A decimal that fills the whole word, as a record writes it with %llu: digits only, no sign, no
   blank, not empty, at most ULLONG_MAX.  0 and the number, or -1.  The one reader of that grammar:
   the start word's digits and the journal's numbers (wpe_journal_u) are read by it, so a record
   number and a start are never read by two rules. */
int  wpe_procid_decimal_take(const char *s, unsigned long long *out);

/* Are two starts the start of one process?  1 or 0 when both are known and of one shape;
   WPE_PROCID_NOT_COMPARED when either is 0 or the shapes differ. */
int  wpe_procid_same_start(const WpeProcidStart *recorded, const WpeProcidStart *now);

/* The id of this boot: the kernel's id, WPE_PROCID_NO_BOOT where the system has none, "" when
   it could not be read this time. */
void wpe_procid_boot(char *out, size_t n);

/* Are two boot words the ids of two different boots?  1 only for two real ids that differ;
   "" and WPE_PROCID_NO_BOOT never say "different".  A boot word is the id and, in a pid namespace other
   than the first of the boot, a slash and that namespace's name ("<id>/pid:[4026532001]"): only the id is
   compared here. */
int  wpe_procid_other_boot(const char *recorded, const char *now);

/* Are two boot words of one boot but of two pid namespaces?  1 then: the pid in a record of another
   namespace is a number of another table, so nothing of the table may judge that editor gone. */
int  wpe_procid_other_world(const char *recorded, const char *now);

/* The inode of a pid namespace's name ("pid:[4026532001]" gives "4026532001") as a tag for a file name; "" for
   the first namespace of the boot, for no namespace and for a name that is not one.  @out: @n bytes. */
void wpe_procid_pidns_tag(const char *ns, char *out, size_t n);

/* The id of this machine, the same on every boot of it: /etc/machine-id on Linux.  "" where the system gives
   none or it cannot be read (the machine then "cannot be told", and nothing may be judged gone by it).  Two
   machines that share a host name have two ids, and a machine with a new boot has the same one. */
#define WPE_PROCID_MACHINE_MAX 64
void wpe_procid_machine(char *out, size_t n);

/* The one judge of what is an id: @raw as the system gives it (a trailing line end is ignored) is taken when it
   is 32 hex digits, with the dashes of a uuid taken out, that are not all one digit.  @out (at least 33 bytes)
   receives them in lower case.  0, or -1 for what many machines share ("uninitialized", "-", empty, zeros,
   fffff...) or what is no id.  Linux, macOS and the BSDs all pass through it. */
int  wpe_procid_machine_take(const char *raw, char *out, size_t n);

/* The pid namespace this process lives in, as the system names it ("pid:[4026531836]" on Linux); "" where the
   system has none.  Only the same boot's names are comparable: a number repeats across machines and boots. */
void wpe_procid_namespace(char *out, size_t n);

/* A process somebody else told of and that is not this editor's child: its number, and when it
   started, as the system said at the telling.  The number alone can be another program's by the
   time it is used. */
typedef struct {
 long           pid;
 WpeProcidStart start;
} WpeProcidMark;

#define WPE_PROCID_UNPINNED (-1)   /* nothing holds the process: every look and send compares the start */
#define WPE_PROCID_ANOTHER  (-2)   /* the mark names nobody now: nothing is ever sent */

/* The mark of the process @pid names now; to be taken where the number is heard. */
void wpe_procid_mark(long pid, WpeProcidMark *out);

/* Hold what the mark names, for later sends: a descriptor the caller closes (close-on-exec),
   which cannot come to mean another process; WPE_PROCID_UNPINNED where the system has no such
   hold and the number still names the marked process; else WPE_PROCID_ANOTHER, also when the
   start cannot be read or compared. */
int  wpe_procid_hold_marked(const WpeProcidMark *mark);

/* Hold the process @pid, named by wpe_procid_tagged, if it carries @entry once it is held, and mark
   it in @mark: a descriptor the caller closes, else WPE_PROCID_ANOTHER, also where the system has no
   such hold.  What is held is what was asked, whatever became of the number since the walk. */
int  wpe_procid_hold_tagged(long pid, const char *entry, WpeProcidMark *mark);

/* Send @sig to @target, a process or, negated, a group, as kill() does: 0 when it was sent, else -1
   and errno.  SIGKILL is sent again for some hundredths of a second where the system loses one that
   comes while the program is being replaced (NetBSD), so what the user ended does not run on.  The
   caller knows that the number is its own to signal.  Async-signal-safe. */
int  wpe_procid_kill(pid_t target, int sig);

/* The moment between two looks, or two signals, while a process replaces its program.
   Async-signal-safe. */
void wpe_procid_exec_pause(void);

/* Send @sig to the marked process, @held as wpe_procid_hold_marked gave it: 0 when it was sent,
   -1 when nothing was. */
int  wpe_procid_signal_marked(const WpeProcidMark *mark, int held, int sig);

/* Is the marked process still in the table?  Sends nothing. */
int  wpe_procid_marked_there(const WpeProcidMark *mark, int held);

/* Send @sig through the descriptor @held alone, and nothing without one.  Async-signal-safe. */
int  wpe_procid_signal_held(int held, int sig);

/* Does the marked process still run?  0 also for one that has ended and waits, and when its start
   cannot be compared. */
int  wpe_procid_marked_runs(const WpeProcidMark *mark);

#endif /* WE_PROCID_H */
