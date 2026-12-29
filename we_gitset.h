/* we_gitset.h -- what differs between two texts of a repository's settings.
 *
 * A session's git works on a copy of the settings, and the editor alone writes the held file.  So the editor
 * judges the text it is asked to write, never the command that is said to have made it: what is not a
 * branch's own tracking is asked by its name and value before it is written.
 *
 * Plain C: texts in, an answer out. */
#ifndef WE_GITSET_H
#define WE_GITSET_H

/** wpe_gitset_tracks - Is every change a branch's tracking of a remote the settings already name, or what else is
 *  noted of a branch that is deleted or renamed?
 *  What the user gets: `git push -u`, `git switch dev` and `git branch -d old` ask him nothing, and nothing else
 *  passes as they do. */
int wpe_gitset_tracks(const char *from, const char *to);

/** Hears one change: @value is as git reads it, NULL for a key with no value; @gone: it was taken away;
 *  @careful: git would run a program by it. */
typedef void (*WpeGitsetChanged)(const char *name, const char *value, int gone, int careful, void *data);

/** wpe_gitset_changes - Tell @fn every change, those that take away first; a comment is one, named "(a comment)".
 *  Blanks and a section with nothing in it are none.
 *  What the user gets: he reads all that a yes would write, not the first of it.
 *  Return: 0, or -1 out of memory or for a text that is not judged (a section's name over 1,024 bytes). */
int wpe_gitset_changes(const char *from, const char *to, WpeGitsetChanged fn, void *data);

/** wpe_gitset_is_said - Is the one change exactly what the line @argv says: `git config [set] [--local] NAME
 *  VALUE`, a setting that names no program, and nothing else but its own old value taken away?
 *  What the user gets: a setting he has just allowed by its name and value is not asked a second time. */
int wpe_gitset_is_said(const char *from, const char *to, int argc, char *const *argv);

/** Hears one setting that changed: @name as git names it; @value as git reads it, NULL for a key with
 *  no value; @gone: 0 the name has this value now, 1 this value was taken away and others of the name stay,
 *  2 the name is no longer there. */
typedef void (*WpeGitsetSaid)(const char *name, const char *value, int gone, void *data);

/** wpe_gitset_changed_names - Tell @fn once for every name whose settings differ between the two texts.
 *  What the user gets: after a change he reads which settings it touched, one line each.
 *  Return: 0, or -1 out of memory. */
int wpe_gitset_changed_names(const char *from, const char *to, WpeGitsetSaid fn, void *data);

#endif /* WE_GITSET_H */
