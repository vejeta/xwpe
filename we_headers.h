/* we_headers.h -- which headers a C or C++ source is compiled with.

   F9 compiles a source again when one of its headers is not the file it was.
   This is the look that finds them: every include line of the source, and of
   what it includes, each file once.  A name is searched for where the
   compiler searches, so a header in a folder of -I counts as one beside the
   source does.

   Plain C and no editor type: what the editor does before a header is read
   (save the window that holds it) comes in as a function, so a unit test
   links the look by itself. */
#ifndef WE_HEADERS_H
#define WE_HEADERS_H

/** What the looks of one build know of the headers already (opaque). */
typedef struct WpeHeadersKnown WpeHeadersKnown;

/** What the look is asked with. */
typedef struct {
 char *const *words;   /* the compile's command line, for its -I folders */
 int nwords;
 /* Called once for each header before it is read.  Returns 1 when it wrote
    the file, 0 when there was nothing to write, -1 to end the look. */
 int (*save)(void *who, const char *header);
 /* Called for a response file on a mount that does not answer: the compiler
    reads it whatever the source says, and would wait there.  The look ends. */
 void (*silent)(void *who, const char *response);
 void *who;            /* handed to save and silent */
 /* Where the next look finds what this one read, or NULL to keep nothing.
    The pointer there is NULL at first. */
 WpeHeadersKnown **known;
 int answered;         /* 1: a response file's folder answered just now, and is not asked anew */
} WpeHeadersAsk;

/**
 * wpe_headers_look - Find the headers of a source, and say what they are.
 * @source: the source, as the compile names it from the working folder;
 * @ask: the compile's words, the save and what is known; @states: carried on
 * over each header's folder, name, inode, size and time.
 *
 * What the user gets: two looks give one hash only while every header is the
 * file it was, so a header replaced by an older one is compiled too.  A
 * header found in none of the folders counts as missing under its own name,
 * and making it changes the hash.  #if 0 parts and comments are not followed.
 * Return: 0, or how many files leave a doubt, so that the source is to be
 * compiled: a header that cannot be read, one on a mount that does not
 * answer, an include line this look cannot follow.
 */
int wpe_headers_look(const char *source, const WpeHeadersAsk *ask, unsigned long long *states);

/**
 * wpe_headers_forget - Forget what the looks read, and free it.
 * @known: as in WpeHeadersAsk; NULL there afterwards.
 *
 * To be called before anything else may change a file: a step of the build
 * runs, or the user has the keys again.  What the user gets: an F9 with
 * nothing to build reads a header once, not once for each source.
 */
void wpe_headers_forget(WpeHeadersKnown **known);

#endif
