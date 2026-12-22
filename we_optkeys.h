/* we_optkeys.h -- the one owner of which option keys a start folder may not set.

   An xwperc in the folder the editor is started in belongs to whoever made
   the folder: a cloned repository, or a file the assistant wrote.  The keys
   that start a program, choose where the assistant's requests go, or open a
   folder to a sandbox are honoured only from the user's own config file and
   from the environment.  This file holds the list and the one question about
   it, so the option reader, the saver and the tests ask the same place.

   Plain C: libc only, so a unit test links it alone. */
#ifndef WE_OPTKEYS_H
#define WE_OPTKEYS_H

/** The section of the options file that holds the programming keys. */
#define OPT_SECTION_PROGRAMMING "Programming"

/** The section of the options file that holds the general keys. */
#define OPT_SECTION_GENERAL "General"

/** e_opt_user_only_section - The section a user-only key lives in.
    @option: the key's name (any case).
    Return: OPT_SECTION_PROGRAMMING or OPT_SECTION_GENERAL, or NULL when the
    key is none of the user-only keys.  The saver files each key back under
    its own section. */
const char *e_opt_user_only_section(const char *option);

/** e_opt_key_is_user_only - Is this a key only the user's own config may set?
    @section: the section the key is in; @option: the key's name (any case).
    Return: 1 when a start folder's xwperc must not set it. */
int e_opt_key_is_user_only(const char *section, const char *option);

#endif
