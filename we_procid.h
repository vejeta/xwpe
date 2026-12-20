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

/* The start of this editor, for the owner line of a record; value 0 when it is not known. */
void wpe_procid_own_start(WpeProcidStart *out);

/* Are two starts the start of one process?  1 or 0 when both are known and of one shape;
   WPE_PROCID_NOT_COMPARED when either is 0 or the shapes differ. */
int  wpe_procid_same_start(const WpeProcidStart *recorded, const WpeProcidStart *now);

/* The id of this boot: the kernel's id, WPE_PROCID_NO_BOOT where the system has none, "" when
   it could not be read this time. */
void wpe_procid_boot(char *out, size_t n);

/* Are two boot words the ids of two different boots?  1 only for two real ids that differ;
   "" and WPE_PROCID_NO_BOOT never say "different". */
int  wpe_procid_other_boot(const char *recorded, const char *now);

#endif /* WE_PROCID_H */
