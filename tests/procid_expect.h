/* procid_expect.h -- what each system must give, written per system by name.
 *
 * A row of the owner of process identity (we_procid.c) asks this header what the system it runs
 * on must give, and never asks the product or a configure fact: a reader that is missing is
 * then red on its system, not skipped.  A test may name a system; the product may not.
 *
 * PROCID_EXPECT_START   1 where the system must give a process's start time, else 0.
 * PROCID_EXPECT_BOOT    the form of the boot word it must give: PROCID_BOOT_NONE ("-", the system has
 *                       no boot id), PROCID_BOOT_UUID (36 characters, Linux and macOS) or
 *                       PROCID_BOOT_HEX32 (32 lower-case hex digits, FreeBSD, NetBSD and OpenBSD).
 *
 * PROCID_EXPECT_SHAPE   the letter its start word must carry in a record: '\0' (the bare decimal, the
 *                       Linux tick count, and a system with no reader) or the letter of the reader:
 *                       'f' FreeBSD, 'n' NetBSD, 'o' OpenBSD, 'm' macOS.
 *
 * PROCID_EXPECT_OTHER_STEP  the least distance from a process's own start at which another start is
 *                       another process: one more than the slack of the reader (OpenBSD sums in
 *                       nanoseconds and cuts, so one process reads 1 microsecond apart; 0 elsewhere).
 *
 * A system whose reader is not written yet is expected to have one all the same: its rows stay
 * red until its pass lands.
 */
#ifndef PROCID_EXPECT_H
#define PROCID_EXPECT_H

#define PROCID_BOOT_NONE  0
#define PROCID_BOOT_UUID  1
#define PROCID_BOOT_HEX32 2
#define PROCID_STEP_PAST_NO_SLACK 1ULL
#define PROCID_STEP_PAST_CUT_SLACK 2ULL

#if defined(__linux__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_UUID
# define PROCID_EXPECT_SHAPE '\0'
#elif defined(__FreeBSD__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_HEX32
# define PROCID_EXPECT_SHAPE 'f'
#elif defined(__NetBSD__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_HEX32
# define PROCID_EXPECT_SHAPE 'n'
#elif defined(__OpenBSD__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_HEX32
# define PROCID_EXPECT_SHAPE 'o'
# define PROCID_EXPECT_OTHER_STEP PROCID_STEP_PAST_CUT_SLACK
#elif defined(__APPLE__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_UUID
# define PROCID_EXPECT_SHAPE 'm'
#else
# define PROCID_EXPECT_START 0
# define PROCID_EXPECT_BOOT  PROCID_BOOT_NONE
# define PROCID_EXPECT_SHAPE '\0'
#endif

#ifndef PROCID_EXPECT_OTHER_STEP
# define PROCID_EXPECT_OTHER_STEP PROCID_STEP_PAST_NO_SLACK
#endif

/** procid_expect_boot_is_id - Must this system's boot word be a real id, which another word differs from? */
static inline int procid_expect_boot_is_id(void)
{
	return PROCID_EXPECT_BOOT != PROCID_BOOT_NONE;
}

#endif /* PROCID_EXPECT_H */
