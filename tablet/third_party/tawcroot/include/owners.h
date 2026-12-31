/* Persistent file ownership (`--owners`).
 *
 * The app uid owns every file on the host, so without this a guest that
 * switches uids (Android: system, app uids) sees no ownership at all.
 * With it, st_uid/st_gid come from the shared table in `<store>/owners`
 * (include/owners_table.h): files without an entry are root:root, files
 * a non-root guest creates belong to its fsuid/fsgid, chown follows the
 * kernel's rules for the virtual identity (CAP_CHOWN only at euid 0),
 * and removing the last name of an inode drops its entry so a reused
 * inode number starts clean.
 *
 * Permission checks are not emulated: the kernel still sees the app uid
 * everywhere. The one exception is shared storage, below. Enabled per session (TAWC_NS_OWNERS) and inherited across
 * fork and exec. Async-signal-safe.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

struct statx;

/* --owners: create the table under the store dir and turn the session
 * flag on. -errno when there is no store. */
long tawcroot_owners_setup(void);
int  tawcroot_owners_on(void);

/* Report the recorded owner (root when none). */
void tawcroot_owners_stat(struct stat *st);
void tawcroot_owners_statx(struct statx *sx);

/* chown on the inode `st` describes; uid/gid of -1 keep the field.
 * Returns 0 or -EPERM (non-root changing the owner, or a group it is
 * not in) or a table error. */
long tawcroot_owners_chown(const struct stat *st, uint32_t uid, uint32_t gid);

/* A guest just created this inode: record the creator. */
void tawcroot_owners_created_fd(int fd);
void tawcroot_owners_created_at(int dirfd, const char *path);

/* Around a call that takes a name away (unlink, or rename onto it). While we
 * hold the file its inode number cannot go to a new one, so the entry we drop
 * is that of the file that died: another process may create a file in the
 * same moment, and got a number whose entry was then dropped. `pin` returns
 * what `unpin` takes. */
int  tawcroot_owners_pin(int dirfd, const char *path);
void tawcroot_owners_unpin(int pin);
/* unlinkat(2) where the runtime removes a file the guest may have given an owner; with the switch `owners_gone` (tune.h) the entry
 * goes with it. */
long tawcroot_owners_unlink(int dirfd, const char *path, int flags);

/* Android's shared storage (a bind with `shared`, path.h). Android answers
 * there through the media provider, which decides for each app; the bind
 * leads to the files themselves. So an app's uid reaches by path only
 * `USER/Android/{data,media,obb}/NAME` when that folder is recorded as its
 * own, and may look at the folders above. Everything else it gets as Android
 * tells apps to: from the media provider or a file dialog, as an open file.
 * System uids and members of media_rw (the media provider itself) pass.
 * An app that holds "access to all files" is in external_storage (1077),
 * put there by Android: it reaches all of its own user's files, and other
 * apps' folders in Android/data and Android/obb only with ext_data_rw and
 * ext_obb_rw. The storage provider behind every file dialog is such an app.
 * An app that only looks into a public folder gets an empty one instead:
 * `suffix`, the resolved path below the bind (`cap` bytes long at most),
 * then names that. Returns 0 or -EACCES. */
#define TAWCROOT_SHARED_EMPTY "empty"  /* made by our vold stand-in beside the users' folders */
long tawcroot_owners_shared(int base_fd, char *suffix, size_t cap, int write);

/* Is the caller an Android app (its uid says so) in a view where a rule about
 * paths holds for apps? Then the calls that would take it out of the rule
 * answer as Android does: no chroot, no mount, no user namespace, no set-id
 * at exec; and /proc's links to a cwd, a root or another process's file are
 * walked by us, not by the kernel. This covers calls through the runtime.
 * Native code that works against the runtime can go around it: all guest
 * apps are one uid to the host kernel. */
int tawcroot_owners_confined(void);

/* The programs of installed apps, below /data/app. On a phone their folders
 * belong to the system, and ART relies on it: it refuses a program file that
 * the app could write (apps for Android 14 and newer). Here every file is
 * writable for the host's one uid, so with the switch `apps_ro` (tune.h) the
 * path layer refuses the change: root (init, installd), the system server
 * and artd, which compiles, may write there, nobody else. The same for the
 * two other places where Android keeps programs: updates that wait for a
 * restart, and the backup before an update, which is a second name of the
 * installed program. The rule goes by the path: a caller that is no app and
 * none of the three (adb's shell) can still write by a descriptor it holds.
 * `suffix` is a resolved path below the root; /data itself counts too,
 * because under another name it would have no rule. */
static inline int tawcroot_apps_path(const char *suffix)
{
	static const char *const places[] = { "data/app", "data/app-staging", "data/rollback" };
	for (size_t k = 0; k < sizeof places / sizeof *places; k++) {
		size_t i = 0;
		while (places[k][i] && suffix[i] == places[k][i]) i++;
		if ((!places[k][i] && (!suffix[i] || suffix[i] == '/')) || (i == 4 && !suffix[4])) return 1;
	}
	return 0;
}
/* May the caller change them? 0 or -EACCES. */
long tawcroot_owners_apps(void);

/* The folders of a user, /data/system_ce/N and seven like it. On a phone root makes them (vold, installd); the system server could not.
 * Here it can, and after a removal one of its late writers does: the folder is back until the next start. With the switch `user_dirs`
 * (tune.h) a caller whose fsuid, the one the new folder would belong to, is not root gets -EACCES. It is asked before a mkdir, with the
 * path as the host will get it, and answers for a name of digits in one of the eight folders, compared by the folder itself, not by its
 * text. What has this name already is -EEXIST for everybody, first. This keeps the disk tidy; it is no protection between apps, and it
 * stops nothing but mkdir.
 * Root is let through, for whatever user. Where that user is gone (none of Android's three files about it is there) `made` writes a
 * line; whether the user is gone never decides about the call. The lines are in `<store>/user-dirs`, which the guest cannot see: at
 * most 8 of one process, none twice, and none any more when the file has 64 KB. */
struct tawcroot_user_dir {
	int  place;     /* which of the eight, or -1 */
	char user[24];  /* N, cut when it is longer */
};
long tawcroot_user_dir_ask(int dirfd, const char *path, char *buf, struct tawcroot_user_dir *u);
void tawcroot_user_dir_made(const struct tawcroot_user_dir *u);
#define TAWCROOT_USER_DIRS_LOG "/user-dirs"
#define TAWCROOT_USER_DIRS_MAX 65536

/* Does the file behind `fd` belong to the caller, by the ownership table? */
int tawcroot_owners_mine(int fd);
