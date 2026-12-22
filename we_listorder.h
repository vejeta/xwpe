/* we_listorder.h -- the one owner of the order of a list the File Manager shows.

   A folder of 50,000 files used to be ordered by moving every new name past
   the names after it, so the list took seconds to appear and the editor read
   nothing from its display meanwhile.  Every list the editor orders by name,
   by time or by size is ordered here, once, after it is collected: a stable
   merge sort, so entries with equal keys stay in the order they came in, as
   the one-by-one insertion kept them.

   Plain C: no editor state, so a unit test uses it without the editor. */
#ifndef WE_LISTORDER_H
#define WE_LISTORDER_H

#include <stddef.h>

/** Orders @a and @b: negative when @a belongs first, positive when @b does,
    0 when they are equal (and then keep their order). */
typedef int (*WpeOrderCmp)(const void *a, const void *b, void *arg);

/** Sort @n elements of @size bytes at @base by @cmp, equal ones in the order
    they were.  @compares, when not NULL, receives how many times @cmp ran.
    Return: 0, or -1 when the system has no memory for the work; the array is
    then as it was. */
int wpe_order_sort(void *base, size_t n, size_t size, WpeOrderCmp cmp,
                   void *arg, long *compares);

/** Sort @n names by strcmp.  Return: 0, or -1 (out of memory, names as they
    were). */
int wpe_order_names(char **names, int n);

/** One row of the File Manager's list: the row shown, the name it stands for,
    and the number (time or size) the list is ordered by. */
typedef struct {
 char *shown;
 char *name;
 int   num;
} WpeOrderRow;

/** Sort @n rows by their number, the largest first.  Return: 0, or -1 (out
    of memory, rows as they were). */
int wpe_order_rows(WpeOrderRow *rows, int n);

#endif
