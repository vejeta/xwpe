/* we_ai_instr.h -- which project instruction files changed since the last session in this folder.

   A file such as AGENTS.md or CLAUDE.md steers the assistant.  A pull, a checkout or a build can change it
   without the user opening it.  This owner keeps, in the editor's state folder, a short record of what each
   file held when a session last started in the folder, and tells which ones differ now, so the pane can say so
   once before the first run.  The first session in a folder only records.  Plain C: a unit test links it with
   the journal and the file readers. */
#ifndef WE_AI_INSTR_H
#define WE_AI_INSTR_H

#include <stddef.h>

/* The most bytes of an instruction file that count: a file is compared by what the model could read of it. */
#define WPE_AI_INSTR_READ_MAX (1024 * 1024)

/* The most bytes of the answer that names the changed files. */
#define WPE_AI_INSTR_NAMES_MAX 256

/**
 * wpe_ai_instr_changed - Which of the instruction files differ from the last session in @folder?
 * @state_dir: the editor's state folder, where the record is kept; @folder: the workspace;
 * @names: the file names, looked for in @folder; @n: how many;
 * @out, @outn: receive the changed names, joined by ", ", and after them "removed: " and the names of the
 * files that went ("AGENTS.md; removed: CLAUDE.md").
 *
 * The record is replaced by what the files hold now, so a change is told once.  A file that appeared or went
 * away counts as changed.  Nothing is told for a folder with no record yet.
 * Return: 1 when at least one differs (with @out), else 0; -1 when no record could be read or written, or a
 * read was given up (wpe_read_between_looks_set): the record then stays, and the check is silent, never a stop.
 */
int wpe_ai_instr_changed(const char *state_dir, const char *folder, const char *const *names, size_t n,
                         char *out, size_t outn);

#endif /* WE_AI_INSTR_H */
