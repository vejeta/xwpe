/* we_runhash.h -- what a run did to files git does not show.
 *
 * The review lists what git says changed.  Two kinds of file escape that list:
 * a file git ignores that one of your tools runs anyway (husky keeps its
 * helper in .husky/_ and ignores it), and the files that decide how the
 * editor's own git behaves (attributes files, the config files git reads).
 * This is the one record of both.  At the checkpoint each file is noted with
 * its kind of object, its size and a SHA-256 of its content; at the review the
 * same paths, and any new ones, are noted again and judged against it.
 *
 * It reads files and links only: a pipe or a device planted at a name is
 * recorded as "something else" and never opened, so noting a file cannot stop
 * the editor.  Plain C, no editor header but the read and seen owners': a unit
 * test links it with we_read.c and we_seen.c. */
#ifndef WE_RUNHASH_H
#define WE_RUNHASH_H

#include <stddef.h>
#include <stdint.h>

/* The most of a file that is hashed, whole.  A larger one is never compared:
   it is recorded as WPE_RUNHASH_UNCOMPARED and always judged changed, so a
   change anywhere in it (its tail included) is a review row.  The cap is read
   through wpe_runhash_content_max, which a test may lower with the variable
   named below. */
#define WPE_RUNHASH_CONTENT_MAX (64 * 1024 * 1024)
#define WPE_RUNHASH_CAP_VARIABLE "XWPE_AI_RUNHASH_CAP"
size_t wpe_runhash_content_max(void);

/* Room for the hexadecimal digest and its end. */
#define WPE_RUNHASH_HEX 65

/* Why a path is in the record. */
typedef enum {
 WPE_RUNHASH_MARKED,   /* a file git ignores that a tool of yours runs: a change is a review row */
 WPE_RUNHASH_STEERS    /* an attributes file or a config file git reads: a change steers the editor's own git */
} WpeRunHashClass;

/* What was at the path. */
typedef enum {
 WPE_RUNHASH_ABSENT,   /* nothing there */
 WPE_RUNHASH_FILE,     /* a regular file; size and digest of its content */
 WPE_RUNHASH_LINK,     /* a link; the digest is of its target text */
 WPE_RUNHASH_OTHER,    /* a folder, a pipe, a device: noted, never opened */
 WPE_RUNHASH_UNCOMPARED/* a regular file larger than the cap: not hashed, always judged changed */
} WpeRunHashState;

typedef struct WpeRunHash {
 char *path;
 WpeRunHashClass cls;
 WpeRunHashState state;
 unsigned long long size;
 char hex[WPE_RUNHASH_HEX];
} WpeRunHash;

typedef struct WpeRunHashes {
 WpeRunHash *v;
 size_t n, cap;
 int cut;                  /* a part of the project was not looked at: a path missing here may have been there */
} WpeRunHashes;

/* What the review says about one path, against the checkpoint's record. */
typedef enum {
 WPE_RUNHASH_SAME,         /* as it was (absent then and now included) */
 WPE_RUNHASH_CHANGED,      /* there then and now, another object or other content */
 WPE_RUNHASH_NEW,          /* absent then, there now */
 WPE_RUNHASH_GONE,         /* there then, absent now */
 WPE_RUNHASH_UNRECORDED    /* never noted at the checkpoint, and there now: its place is new */
} WpeRunHashJudgement;

void wpe_runhash_init(WpeRunHashes *h);
void wpe_runhash_free(WpeRunHashes *h);

/* Note the path as it is now.  Noting a path twice keeps the first note (and
   the stronger class, STEERS).  0, or -1 out of memory. */
int wpe_runhash_note(WpeRunHashes *h, const char *path, WpeRunHashClass cls);

/* Add a note that was made earlier and written down (its fields are copied).  0, or -1 out of memory. */
int wpe_runhash_add(WpeRunHashes *h, const WpeRunHash *e);

/* The note of @path, or NULL. */
const WpeRunHash *wpe_runhash_find(const WpeRunHashes *h, const char *path);

/* Judge a note taken now (@now) against the checkpoint's record @then. */
WpeRunHashJudgement wpe_runhash_judge(const WpeRunHashes *then, const WpeRunHash *now);

/* The digest of @len bytes as 64 hexadecimal digits in @hex (WPE_RUNHASH_HEX bytes). */
void wpe_runhash_sha256_hex(const void *data, size_t len, char *hex);

/* The same digest in three steps, for a file read a block at a time and never held whole:
   the review's identity of a file and the check at `c` digest it as it is copied.  The state
   is the caller's to hold; it is not to be read or changed except by the three calls. */
#define WPE_RUNHASH_BLOCK 64
typedef struct {
 uint32_t h[8];
 uint64_t bits;
 unsigned char block[WPE_RUNHASH_BLOCK];
 size_t used;
} WpeRunHashStream;
void wpe_runhash_stream_begin(WpeRunHashStream *s);
void wpe_runhash_stream_add(WpeRunHashStream *s, const void *data, size_t len);
void wpe_runhash_stream_hex(WpeRunHashStream *s, char *hex);

#endif /* WE_RUNHASH_H */
