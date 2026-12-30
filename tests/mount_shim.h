/* mount_shim.h -- the table of mounts as the BSDs and macOS hand it, played on any system.
 *
 * A test builds the owner of the table (we_seen.c) with
 * -DWPE_PLATFORM_MOUNT_SHIM='"mount_shim.h"' and writes the table itself, in
 * the file WPE_MOUNT_SHIM_TABLE names, one line a mount as in /proc/self/mounts.
 * The fifth word is the number of the file system.  Without the variable the
 * system's own table is read, its kinds renamed to those of the BSDs.
 *
 * It stands for getfsstat: with no buffer it says how many mounts there are,
 * else it fills as many as fit, and says -1 when the table cannot be read.
 */
#ifndef TEST_MOUNT_SHIM_H
#define TEST_MOUNT_SHIM_H

#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WPE_MOUNT_SHIM_VAR   "WPE_MOUNT_SHIM_TABLE"
#define WPE_MOUNT_SHIM_PATH  1024
#define WPE_MOUNT_SHIM_KIND  64
#define WPE_MOUNT_SHIM_LINE  8192

struct wpe_mount_shim
{
 char f_mntonname[WPE_MOUNT_SHIM_PATH];
 char f_fstypename[WPE_MOUNT_SHIM_KIND];
 struct { int val[2]; } f_fsid;
};

#define WPE_PLATFORM_MOUNT_ENTRY struct wpe_mount_shim
#define WPE_PLATFORM_MOUNT_ENTRIES(buf, bytes) wpe_mount_shim_list((buf), (long)(bytes))
#define WPE_PLATFORM_MOUNT_FSID(entry, k) ((entry)->f_fsid.val[k])

/** wpe_mount_shim_kind - The name the BSDs give a kind of Linux. */
static inline const char *wpe_mount_shim_kind(const char *kind)
{
 if (strcmp(kind, "ext2") == 0 || strcmp(kind, "ext3") == 0 || strcmp(kind, "ext4") == 0)
  return("ext2fs");
 if (strcmp(kind, "xfs") == 0 || strcmp(kind, "btrfs") == 0)
  return("zfs");
 if (strcmp(kind, "vfat") == 0)
  return("msdos");
 return(kind);
}

/** wpe_mount_shim_number - The device number of mount @n of the system's own table, as FreeBSD tells it; 0: none. */
static inline int wpe_mount_shim_number(int n)
{
 FILE *table = fopen("/proc/self/mountinfo", "re");
 char line[WPE_MOUNT_SHIM_LINE];
 int major = 0, minor = 0;

 if (table == NULL)
  return(0);
 while (n >= 0 && fgets(line, (int)sizeof line, table) != NULL)
  n--;
 if (n >= 0 || sscanf(line, "%*d %*d %d:%d", &major, &minor) != 2)
  major = minor = 0;
 fclose(table);
 return(major * 1048576 + minor);
}

static inline int wpe_mount_shim_list(struct wpe_mount_shim *buf, long bytes)
{
 const char *named = getenv(WPE_MOUNT_SHIM_VAR);
 FILE *table = setmntent(named != NULL ? named : "/proc/self/mounts", "re");
 struct mntent entry;
 char line[WPE_MOUNT_SHIM_LINE];
 long room = bytes / (long)sizeof *buf;
 int n = 0;

 if (table == NULL)
  return(-1);
 while (getmntent_r(table, &entry, line, (int)sizeof line) != NULL && (buf == NULL || n < room))
 {
  if (buf != NULL)
  {
   snprintf(buf[n].f_mntonname, sizeof buf[n].f_mntonname, "%s", entry.mnt_dir);
   snprintf(buf[n].f_fstypename, sizeof buf[n].f_fstypename, "%s",
            named != NULL ? entry.mnt_type : wpe_mount_shim_kind(entry.mnt_type));
   buf[n].f_fsid.val[0] = named != NULL ? entry.mnt_freq : wpe_mount_shim_number(n);
   buf[n].f_fsid.val[1] = 0;
  }
  n++;
 }
 endmntent(table);
 return(n);
}

#endif
