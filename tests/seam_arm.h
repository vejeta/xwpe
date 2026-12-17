/* seam_arm.h -- how a C unit test arms the test seams of the editor's owners.
 *
 * The owners (we_seen.c, we_write.c, we_fileop.c ...) ask the seam owner
 * (we_testseam.h) whether a step of theirs is to fail; none of them reads the
 * environment.  A unit test is a test run, so it begins the seam owner itself
 * with the guard on and the faults it wants, as many times as it likes: each
 * begin starts clean.
 *
 *   test_seam_arm(program, "seen-no-birth,restore")   those two, and no other
 *   test_seam_arm(program, NULL)                      none, but the lane
 *   test_seam_lane_restore(program)                   the lane alone
 *
 * The lane is what a developer exported for the whole file
 * (XWPE_TEST_FAULT=seen-no-birth:1 ./test_write_owner): one run then says how
 * the whole file behaves on a system that has no birth time.  A row that arms
 * words replaces the lane for its own length and puts it back afterwards.
 * The words are the names of the rows of WPE_TEST_FAULTS, bare, without ":1".
 *
 * Static inline, libc and the seam owner only, like testdir.h.
 */
#ifndef TEST_SEAM_ARM_H
#define TEST_SEAM_ARM_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../we_testseam.h"

#define TEST_SEAM_GUARD_ON    "1"
#define TEST_SEAM_LANE_VAR    "XWPE_TEST_FAULT"
#define TEST_SEAM_LIST_SIZE   512
#define TEST_SEAM_WORD_SIZE   64
#define TEST_SEAM_COUNT_TEXT  ":1"

/* The words the unit tests arm. */
#define TEST_SEAM_SEEN_NO_BIRTH         "seen-no-birth"
#define TEST_SEAM_SEEN_BIRTH_BACK_ONLY  "seen-birth-back-only"
#define TEST_SEAM_NO_PASSWD_HOME        "no-passwd-home"

/**
 * test_seam_lane_restore - Begin the seam owner with the lane the file was
 * started with, and nothing else.
 * @program: the test's name, for the owner's line on stderr.
 *
 * Return: 0, or what the owner answered when the lane could not be read.
 */
static int test_seam_lane_restore(const char *program)
{
 return(wpe_test_seams_begin_from(program, TEST_SEAM_GUARD_ON, getenv(TEST_SEAM_LANE_VAR), NULL));
}

/**
 * test_seam_list_make - The value of XWPE_TEST_FAULT that arms bare words.
 * @out/@size: receive it; @words: comma separated words, "a,b".
 *
 * Return: 0, or -1 when it does not fit.
 */
static int test_seam_list_make(char *out, size_t size, const char *words)
{
 size_t used = 0;
 const char *at = words;

 out[0] = '\0';
 while (*at != '\0')
 {
  size_t len = strcspn(at, ",");
  int n;

  if (len == 0 || len >= TEST_SEAM_WORD_SIZE)
   return(-1);
  n = snprintf(out + used, size - used, "%s%.*s%s", used != 0 ? "," : "", (int)len, at,
               TEST_SEAM_COUNT_TEXT);
  if (n < 0 || (size_t)n >= size - used)
   return(-1);
  used += (size_t)n;
  at += len;
  if (*at == ',')
   at++;
 }
 return(0);
}

/**
 * test_seam_arm - Begin the seam owner with the given words armed.
 * @program: the test's name.
 * @words: comma separated bare words, or NULL for the lane alone.
 *
 * Return: 0 when the words were armed, else non-zero (the owner's status, or
 * -1 for a list that does not fit).
 */
static int test_seam_arm(const char *program, const char *words)
{
 char list[TEST_SEAM_LIST_SIZE];

 if (words == NULL)
  return(test_seam_lane_restore(program));
 if (test_seam_list_make(list, sizeof list, words) != 0)
  return(-1);
 return(wpe_test_seams_begin_from(program, TEST_SEAM_GUARD_ON, list, NULL));
}

/**
 * test_seam_off - Begin the seam owner as a user's session does: no guard,
 * nothing armed.
 * @program: the test's name.
 */
static void test_seam_off(const char *program)
{
 (void)wpe_test_seams_begin_from(program, NULL, NULL, NULL);
}

#endif /* TEST_SEAM_ARM_H */
