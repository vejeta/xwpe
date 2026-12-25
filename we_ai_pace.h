/* we_ai_pace.h -- how many projects the next start of git asks about.

   A start costs a fixed part (the sandbox, the shell, the disk) and a part for each project in it.  What the
   starts so far took tells the two apart, so a machine whose starts are slow asks about many projects in each,
   and a git that is slow with every project about few.  No start is meant to come near the time at which a git
   counts as hanging.

   Plain C and no clock: the caller says what each start took, so a unit test walks any machine. */
#ifndef WE_AI_PACE_H
#define WE_AI_PACE_H

/** What the starts of one look said so far. */
typedef struct {
 int  most;                /* never more than this in one start */
 long limit_ms;            /* a start that takes this long is ended */
 int  size, other_size;    /* the last start, and the last one of another size; -1: none yet */
 long ms, other_ms;        /* what each took */
 int  same;                /* how many starts of that size followed the first of them */
 int  ran_out;             /* the smallest start that was ended at the limit, 0: none */
} WpePace;

/** Nothing is known yet: the first start asks about one project. */
void wpe_pace_begin(WpePace *p, long limit_ms, int most);

/**
 * wpe_pace_next - A start that asked about @k projects took @ms: how many does the next one ask about?
 *
 * Twice as many while a start takes less than a fifth of the limit, and as long as the projects' own part of the
 * time is short, whatever a start costs.  After a start that ran into the limit half as many, and never that many
 * again.  0 asks for a start with no project in it: one alone took so long that two could run into the limit, and
 * what is slow, the start or the project, has to be known first.
 */
int wpe_pace_next(WpePace *p, int k, long ms);

#endif
