/* we_ai_taint.h -- text the assistant read that nobody vouched for, and the outward leg it must not open unasked.
 *
 * A model that has read a file in the workspace may be following words an attacker put there, and a page it
 * fetches may carry more.  So once something was read in a conversation, a web fetch or search the user did not
 * type asks once per host, whatever the permission dial says, and a y covers that host until the conversation
 * ends.  A command that needs the network is the editor's own run_command marked [net], or the engine's Bash:
 * it asks, shown whole, and a y covers that same command for the rest of the conversation.
 *
 * Each conversation has a state of its own: the chat (kept with its saved session), each task of the agent
 * and of the plan, and a hosted engine's session as long as the engine lives.  The loops name the one that
 * speaks (wpe_ai_taint_use); every call below is about it.
 *
 * This file owns the facts of that rule: what the user typed, the first thing read, and what the user allowed.
 * It asks nobody and shows nothing; the editor's loops put the question (we_ai_ui.c).  Plain C, no editor
 * header: a unit test links it alone. */
#ifndef WE_AI_TAINT_H
#define WE_AI_TAINT_H

#include <stddef.h>

/* The most hosts and commands a conversation may allow.  Past it every new one asks again, so a page cannot
   push an allowed one out of the list by naming many others. */
#define WPE_AI_TAINT_HOSTS_MAX 32
#define WPE_AI_TAINT_COMMANDS_MAX 32
/* The room the editor gives a host and a source in its questions.  A host as long as the fetch takes (255) fits;
   a longer one is shown marked as cut and is never stored. */
#define WPE_AI_TAINT_HOST_MAX 256
#define WPE_AI_TAINT_SOURCE_MAX 160

typedef struct WpeAiTaint WpeAiTaint;
/* A conversation that read nothing and was told nothing; NULL out of memory. */
WpeAiTaint *wpe_ai_taint_new(void);
void wpe_ai_taint_free(WpeAiTaint *t);
/* The conversation every call below speaks of (NULL: none, where nothing was ever read). */
void wpe_ai_taint_use(WpeAiTaint *t);

/* The conversation begins anew: nothing was read, nothing is allowed, and @user_text is what the user typed (NULL: nothing). */
void wpe_ai_taint_begin(const char *user_text);
/* The user typed @text in this conversation: it joins what he typed before. */
void wpe_ai_taint_typed_add(const char *text);
/* The same in two steps, for a start he can still stop while the files his words name are read: _read looks at those
   files and changes no conversation (NULL for no words, or out of memory), _take lets the words join the one in use and
   frees them, _free forgets them.  What he took back before it was sent is then nothing he typed here. */
typedef struct WpeAiTyped WpeAiTyped;
WpeAiTyped *wpe_ai_taint_typed_read(const char *text);
void wpe_ai_taint_typed_take(WpeAiTyped *typed);
void wpe_ai_taint_typed_free(WpeAiTyped *typed);
/* Something was read: @source says what, as the user reads it ("file notes.txt", "web example.org").
   Only the first source is kept; it is the one the question names, and the only thing a saved chat keeps. */
void wpe_ai_taint_read(const char *source);
/* What was read first, or NULL when nothing was. */
const char *wpe_ai_taint_source(void);
/* Did the user type @arg?  A web address is compared as parts or never counts: the scheme and the host without
   regard to case, the host and the port equal as wholes (h:419 is not h:41), the web's own port the same as none,
   an empty path the same as "/", the fragment no part of it, a bare host the user typed meaning http and https of
   that host; another page of a typed host is another address, and an address with a user name, a bad port or a
   half IPv6 host is never typed.  Anything that is no address (a query) is compared as the text he wrote. */
int wpe_ai_taint_typed(const char *arg);
/* The file that made the last command asked about (typed, or allowed) count as new: a file its own line names
   (./s.sh, bash s.sh, -r requirements.txt) is not what it was at the y or when the user typed it, as the hash of
   its content says, whoever wrote it.  NULL when the last question had no such file.  A script that a named
   script calls is not looked at. */
const char *wpe_ai_taint_changed_file(void);
/* Was the command that file made ask again one the user typed himself (so the words say "since you typed it")? */
int wpe_ai_taint_changed_was_typed(void);
/* Did the user type @command himself?  It stands whole in his own words, on word limits and with two words or more
   (`sh` is not in "wash the dishes"), or it is a curl or wget that only downloads the one address he typed (no
   -d, --data*, -F, -T, -X but GET, -H, -u, -b, -K, --post-*, --body-*, no option this reading does not know, no pipe,
   second command or substitution).  The files it names must be as they were when he typed.  Only text he typed
   counts, never a file, a tool result or the model's words. */
int wpe_ai_taint_command_typed(const char *command);
/* Must a request for @host with this @arg (a URL or a query) ask?  1 after something was read, when the user did
   not type @arg and @host is not allowed yet.  @whole is 0 for a host the editor could only show cut: it always asks. */
int wpe_ai_taint_asks(const char *arg, const char *host, int whole);
/* The user said yes: @host (whole) is covered until the conversation ends. */
void wpe_ai_taint_allow(const char *host);
/* The same for a command the model wrote: a y covers that same command for the conversation, whatever ran or was
   written in between, unless a file its line names changed (wpe_ai_taint_changed_file says which). */
int wpe_ai_taint_command_allowed(const char *command);
void wpe_ai_taint_command_allow(const char *command);
/* The answer a: no more questions for commands in this conversation (a web fetch's host is still asked). */
void wpe_ai_taint_all_commands_allow(void);
int wpe_ai_taint_all_commands(void);
/* The same for a conversation named, without making it the one in use (the pane's header reads it). */
int wpe_ai_taint_all_commands_of(const WpeAiTaint *t);
/* He turned web access off: every yes that opened the network (a host, a command, all commands) ends, in every
   conversation, and does not come back when the switch is turned on again. */
void wpe_ai_taint_net_yes_end(void);
/* The answer n: that command is not asked again until the user's next message (wpe_ai_taint_typed_add). */
void wpe_ai_taint_command_refuse(const char *command);
int wpe_ai_taint_command_refused(const char *command);

#endif
