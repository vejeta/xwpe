/* we_gitset.h -- what differs between two texts of a repository's settings, and who has to hear of it.
 *
 * A session's git works on a copy of the settings, and the editor alone writes the held file.  So the editor
 * judges the text it is asked to write, never the command that is said to have made it: what is not a
 * branch's own tracking, and was not in the words the user saw, is asked by its name before it is written.
 *
 * Plain C: texts in, an answer out. */
#ifndef WE_GITSET_H
#define WE_GITSET_H

#include <stddef.h>

/** wpe_gitset_tracks - Is every change a branch's tracking of a remote the settings already name?
 *  What the user gets: `git push -u` and `git switch dev` ask him nothing, and nothing else passes as they do. */
int wpe_gitset_tracks(const char *from, const char *to);

/** wpe_gitset_unshown - A change the words @argv did not show, behind the @skip first ones of them, which the
 *  user has been told of.  What the user gets: each one is asked by its own name, so a yes to a harmless one is
 *  no yes to a program that came with it.
 *  @name, @n: receives its name and value for a sentence.  Return: 1 when there is one, 0 when no more is left,
 *  -1 when it cannot be told whole: out of memory, a text that is not judged, a value longer than @n. */
int wpe_gitset_unshown(const char *from, const char *to, int argc, char *const *argv, int skip, char *name, size_t n);

/** Hears one setting that changed: @name as git names it; @value as the file writes it, NULL for a key with
 *  no value; @gone: 0 the name has this value now, 1 this value was taken away and others of the name stay,
 *  2 the name is no longer there. */
typedef void (*WpeGitsetSaid)(const char *name, const char *value, int gone, void *data);

/** wpe_gitset_changed_names - Tell @fn once for every name whose settings differ between the two texts.
 *  What the user gets: after a change he reads which settings it touched, one line each.
 *  Return: 0, or -1 out of memory. */
int wpe_gitset_changed_names(const char *from, const char *to, WpeGitsetSaid fn, void *data);

/** wpe_gitset_name_careful -Does the setting @name, as typed ("remote.up.url"), with @value name a program
 *  git would run?  What the user gets: the box warns of exactly the settings the editor itself holds to be
 *  careful ones.  Return: 1 careful, or out of memory; 0 plain, or a word that is no setting. */
int wpe_gitset_name_careful(const char *name, const char *value);

#endif /* WE_GITSET_H */
