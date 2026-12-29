/*
 * autorun-bt: put com.apple.bluetoothd (and com.apple.BlueTool) back among launchd's jobs on the Galaxy S7's iOS 27
 * root, where the root build left bluetoothd out. It goes to /private/var/herolte/autorun (the kernel's drop zone; the
 * root's com.herolte.autorun job runs that once a boot, as root) and takes effect from the boot after.
 *
 * THIS WRITES TO THE SYSTEM VOLUME: /System/Library/xpc/launchd.plist (and launchd-disabled.plist, and launchd's
 * disabled.plist where it switches a job off). The files as they were are kept once in /private/var/herolte/backup/.
 *   autorun-bt          only with herobt=1 on the boot line; writes only when something has to change
 *   autorun-bt undo     the kept files put back
 * Then, once a start, iOS's own litter is cleared (clean27.c), and new web apps are put on the home screen (clips27.c).
 * NOT RUN ON A PHONE.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define XPC             "/System/Library/xpc/"
#define DAEMONS         "/System/Library/LaunchDaemons/"
#define OVERRIDES       "/private/var/db/com.apple.xpc.launchd/disabled.plist"
#define BACKUP          "/private/var/herolte/backup/"

static const struct file {
	const char *path, *kept;
} files[] = {
	{ XPC "launchd.plist", BACKUP "launchd.plist" },
	{ XPC "launchd-disabled.plist", BACKUP "launchd-disabled.plist" },
	{ OVERRIDES, BACKUP "disabled.plist" },
};

static unsigned char *
slurp(const char *path, size_t *size)
{
	struct stat st;
	int fd = open(path, O_RDONLY);
	unsigned char *data = NULL;

	if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0 && (data = malloc((size_t)st.st_size)) != NULL) {
		size_t got = 0;
		ssize_t n;

		while (got < (size_t)st.st_size && (n = read(fd, data + got, (size_t)st.st_size - got)) > 0) {
			got += (size_t)n;
		}
		if (got != (size_t)st.st_size) {
			free(data);
			data = NULL;
		}
		*size = got;
	}
	if (fd >= 0) {
		close(fd);
	}
	return data;
}

/* written beside it and renamed over it: the file is whole or it is as before; owner and mode kept */
static bool
spill(const char *path, const void *data, size_t size)
{
	char temp[256];
	struct stat st;
	bool had = stat(path, &st) == 0;
	bool ok;
	int fd;

	snprintf(temp, sizeof(temp), "%s.herolte-new", path);
	(void)unlink(temp);
	if ((fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0644)) < 0) {
		printf("autorun-bt: %s: %s\n", temp, strerror(errno));
		return false;
	}
	ok = write(fd, data, size) == (ssize_t)size;
	ok = ok && (!had || (fchown(fd, st.st_uid, st.st_gid) == 0 && fchmod(fd, st.st_mode & 07777) == 0));
	ok = ok && fsync(fd) == 0;
	ok = (close(fd) == 0) && ok;
	ok = ok && rename(temp, path) == 0;
	if (!ok) {
		printf("autorun-bt: %s not written: %s\n", path, strerror(errno));
		(void)unlink(temp);
	}
	return ok;
}

static CFMutableDictionaryRef
load(const char *path)
{
	size_t n = 0;
	unsigned char *data = slurp(path, &n);
	CFPropertyListRef p = NULL;

	if (data != NULL) {
		CFDataRef d = CFDataCreate(NULL, data, (CFIndex)n);

		p = CFPropertyListCreateWithData(NULL, d, kCFPropertyListMutableContainersAndLeaves, NULL, NULL);
		CFRelease(d);
		free(data);
	}
	if (p != NULL && CFGetTypeID(p) != CFDictionaryGetTypeID()) {
		CFRelease(p);
		p = NULL;
	}
	return (CFMutableDictionaryRef)p;
}

/* the first version of a file is the one kept */
static bool
keep(const struct file *f)
{
	struct stat st;
	size_t n = 0;
	unsigned char *data;
	bool ok;

	if (stat(f->kept, &st) == 0) {
		return true;
	}
	(void)mkdir(BACKUP, 0700);
	data = slurp(f->path, &n);
	ok = data != NULL && spill(f->kept, data, n);
	free(data);
	return ok;
}

static bool
store(const struct file *f, CFDictionaryRef plist)
{
	CFDataRef d = CFPropertyListCreateData(NULL, plist, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
	bool ok = d != NULL && keep(f) && spill(f->path, CFDataGetBytePtr(d), (size_t)CFDataGetLength(d));

	if (d != NULL) {
		CFRelease(d);
	}
	return ok;
}

static CFMutableDictionaryRef
daemons(CFMutableDictionaryRef plist)
{
	CFTypeRef d = plist != NULL ? CFDictionaryGetValue(plist, CFSTR("LaunchDaemons")) : NULL;

	return d != NULL && CFGetTypeID(d) == CFDictionaryGetTypeID() ? (CFMutableDictionaryRef)d : NULL;
}

static bool
line_has_herobt(void)
{
	static char line[4096];
	size_t n = sizeof(line) - 1;

	if (sysctlbyname("kern.bootargs", line, &n, NULL, 0) != 0) {
		return false;
	}
	for (const char *p = line; (p = strstr(p, "herobt=1")) != NULL; p++) {
		if ((p == line || p[-1] == ' ') && (p[8] == '\0' || p[8] == ' ')) {
			return true;
		}
	}
	return false;
}

static int
undo(void)
{
	int failed = 0;

	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		size_t n = 0;
		unsigned char *data = slurp(files[i].kept, &n);

		if (data != NULL) {
			failed += !spill(files[i].path, data, n);
			printf("autorun-bt: %s put back\n", files[i].path);
			free(data);
		}
	}
	return failed != 0;
}

extern void clean27(void);              /* clean27.c */
extern void clips27(void);              /* clips27.c */

static int
jobs_on(int argc, char **argv)
{
	static const char *const names[] = { "com.apple.bluetoothd", "com.apple.BlueTool" };
	CFMutableDictionaryRef main_plist, off_plist, overrides, jobs, off;
	bool main_changed = false, off_changed = false, over_changed = false;

	if (argc > 1 && strcmp(argv[1], "undo") == 0) {
		return undo();
	}
	if (!line_has_herobt()) {
		printf("autorun-bt: no herobt=1 on the boot line: nothing changed\n");
		return 0;
	}
	main_plist = load(files[0].path);
	off_plist = load(files[1].path);
	overrides = load(files[2].path);
	if ((jobs = daemons(main_plist)) == NULL || CFDictionaryGetCount(jobs) < 100) {
		printf("autorun-bt: launchd.plist was not read as expected: nothing changed\n");
		return 1;
	}
	off = off_plist;                        /* (launchd-disabled.plist is flat: job path -> job, no LaunchDaemons in it) */

	for (size_t i = 0; i < 2; i++) {
		char key_text[128];
		snprintf(key_text, sizeof(key_text), DAEMONS "%s.plist", names[i]);
		CFStringRef key = CFStringCreateWithCString(NULL, key_text, kCFStringEncodingUTF8);
		CFStringRef label = CFStringCreateWithCString(NULL, names[i], kCFStringEncodingUTF8);
		CFMutableDictionaryRef job = (CFMutableDictionaryRef)CFDictionaryGetValue(jobs, key);

		if (job == NULL && off != NULL && (job = (CFMutableDictionaryRef)CFDictionaryGetValue(off, key)) != NULL) {
			CFDictionarySetValue(jobs, key, job);   /* (retained by jobs before it leaves off) */
			CFDictionaryRemoveValue(off, key);
			main_changed = off_changed = true;
			printf("autorun-bt: %s taken from launchd-disabled.plist\n", names[i]);
		}
		if (job == NULL) {
			printf("autorun-bt: %s is in neither list: left out\n", names[i]);
		} else if (CFDictionaryContainsKey(job, CFSTR("Disabled"))) {
			CFDictionaryRemoveValue(job, CFSTR("Disabled"));
			main_changed = true;
		}
		if (overrides != NULL && CFDictionaryGetValue(overrides, label) == kCFBooleanTrue) {
			CFDictionarySetValue(overrides, label, kCFBooleanFalse);
			over_changed = true;
		}
		CFRelease(label);
		CFRelease(key);
	}
	/* launchd.plist first: a job in both lists is harmless, a job in neither is not */
	if (main_changed && !store(&files[0], main_plist)) {
		return 1;
	}
	if (off_changed && !store(&files[1], off_plist)) {
		return 1;
	}
	if (over_changed && !store(&files[2], overrides)) {
		return 1;
	}
	sync();
	printf("autorun-bt: %s\n", main_changed || over_changed ? "jobs changed: they start from the next boot" : "nothing to change");
	return 0;
}

int
main(int argc, char **argv)
{
	int ret = jobs_on(argc, argv);

	fflush(stdout);
	if (argc == 1) {
		sleep(60);              /* the home screen first */
		clips27();
		clean27();
	}
	return ret;
}
