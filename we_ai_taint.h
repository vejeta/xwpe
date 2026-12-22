/* we_ai_taint.h -- text the assistant read that nobody vouched for, and the outward leg it must not open unasked.
 *
 * A model that has read a file in the workspace may be following words an attacker put there, and a page it
 * fetches may carry more.  Commands with the network off and writes inside the workspace stay automatic, but
 * a web fetch or search the user did not type can carry what the model knows to a host the user never saw.
 * So once something was read in a conversation, a request for the outside asks once per host, whatever the
 * permission dial says, and a y covers that host until the conversation ends.  A command that can reach the
 * outside asks every time: it has no host to trust.
 *
 * "A conversation" is what the model still holds: a hosted engine's session and a chat keep the fact from one
 * task to the next, until the session ends or the conversation is cleared (wpe_ai_taint_begin); the agent and
 * the plan start from nothing at each task.
 *
 * This file owns the facts of that rule: what the user typed, the first thing read, and the hosts the user
 * allowed.  It asks nobody and shows nothing; the editor's loops put the question (we_ai_ui.c).  Plain C, no
 * editor header: a unit test links it alone. */
#ifndef WE_AI_TAINT_H
#define WE_AI_TAINT_H

#include <stddef.h>

/* The most hosts a conversation may allow.  Past it every new host asks again, so a page cannot push an allowed
   host out of the list by naming many others. */
#define WPE_AI_TAINT_HOSTS_MAX 32
/* The room the editor gives a host and a source in its questions.  A host as long as the fetch takes (255) fits;
   a longer one is shown marked as cut and is never stored. */
#define WPE_AI_TAINT_HOST_MAX 256
#define WPE_AI_TAINT_SOURCE_MAX 160

/* A conversation begins: nothing was read, no host is allowed, and @user_text is what the user typed (NULL: nothing). */
void wpe_ai_taint_begin(const char *user_text);
/* The user typed @text in this conversation: it joins what he typed before. */
void wpe_ai_taint_typed_add(const char *text);
/* Something was read: @source says what, as the user reads it ("file notes.txt", "web example.org").
   Only the first source is kept; it is the one the question names. */
void wpe_ai_taint_read(const char *source);
/* What was read first, or NULL when nothing was. */
const char *wpe_ai_taint_source(void);
/* Did the user type @arg?  A web address is compared as parts: the scheme and the host without regard to case, the
   host and the port equal as wholes (h:419 is not h:41), the web's own port the same as none, an empty path the
   same as "/", and a bare host the user typed means http and https of that host; another page of a typed host is
   another address.  Anything else (a query, a command) is compared as the text he wrote. */
int wpe_ai_taint_typed(const char *arg);
/* Must a request for @host with this @arg (a URL or a query) ask?  1 after something was read, when the user did
   not type @arg and @host is not allowed yet.  @whole is 0 for a host the editor could only show cut: it always asks. */
int wpe_ai_taint_asks(const char *arg, const char *host, int whole);
/* Must a command that can reach the outside ask?  1 when something was read and the user did not write @arg
   himself.  There is no host to remember: it asks every time. */
int wpe_ai_taint_asks_command(const char *arg);
/* The user said yes: @host (whole) is covered until the conversation ends. */
void wpe_ai_taint_allow(const char *host);

#endif
