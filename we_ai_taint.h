/* we_ai_taint.h -- text the assistant read that nobody vouched for, and the outward leg it must not open unasked.
 *
 * A model that has read a file in the workspace may be following words an attacker put there, and a page it
 * fetches may carry more.  Commands with the network off and writes inside the workspace stay automatic, but
 * a web fetch or search the user did not type can carry what the model knows to a host the user never saw.
 * So once something was read in a run, a request for the outside asks once per host, whatever the permission
 * dial says, and a y covers that host for the rest of the run.
 *
 * This file owns the facts of that rule: what the user typed this run, the first thing read, and the hosts the
 * user allowed.  It asks nobody and shows nothing; the editor's loops put the question
 * (we_ai_ui.c, ai_taint_gate).  Plain C, no editor header: a unit test links it alone. */
#ifndef WE_AI_TAINT_H
#define WE_AI_TAINT_H

#include <stddef.h>

/* The most hosts a run may allow.  Past it the run is saturated and every outward request asks again, so a page
   cannot push an allowed host out of the list by naming many others. */
#define WPE_AI_TAINT_HOSTS_MAX 32
/* The longest host and source a run keeps; a longer one is cut. */
#define WPE_AI_TAINT_HOST_MAX 128
#define WPE_AI_TAINT_SOURCE_MAX 160

/* A run begins: nothing was read, no host is allowed, and @user_text is what the user typed for it (NULL: nothing). */
void wpe_ai_taint_begin(const char *user_text);
/* Something was read in this run: @source says what, as the user reads it ("file notes.txt", "web example.org").
   Only the first source is kept; it is the one the question names. */
void wpe_ai_taint_read(const char *source);
/* What was read first this run, or NULL when nothing was. */
const char *wpe_ai_taint_source(void);
/* Must a request for @host with this @arg (a URL or a query) ask?  1 after something was read, when the user did
   not type @arg in this run and @host is not allowed yet (or the allowed list is full). */
int wpe_ai_taint_asks(const char *arg, const char *host);
/* Must a command that can reach the outside ask?  1 when something was read in this run and the user did not
   write @arg himself.  There is no host to remember: it asks every time. */
int wpe_ai_taint_asks_command(const char *arg);
/* The user said yes: @host is covered for the rest of the run. */
void wpe_ai_taint_allow(const char *host);

#endif
