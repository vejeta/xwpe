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

/** Hears one change nobody was shown: @value is NULL for a key with no value; @gone: it was taken away;
 *  @careful: git would run a program by it. */
typedef void (*WpeGitsetMore)(const char *name, const char *value, int gone, int careful, void *data);

/** wpe_gitset_unshown - Tell @fn (NULL: nobody) every change the words @argv did not show.
 *  What the user gets: he reads all that a yes would write, not the first of it.
 *  Return: 1 when there is one, 0 when the words showed every change, -1 out of memory or for a text that is
 *  not judged (a section's name over 1,024 bytes). */
int wpe_gitset_unshown(const char *from, const char *to, int argc, char *const *argv, WpeGitsetMore fn, void *data);

/** Hears one setting that changed: @name as git names it; @value as the file writes it, NULL for a key with
 *  no value; @gone: 0 the name has this value now, 1 this value was taken away and others of the name stay,
 *  2 the name is no longer there. */
typedef void (*WpeGitsetSaid)(const char *name, const char *value, int gone, void *data);

/** wpe_gitset_changed_names - Tell @fn once for every name whose settings differ between the two texts.
 *  What the user gets: after a change he reads which settings it touched, one line each.
 *  Return: 0, or -1 out of memory. */
int wpe_gitset_changed_names(const char *from, const char *to, WpeGitsetSaid fn, void *data);

/** Where the settings lie that a command's words write. */
typedef enum { WPE_GITSET_SETS_NONE, WPE_GITSET_SETS_HERE, WPE_GITSET_SETS_ELSEWHERE } WpeGitsetSets;

/** wpe_gitset_words_set - Which setting does the line @argv ("git", ..., "config", ...) set, by git's own
 *  order of arguments?  What the user gets: the warning in the box and the judge of the text read the line
 *  as git does, so a name that is only a value or a pattern is no setting he said yes to.
 *  Return: _HERE with @name and @value, words of @argv, for the repository's settings; _ELSEWHERE with them
 *  for another file (--global, -f); _NONE when it sets nothing or that cannot be told for certain. */
WpeGitsetSets wpe_gitset_words_set(int argc, char *const *argv, const char **name, const char **value);

/** wpe_gitset_name_careful -Does the setting @name, as typed ("remote.up.url"), with @value name a program
 *  git would run?  What the user gets: the box warns of exactly the settings the editor itself holds to be
 *  careful ones.  Return: 1 careful, or out of memory; 0 plain, or a word that is no setting. */
int wpe_gitset_name_careful(const char *name, const char *value);

#endif /* WE_GITSET_H */
