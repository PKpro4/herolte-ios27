/*
 * clips27(): web apps on the home screen, once (autorun-bt, bt_enable.c): each folder of /private/var/herolte/webclips, a
 * <UUID>.webclip with an Info.plist and an icon.png as Safari's "Add to Home Screen" makes, copied to the user's
 * Library/WebClips where there is none of that name. SpringBoard shows them from its next start on. Once: a web app taken
 * off the home screen does not come back. Another set of them: another number in webclips/set.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FROM    "/private/var/herolte/webclips"
#define DONE    "/private/var/herolte/webclips-done"
#define LIBRARY "/private/var/mobile/Library"
#define MOBILE  501

/* a small file's bytes; -1: not there or larger than SIZE */
static ssize_t
get(int dir, const char *name, char *to, size_t size)
{
	int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW);
	ssize_t n = fd >= 0 ? read(fd, to, size) : -1;

	if (fd >= 0) {
		close(fd);
	}
	return n == (ssize_t)size ? -1 : n;
}

static bool
put(int dir, const char *name, const char *data, ssize_t size, uid_t owner)
{
	int fd = openat(dir, name, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
	bool ok = fd >= 0 && write(fd, data, (size_t)size) == size && fchown(fd, owner, owner) == 0;

	return (fd < 0 || close(fd) == 0) && ok;
}

/* folder NAME of DIR, made if it is not there; *made says which */
static int
folder(int dir, const char *name, bool *made)
{
	int fd;

	*made = mkdirat(dir, name, 0755) == 0;
	fd = *made || errno == EEXIST ? openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW) : -1;
	if (fd >= 0 && *made && fchown(fd, MOBILE, MOBILE) != 0) {
		close(fd);
		fd = -1;
	}
	return fd;
}

void
clips27(void)
{
	static const char *const files[] = { "Info.plist", "icon.png" };
	static char data[256 * 1024];
	char set[64], done[64];
	unsigned added = 0, there = 0, failed = 0;
	int from = open(FROM, O_RDONLY | O_DIRECTORY | O_NOFOLLOW), library, to;
	ssize_t n, m;
	struct dirent *e;
	bool made;
	DIR *d;

	if (from < 0) {
		return;
	}
	n = get(from, "set", set, sizeof(set));
	m = get(AT_FDCWD, DONE, done, sizeof(done));
	if (n <= 0 || (n == m && memcmp(set, done, (size_t)n) == 0)) {
		close(from);
		return;
	}
	library = open(LIBRARY, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
	to = library >= 0 ? folder(library, "WebClips", &made) : -1;
	d = to >= 0 ? fdopendir(dup(from)) : NULL;
	while (d != NULL && (e = readdir(d)) != NULL) {
		const char *dot = strrchr(e->d_name, '.');
		int a, b;
		bool ok = true;

		if (dot == NULL || strcmp(dot, ".webclip") != 0 || (a = openat(from, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) < 0) {
			continue;
		}
		b = folder(to, e->d_name, &made);
		for (size_t i = 0; b >= 0 && made && i < sizeof(files) / sizeof(files[0]); i++) {
			ssize_t size = get(a, files[i], data, sizeof(data));

			ok = size > 0 && put(b, files[i], data, size, MOBILE) && ok;
		}
		if (b < 0 || !ok) {
			failed++;
		} else if (made) {
			added++;
		} else {
			there++;
		}
		if (b >= 0) {
			close(b);
		}
		close(a);
	}
	if (d != NULL) {
		closedir(d);
	}
	if (to >= 0) {
		close(to);
	}
	if (library >= 0) {
		close(library);
	}
	if (d != NULL && failed == 0) {
		(void)put(AT_FDCWD, DONE, set, n, 0);
	}
	close(from);
	printf("clips27: %u web apps added, %u there already, %u failed\n", added, there, failed);
}
