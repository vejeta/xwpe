/* we_ai_gone.h -- when the editor went, said by the processes that outlive it.

   While a command of the assistant works, the editor says so once a second in the file of the open run
   (we_ai_openrun.h).  An editor that is killed says nothing about the last second.  The keeper of the command
   (xwpe-keep.c) sees the editor go and ends the command, and writes both moments into a file beside that one.

   What the user gets: r at the next start gives back also what a command wrote just before the kill, and nothing he
   changed after it is taken for the command's.

   The text: a head, which the editor writes when it makes the file (the version, the run's name, the boot), and one
   line for each thing a keeper saw, with the clock as the open run's lines have it.  The editor hands the file to
   the keepers open, for adding only; a command has no way to it.  A last line that is cut is dropped.  Anything else
   that is not right, another run's name or another boot, makes the whole file say nothing.

   Plain C with the format owner, for the editor, the keeper and a unit test. */
#ifndef WE_AI_GONE_H
#define WE_AI_GONE_H

#include <stddef.h>
#include <time.h>

/** The file's name in the checkpoint's folder. */
#define WPE_GONE_LEAF "gone"

/** A reading of the clock that stamps files. */
typedef struct {
 struct timespec at;
 long long       off_ms;        /* that clock less the time since the boot: it moves when the clock is set */
} WpeGoneMoment;

/** What a line says. */
typedef enum {
 WPE_GONE_EDITOR  = 'g',        /* the editor went */
 WPE_GONE_COMMAND = 'e'         /* nothing of the command that the keeper can see is left */
} WpeGoneSays;

/** What the file tells. */
typedef struct {
 int           has_editor, has_command;
 WpeGoneMoment editor;          /* the first keeper's word: the nearest to the editor's end */
 WpeGoneMoment command;         /* the last keeper's word, told only when each that saw the editor go has said it */
} WpeGone;

/** The clock less the time since the boot, 0 where the system does not tell that time. */
long long wpe_gone_off_ms(void);

/** The head of the file of the run @run in the boot @boot.  Malloc'd, NULL out of memory. */
char *wpe_gone_head(const char *run, const char *boot);

/** The most bytes of a line, with its NUL: a letter and three numbers. */
#define WPE_GONE_LINE_MAX 96

/** Take the present moment.  Return: 0, or -1 when the clock cannot be read. */
int wpe_gone_now(WpeGoneMoment *m);

/** The milliseconds from @from to @to, also over a time in which the clock was set or the machine slept. */
long long wpe_gone_between_ms(const WpeGoneMoment *from, const WpeGoneMoment *to);

/** Make in @line the line that says @says of the moment @m.  Return: its length, 0 when it cannot be made. */
size_t wpe_gone_line(char line[WPE_GONE_LINE_MAX], WpeGoneSays says, const WpeGoneMoment *m);

/**
 * wpe_gone_read - What does @text tell of the run @run in the boot @boot?
 * @g: receives it; nothing when the file is of another run or not whole.
 */
void wpe_gone_read(WpeGone *g, const char *text, const char *run, const char *boot);

#endif
