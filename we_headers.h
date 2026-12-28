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

/** What the look is asked with. */
typedef struct {
 char *const *words;   /* the compile's command line, for its -I folders */
 int nwords;
 /* Called for each header before it is read.  Returns 1 when it wrote the
    file, 0 when there was nothing to write, -1 to end the look. */
 int (*save)(void *who, const char *header);
 void *who;            /* handed to save */
} WpeHeadersAsk;

/**
 * wpe_headers_look - Find the headers of a source, and say what they are.
 * @source: the source, as the compile names it from the working folder;
 * @ask: the compile's words and the save; @states: carried on over each
 * header's name, inode, size and time.
 *
 * What the user gets: two looks give one hash only while every header is the
 * file it was, so a header replaced by an older one is compiled too.  A
 * header found in none of the folders counts as missing under its own name,
 * and making it changes the hash.  #if 0 parts and comments are not followed.
 * Return: how many headers are there and cannot be read.
 */
int wpe_headers_look(const char *source, const WpeHeadersAsk *ask, unsigned long long *states);

#endif
