/*-------------------------------------------------------------------------*\
  <WeExpArr.c> -- Xwpe routines for Expanding Arrays

  Date      Programmer  Description
  05/25/97  Dennis      Created for xwpe reorganization.
\*-------------------------------------------------------------------------*/

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Includes
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "Xwpe.h"
#include "WeExpArr.h"


/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Expandable Arrays
       Expandable arrays store four integers before the first element of
  the array.  The first integer is the current size of the array including
  unsed elements.  The second integer is the size of each element.  This is
  followed by the growth factor.  Finally the number of currently used
  elements is listed.
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

#define EXP_ARRAY_HEADER_INTS 4

/* The most bytes the elements of one array may take.  The count, the
   element size and the growth are ints in the header and the callers
   work with element numbers as ints, so a block (header and elements)
   above INT_MAX bytes is not one any caller can address.  INT_MAX never
   exceeds PTRDIFF_MAX, the largest object the implementation can hold,
   so the same bound also keeps the block a legal object on 32 bit. */
#define EXP_ARRAY_MAX_AREA \
 ((size_t)INT_MAX - sizeof(int) * EXP_ARRAY_HEADER_INTS)

/**
 * exp_array_bytes - The bytes an expanding array of @count elements takes.
 * @count: elements; @elem_size: bytes of one.
 *
 * The sizes are ints read from the array's own header; their product is
 * worked out in size_t and refused when it does not fit, so a large list
 * (file extensions, syntax definitions) never gets a block smaller than
 * the elements later written into it.
 * A request is refused when its element area exceeds EXP_ARRAY_MAX_AREA,
 * so the refusal is decided here and never left to malloc failing, which
 * an optimiser may assume away.
 * Return: the byte count with the header, or 0 when it cannot be had.
 */
static size_t exp_array_bytes(int count, int elem_size)
{
 size_t header = sizeof(int) * EXP_ARRAY_HEADER_INTS;

 if (count < 0 || elem_size < 0)
  return(0);
 if (elem_size > 0 && (size_t)count > EXP_ARRAY_MAX_AREA / (size_t)elem_size)
  return(0);
 return((size_t)count * (size_t)elem_size + header);
}

void *WpeExpArrayCreate(int initial_num, int elem_size, int growth_num)
{
 int *exp_array;
 size_t bytes = exp_array_bytes(initial_num, elem_size);

 if (bytes == 0)
  return(NULL);
 /* One spare byte: the pointer handed out is the block's end for an empty
    array, and a pointer at the end of a block is not a pointer to it, so a
    leak checker reports an empty array that is still held as lost. */
 exp_array = (int *)WpeMalloc(bytes + 1);
 if (exp_array == NULL)
  return(NULL);
 *(exp_array) = initial_num;
 *(exp_array + 1) = elem_size;
 *(exp_array + 2) = growth_num;
 *(exp_array + 3) = initial_num;
 return ((void *)(exp_array + 4));
}

void WpeExpArrayAdd(void **exp_array, void *new_elem)
{
 int *real_array;

 real_array = ((int *)*exp_array) - EXP_ARRAY_HEADER_INTS;
 if (*real_array == *(real_array + 3))
 {
  int *grown;
  int count = *real_array + *(real_array + 2);
  size_t bytes = exp_array_bytes(count, *(real_array + 1));

  /* The header changes only once the bigger block exists: a failed grow
     leaves the array as it was, its count still matching its block. */
  if (count < *real_array || bytes == 0)
   return;
  grown = WpeRealloc(real_array, bytes);
  if (grown == NULL)
   return;
  real_array = grown;
  *(real_array) = count;
  *exp_array = (void *)(real_array + EXP_ARRAY_HEADER_INTS);
 }
 memcpy(((char *)*exp_array) + (size_t)(*(real_array + 3)) * (size_t)(*(real_array + 1)),
        new_elem, (size_t)(*(real_array + 1)));
 *(real_array + 3) += 1;
}

int WpeExpArrayGetSize(void *exp_array)
{
 int *real_array;

 real_array = ((int *)exp_array) - 4;
 return (*(real_array + 3));
}

void WpeExpArrayDestroy(void *exp_array)
{
 int *real_array;

 real_array = ((int *)exp_array) - 4;
 WpeFree(real_array);
}

