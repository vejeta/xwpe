/* nnp_expect.h -- what each system must say about a held hosted program, written per system by name.
 *
 * The report of a hosted program (wpe_contain_report) names no_new_privs as held where the system
 * has it.  A row that asks which word the report must give asks this header, never the product's
 * own configure fact: a system that loses the protection is then red, not skipped.  A test may
 * name a system; the product may not.
 *
 * NNP_EXPECT_PRIVS       1 where the system must have no-new-privileges (Linux prctl, FreeBSD
 *                        procctl), else 0 (NetBSD, OpenBSD and macOS have no such call).
 * NNP_EXPECT_HELD_PRIVS  the report's `privs` word for a hosted program the mode holds:
 *                        "nonewprivs" where NNP_EXPECT_PRIVS is 1, "none" where it is 0.  A program
 *                        let go says "none" on every system.
 *
 * A system not named here is expected to have none: a new system that has the call turns its row
 * red until it is named.
 */
#ifndef NNP_EXPECT_H
#define NNP_EXPECT_H

#if defined(__linux__)
# define NNP_EXPECT_PRIVS 1
#elif defined(__FreeBSD__)
# define NNP_EXPECT_PRIVS 1
#elif defined(__NetBSD__) || defined(__OpenBSD__)
# define NNP_EXPECT_PRIVS 0
#elif defined(__APPLE__)
# define NNP_EXPECT_PRIVS 0
#else
# define NNP_EXPECT_PRIVS 0
#endif

#if NNP_EXPECT_PRIVS
# define NNP_EXPECT_HELD_PRIVS "nonewprivs"
#else
# define NNP_EXPECT_HELD_PRIVS "none"
#endif

#endif /* NNP_EXPECT_H */
