/* we_ai_loop.h -- how an agent run notices that it is going round in circles.
 *
 * A local model that cannot find what it looks for asks for the same read
 * again and again, or reads for twenty turns and never writes.  This owner
 * keeps a short memory of the run's tool calls, says when a read repeats one
 * made before anything was written and while its files are as they were (so
 * it is answered without being run), when a file was read again under another
 * range and showed the same text, when a command printed the same thing twice
 * with no write between, when the run is stuck, and when it has read enough.
 * The agent's run, a plan's study and a hosted engine's turn all use it.  It holds no editor state
 * and knows no tool names (the caller says what kind of tool a call is), so
 * every figure here is checked by a unit test.
 */
#ifndef WE_AI_LOOP_H
#define WE_AI_LOOP_H

#include <stddef.h>

/* The characters of a command's argument that make its signature (a read's
 * signature holds every character); runs of white space count as one space
 * first. */
#define WPE_AI_LOOP_SIG_CHARS   300
/* Calls remembered. */
#define WPE_AI_LOOP_RING        10
/* A pure read is a repeat when the same one was made in the last this many calls. */
#define WPE_AI_LOOP_RECENT      6
/* The run is stuck after this many calls in a row (the first one made, every
 * later one a counted repeat), or after WPE_AI_LOOP_STUCK_OF counted repeats
 * among the remembered calls. */
#define WPE_AI_LOOP_STUCK_RUN   4
#define WPE_AI_LOOP_STUCK_OF    6
/* Reading stagnates when this many of the last WPE_AI_LOOP_WINDOW calls look
 * at files and none wrote. */
#define WPE_AI_LOOP_WINDOW      15
#define WPE_AI_LOOP_READS       8

/* What the model reads when a read is not run again, and when a command
 * printed what it printed before. */
#define WPE_AI_LOOP_SKIP_FMT    "(you already ran this exact %s; nothing has been written since; take the next step)"
#define WPE_AI_LOOP_SAME_FMT    "(same output as %d turns ago)"
/* The nudge added to the next result once the run has read enough. */
#define WPE_AI_LOOP_NUDGE       "Enough reading: make the change now, or reply DONE with what you found."
/* The same for a plan, whose way to act is to propose. */
#define WPE_AI_LOOP_NUDGE_PLAN  "Enough reading: propose the change now (PROPOSE blocks, then @@PLAN-DONE), or say what you found."

/* What a tool does to the workspace, as the caller classifies it. */
enum wpe_ai_loop_kind {
  WPE_AI_LOOP_LOOK = 0,       /* reads files, listings or searches: pure, counts as reading */
  WPE_AI_LOOP_WEB,            /* reads the web: pure, not reading of the workspace          */
  WPE_AI_LOOP_WRITE,          /* write_file, apply_patch                                    */
  WPE_AI_LOOP_COMMAND,        /* run_command: may change anything, never skipped            */
  WPE_AI_LOOP_OTHER           /* the checklist tools                                        */
};

/* What the run does with a call that is about to start. */
enum wpe_ai_loop_verdict {
  WPE_AI_LOOP_RUN = 0,        /* run it                                          */
  WPE_AI_LOOP_SKIP            /* a pure read repeated: answer it without running */
};

struct wpe_ai_loop_call {
  unsigned long sig;          /* hash of the signature                           */
  unsigned long stamp;        /* what the read looked at (its files' state), 0 when unknown */
  unsigned long subject;      /* hash of the file a read is about, 0 when none    */
  unsigned long out;          /* hash of the output (a command's, a read's), 0 until known */
  unsigned      writes;       /* the write count when the call was made          */
  unsigned      gen;          /* the workspace generation when it was made       */
  int           counted;      /* a repeat that counts toward "stuck"             */
};

struct wpe_ai_loop {
  struct wpe_ai_loop_call ring[WPE_AI_LOOP_RING];   /* oldest first              */
  int      used;              /* entries in the ring                              */
  int      calls;             /* calls made in all                                */
  unsigned gen;               /* bumped by every write and every command          */
  unsigned writes;            /* bumped by every write                            */
  unsigned look_mask;         /* the last calls, bit 0 the newest: 1 = it looked   */
  unsigned wrote_mask;        /* the same: 1 = it wrote                            */
  int      nudged_at;         /* the call count when the nudge was last said, -1 never */
};

/** Start a run's memory. */
void wpe_ai_loop_init(struct wpe_ai_loop *l);

/**
 * Record a call about to start.  Returns WPE_AI_LOOP_SKIP for a pure read
 * that repeats one of the last WPE_AI_LOOP_RECENT calls with nothing written
 * and no command run since; the repeat then counts toward "stuck".
 */
enum wpe_ai_loop_verdict wpe_ai_loop_begin(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                                           const char *tool, const char *arg);

/**
 * Record a read about to start, with what the caller knows of the files it
 * looks at.  @subject names the one file the read is about (a path, NULL for
 * a read that is not about one file); @stamp is the state of the files the
 * read looks at (their times and sizes, or their text), 0 when unknown.
 * A read repeats an earlier one only when the stamp is the same too, so a
 * file the user or a program changed since is read again.
 * A file read whose state the caller cannot give (stamp 0: a search, a
 * listing) is never answered from memory: it runs, and what it prints is
 * compared with what the same call printed before, as a command's is.  A web
 * read has no stamp and stays answered from memory.
 */
enum wpe_ai_loop_verdict wpe_ai_loop_begin_read(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                                                const char *tool, const char *arg,
                                                const char *subject, unsigned long stamp);

/**
 * The hash of a state, to be given as a stamp: fold @n bytes into @seed
 * (0 starts a new one).  Never returns 0.
 */
unsigned long wpe_ai_loop_stamp(unsigned long seed, const void *bytes, size_t n);

/**
 * Record a write the caller saw land without running the call itself (a
 * hosted engine writes its own files).  The workspace moves on.
 */
void wpe_ai_loop_note_write(struct wpe_ai_loop *l);

/**
 * Record how the call just begun ended.  A successful write or a command
 * moves the workspace on.  A command's output is compared with the last run
 * of the same command: byte for byte the same with no write between makes it
 * a counted repeat.  A read about one file (wpe_ai_loop_begin_read) is
 * compared with the earlier reads of that same file: the same text again,
 * whatever range asked for it, is a counted repeat; other text is not.
 * A NULL @result is an output nobody saw (a hosted engine's): nothing is
 * compared.  Returns how many calls ago that output was seen, 0 when it is
 * new (or for any other kind).
 */
int  wpe_ai_loop_end(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                     const char *result, size_t len, int wrote_ok);

/** Whether the run is stuck and should end. */
int  wpe_ai_loop_stuck(const struct wpe_ai_loop *l);
/** Whether to tell the model it has read enough: true at most once per WPE_AI_LOOP_WINDOW calls. */
int  wpe_ai_loop_wants_nudge(struct wpe_ai_loop *l);

#endif
