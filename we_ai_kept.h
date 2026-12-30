/* we_ai_kept.h -- the list of a review that was not answered, as it is kept on disk.

   What the assistant changed is shown to the user once.  When he leaves the
   editor before he answered, or the editor is killed, the checkpoint's folder
   (we_ai_ckfolder.h) keeps the old texts, and this list says what they are for:
   the workspace, and for each file what the run did to it, the number of its old
   text in the folder with that text's digest, its permission bits, and the
   digest of what the run left.
   The next start in that workspace builds the review from it, with no git and
   nothing of the editor that is gone.

   The text is one line for the version, one for the workspace, one for each
   file.  A name may hold any byte: a line break and a backslash are escaped.  A
   text that is not whole, or of another version, is no list.

   Plain C with the format owner, so a unit test links it with nothing of the
   editor. */
#ifndef WE_AI_KEPT_H
#define WE_AI_KEPT_H

/** The list's name inside a checkpoint's folder. */
#define WPE_KEPT_LEAF      "review"
/** The hex digits of a digest, and the NUL. */
#define WPE_KEPT_HEX       65
#define WPE_KEPT_NO_IMAGE  (-1)
#define WPE_KEPT_NO_MODE   (-1L)

/** What the run did to a file; the letter is the one in the list. */
typedef enum {
 WPE_KEPT_CHANGED = 'e',      /* its old text is kept: r puts it back */
 WPE_KEPT_MADE    = 'n',      /* it was not there: r takes it away */
 WPE_KEPT_REMOVED = 'd',      /* it is gone: r puts it back */
 WPE_KEPT_ALONE   = 'x',      /* changed, and nothing holds the old text: named, r leaves it */
 WPE_KEPT_BITS    = 'm'       /* its permission bits alone were changed: r puts them back */
                              /* 'g' in the text: as ALONE with @pending; 'l': as MADE with @linked_in;
                                 'f': as BITS, a folder, with @mark in the place of @after;
                                 'o': as CHANGED with @his_over; 'k': as CHANGED with @link;
                                 'i': as MADE with @link, a link that a way back is about to make;
                                 't', 'u', 'v', 'w': as 'e', 'k', 'd', 'o' with @was_link */
} WpeKeptWhat;

typedef struct {
 WpeKeptWhat what;
 int         asks;                /* nobody can show that the run left it so (the editor ended in the middle of the run):
                                     it may be the user's own doing, r leaves it, and f asks.  In the list the letter
                                     is then an upper case one */
 int         image;               /* the old text's number in the folder, or WPE_KEPT_NO_IMAGE */
 char        copy[WPE_KEPT_HEX];  /* the digest of that old text, "" with no image: a damaged copy is never written back */
 long        mode;                /* the recorded permission bits, or WPE_KEPT_NO_MODE */
 long        left;                /* the bits as the run left them, or WPE_KEPT_NO_MODE: r puts @mode back only while
                                     the file still has these.  A list of the first form has none */
 char        after[WPE_KEPT_HEX]; /* the digest of the file as the run left it, "" when it is gone or was not read */
 char       *path;
 int         gone;                /* not in the text: the run took the file away */
 int         link;                /* the run left a link under the name; in the text only with an old text ('k') */
 int         was_link;            /* the name was a link before the run: the copy holds where it led, and r makes the link again */
 int         in_basket;           /* not in the text: r moved it to the wastebasket, and the way back takes it from there */
 int         own_text;            /* not in the text: the assistant wrote this text itself, it is in the run's record */
 int         lost;                /* not in the text: r can put the old text back now, and could not at the next start */
 int         pending;             /* git holds the old text and it is not copied yet: the run is known to have changed the
                                     file, and with git's part of the open run r still puts the text back */
 char        mark[WPE_KEPT_HEX];  /* of a folder the run left closed: a digest of its look then, "" for anything else.  Nobody
                                     saw what is in it, and while the look is the same nobody was in there */
 int         linked_in;           /* the run gave a file that is older than itself this name, and it has another one
                                     outside: r takes it away only while it still has that one */
 int         his_over;            /* 'o' in the text, as CHANGED: what stands there is a file of the user's that the run
                                     moved over the old one, so r keeps it before the old text comes back */
 int         his_back;            /* not in the text, in a way back: the revert moved his file away, so what this entry
                                     puts back is his, and whoever reverts again finds @his_over */
} WpeKeptFile;

/** A folder the run made.  No review shows one, and r takes it away when only such folders are in it. */
typedef struct {
 char       *path;
 int         asks;                /* it may be the user's own doing: r leaves it and says so.  In the text FOLDER, else folder */
} WpeKeptFolder;

typedef struct {
 char        *root;               /* the workspace */
 WpeKeptFile *file;
 int          n, cap;
 WpeKeptFolder *folder;
 int          folders, folders_cap;
 int          stopped[2];         /* how many files the checkpoint and the review had listed when they stopped at their
                                     limit, 0 when they listed all: the review says at the next start too that not
                                     everything was seen */
} WpeKeptList;

/** Begin a list for the workspace @root.  Return: 0, or -1 out of memory. */
int wpe_kept_begin(WpeKeptList *l, const char *root);

/** Add one file (its fields are copied).  Return: 0, or -1 out of memory. */
int wpe_kept_add(WpeKeptList *l, const WpeKeptFile *f);

/** The file of this path, or NULL. */
WpeKeptFile *wpe_kept_find(const WpeKeptList *l, const char *path);

/** Add a folder the run made.  Return: 0, or -1 out of memory. */
int wpe_kept_add_folder(WpeKeptList *l, const char *path, int asks);

/** The folder of this path when the run made it, or NULL. */
const WpeKeptFolder *wpe_kept_find_folder(const WpeKeptList *l, const char *path);

/** The list as text, malloc'd; NULL out of memory. */
char *wpe_kept_text(const WpeKeptList *l);

/**
 * wpe_kept_read - A list from its text.
 * @l: receives it; free it with wpe_kept_free.
 * Return: 0, or -1 when the text is no whole list of this version (@l is then empty).
 */
int wpe_kept_read(WpeKeptList *l, const char *text);

void wpe_kept_free(WpeKeptList *l);

#endif /* WE_AI_KEPT_H */
