/* we_ai_opgen.h - Is a kept turn entry still about the run that queued it? */
#ifndef WE_AI_OPGEN_H
#define WE_AI_OPGEN_H

/**
 * ai_gen_still_current - Does a turn entry still belong to the running task?
 * @live: nonzero while a task runs.
 * @running_gen: the generation number of the task that runs.
 * @entry_gen: the generation number the entry was queued with.
 *
 * What the user gets: work kept for the key loop's turn on behalf of one run
 * is never done to the next run that happens to be allocated at the same
 * address.  The number, not the address, tells the two runs apart.
 * Return: 1 when the entry is about the running task, 0 otherwise.
 */
static inline int ai_gen_still_current(int live, unsigned long running_gen,
                                       unsigned long entry_gen)
{
 return live && running_gen == entry_gen;
}

#endif
