/*
 * clean27(): iOS 27's own litter on the Galaxy S7, cleared once a start (autorun-bt, bt_enable.c). Each short or broken start
 * leaves some, and iOS does not get round to it: 425 MB of emptied-out temporary folders, 350 MB of logs and 240 MB of a
 * download given up were found after a day.
 *
 * Only what is inside the folders named below, never the folders themselves, never through a link, never on another volume.
 * Where a running program may be at work, only what was last written before this start.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

static const struct litter {
	const char *path;
	int days;                       /* only what is so many days older than this start; -1: all */
} litter[] = {
	{ "/private/var/dirs_cleaner", -1 },                         /* temporary folders of earlier starts, set aside to be deleted */
	{ "/private/var/db/diagnostics/Persist", 0 },                /* os_log's files */
	{ "/private/var/db/diagnostics/Special", 0 },
	{ "/private/var/db/diagnostics/Signpost", 0 },
	{ "/private/var/db/diagnostics/HighVolume", 0 },
	{ "/private/var/MobileAsset/AssetsV2/downloadDir", 7 },         /* downloads that did not finish (iOS goes on with newer ones) */
};

static struct {
	unsigned long long bytes;
	unsigned files, folders, kept, failed;
} did;

/* what is in the open folder fd (closed here); true: it is empty now */
static bool
empty_folder(int fd, dev_t dev, time_t before, int depth)
{
	DIR *d = fdopendir(fd);
	struct dirent *e;
	bool empty = true;

	if (d == NULL) {
		close(fd);
		did.failed++;
		return false;
	}
	/* (a folder read while its entries go may skip some: read again until a round removes nothing) */
	for (bool again = true; again;) {
		again = false;
		empty = true;
		rewinddir(d);
		while ((e = readdir(d)) != NULL) {
			struct stat st;

			if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
				continue;
			}
			empty = false;
			if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || st.st_dev != dev) {
				continue;
			}
			if (S_ISDIR(st.st_mode)) {
				int sub = depth < 40 ? openat(dirfd(d), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW) : -1;

				if (sub < 0 || !empty_folder(sub, dev, before, depth + 1) || (before != 0 && st.st_mtime >= before)) {
					continue;
				}
				if (unlinkat(dirfd(d), e->d_name, AT_REMOVEDIR) == 0) {
					did.folders++;
					again = true;
				}
			} else if (before != 0 && st.st_mtime >= before) {
				did.kept++;
			} else if (unlinkat(dirfd(d), e->d_name, 0) == 0) {
				did.files++;
				did.bytes += st.st_nlink == 1 ? (unsigned long long)st.st_blocks * 512 : 0;
				again = true;
			} else {
				did.failed++;
			}
		}
	}
	closedir(d);
	return empty;
}

static double
free_gb(void)
{
	struct statfs s;

	return statfs("/private/var", &s) == 0 ? (double)s.f_bavail * s.f_bsize / 1e9 : -1;
}

void
clean27(void)
{
	struct timeval boot = { 0, 0 };
	size_t size = sizeof(boot);
	double was = free_gb();

	if (sysctlbyname("kern.boottime", &boot, &size, NULL, 0) != 0 || boot.tv_sec < 1700000000) {
		printf("clean27: this start's time is not known: nothing cleared\n");
		return;
	}
	(void)setpriority(PRIO_DARWIN_PROCESS, 0, PRIO_DARWIN_BG);      /* behind everything else, the flash too */
	for (size_t i = 0; i < sizeof(litter) / sizeof(litter[0]); i++) {
		int fd = open(litter[i].path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
		struct stat st;

		if (fd < 0) {
			continue;
		}
		memset(&did, 0, sizeof(did));
		if (fstat(fd, &st) != 0) {
			close(fd);
			continue;
		}
		(void)empty_folder(fd, st.st_dev, litter[i].days < 0 ? 0 : boot.tv_sec - litter[i].days * 86400, 0);
		printf("clean27: %s: %u files and %u folders gone, %llu MB; %u in use kept, %u not removed\n", litter[i].path,
		    did.files, did.folders, did.bytes / 1000000, did.kept, did.failed);
	}
	printf("clean27: %.2f GB free, before %.2f\n", free_gb(), was);
}
