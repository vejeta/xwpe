/* procid_expect.h -- what each system must give, written per system by name.
 *
 * A row of the owner of process identity (we_procid.c) asks this header what the system it runs
 * on must give, and never asks the product or a configure fact: a reader that is missing is
 * then red on its system, not skipped.  A test may name a system; the product may not.
 *
 * PROCID_EXPECT_START   1 where the system must give a process's start time, else 0.
 * PROCID_EXPECT_BOOT    the form of the boot word it must give: PROCID_BOOT_NONE ("-", the system has
 *                       no boot id), PROCID_BOOT_UUID (36 characters, Linux and macOS) or
 *                       PROCID_BOOT_HEX32 (32 lower-case hex digits, FreeBSD).
 *
 * A system whose reader is not written yet is expected to have one all the same: its rows stay
 * red until its pass lands.
 */
#ifndef PROCID_EXPECT_H
#define PROCID_EXPECT_H

#define PROCID_BOOT_NONE  0
#define PROCID_BOOT_UUID  1
#define PROCID_BOOT_HEX32 2

#if defined(__linux__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_UUID
#elif defined(__FreeBSD__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_HEX32
#elif defined(__NetBSD__) || defined(__OpenBSD__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_NONE
#elif defined(__APPLE__)
# define PROCID_EXPECT_START 1
# define PROCID_EXPECT_BOOT  PROCID_BOOT_UUID
#else
# define PROCID_EXPECT_START 0
# define PROCID_EXPECT_BOOT  PROCID_BOOT_NONE
#endif

/** procid_expect_boot_is_id - Must this system's boot word be a real id, which another word differs from? */
static inline int procid_expect_boot_is_id(void)
{
	return PROCID_EXPECT_BOOT != PROCID_BOOT_NONE;
}

#endif /* PROCID_EXPECT_H */
