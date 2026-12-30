/*
 * appstore27: puts the package managers Zebra and Sileo on the Galaxy S7's installed iOS 27: the Procursus rootless
 * prefix /private/var/jb (reached as /var/jb), from /private/var/herolte/appstore/jb.tar.gz. The tar is not in this
 * repository; it is made on the builder's machine from Procursus' own published files.
 *
 * It runs as root once a boot, as /private/var/herolte/autorun (the root's com.herolte.autorun job). There is one autorun
 * slot: the tool that had it goes to /private/var/herolte/autorun-next, which is run first.
 *
 * THIS WRITES TO THE SYSTEM VOLUME, and only this:
 *   /private/var/jb              the prefix (needs 1 GB free, or nothing is done)
 *   /bin/{chmod,cp,mkdir,mv,rm}  links into the prefix (Sileo runs them by these names); only where there is nothing
 *   /Applications/X.app          a copy of each app of the prefix, marked .scion-prefix-app; only where there is nothing
 *   /private/var/mobile/tmp      where Sileo's downloads go
 *   LaunchServices' databases    dropped when a copy was made or removed, so that lsd rebuilds them (that is how an app
 *                                gets its icon on this port: uicache cannot register one)
 * launchd's job lists are not touched. No tweak injection, no OpenSSH, no daemon.
 *
 *   appstore27          install if needed, then what is done once a boot (prefix's prep.sh)
 *   appstore27 undo     all of the above taken off again, with what was installed into the prefix; it then stays off
 *   appstore27 redo     allowed to install again (needs the tar once more)
 * With no shell on the phone: a file /private/var/herolte/appstore/undo (or redo) in a drop package does the same.
 *
 * remove_tree, copy_file, copy_tree and the once-a-boot steps follow userland/src/jb_seed.c of Scion / HakiOS
 * (github.com/Scion-Project/scion-kernel; MIT License, Copyright (c) 2025-2026 the HakiOS authors). The marked copies in
 * /Applications follow their tools/ios27/sileo/pm-app.sh (MIT-0).
 *
 * Build: clang ... -o appstore27 appstore27.c -lz
 * Test build (Linux, a scratch directory for the root): -DROOT_DIR='"/some/dir"' -DTESTING

 */
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/vfs.h>
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#ifndef ROOT_DIR
#define ROOT_DIR ""
#endif
#define P(path)      ROOT_DIR path

#define VAR          P("/private/var")
#define HERO         P("/private/var/herolte")
#define DIRS         P("/private/var/herolte/appstore")
#define TARBALL      DIRS "/jb.tar.gz"
#define UNDO_FLAG    DIRS "/undo"
#define REDO_FLAG    DIRS "/redo"
#define OFF_MARK     DIRS "/undone"             /* "undoing" or "done" */
#define LS_PENDING   DIRS "/ls-pending"         /* copies changed, the databases not dropped yet */
#define PREFIX       P("/private/var/jb")
#define TEMP         P("/private/var/.jb-seeding")
#define REMOVING     P("/private/var/.jb-removing")
#define MARK         PREFIX "/.seeded"
#define MARK_TEXT    "appstore27\n"
#define APPS         P("/Applications")
#define APP_MARK     "/.scion-prefix-app"
#define LOG          P("/private/var/log/scion-appstore.log")
#define ROOM         (1024ull * 1024 * 1024)

#ifdef TESTING
#define LATE         0
#else
#define LATE         30                         /* seconds: SpringBoard first */
#endif

static const char *const bin_names[] = { "chmod", "cp", "mkdir", "mv", "rm" };

static char buffer[256 * 1024];

static void __attribute__((format(printf, 1, 2)))
say(const char *fmt, ...)
{
	char line[1400];
	va_list ap;
	int fd;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line) - 1, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	printf("appstore27: %s", line);
	fflush(stdout);
	if ((fd = open(LOG, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0644)) >= 0) {
		(void)!write(fd, line, strlen(line));
		close(fd);
	}
}

/* tests: APPSTORE27_CRASH=N ends the program at the Nth step, as a reset would */
static void
step(void)
{
#ifdef TESTING
	static long n;
	const char *at = getenv("APPSTORE27_CRASH");

	if (at != NULL && ++n == atol(at)) {
		printf("appstore27: TEST: stopped at step %ld\n", n);
		fflush(stdout);
		_exit(99);
	}
#endif
}

static bool
join(char *out, size_t size, const char *dir, const char *name)
{
	int n = snprintf(out, size, "%s/%s", dir, name);

	if (n < 0 || (size_t)n >= size) {
		say("%s/%s: the path is too long", dir, name);
		return false;
	}
	return true;
}

static bool
there(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

static bool
put_text(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
	bool ok;

	if (fd < 0) {
		say("%s: %s", path, strerror(errno));
		return false;
	}
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text) && fsync(fd) == 0;
	return (close(fd) == 0) && ok;
}

static bool
has_text(const char *path, const char *text)
{
	char have[64] = "";
	int fd = open(path, O_RDONLY | O_NOFOLLOW);
	ssize_t n;

	if (fd < 0) {
		return false;
	}
	n = read(fd, have, sizeof(have) - 1);
	close(fd);
	have[n > 0 ? n : 0] = 0;
	return strcmp(have, text) == 0;
}

/* PATH, gone, whatever it is (a link is removed, not followed) */
static void
remove_tree(const char *path)
{
	struct stat st;

	if (lstat(path, &st) != 0) {
		return;
	}
	if (S_ISDIR(st.st_mode)) {
		DIR *dir = opendir(path);
		struct dirent *de;
		char sub[1024];

		while (dir != NULL && (de = readdir(dir)) != NULL) {
			if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0 &&
			    join(sub, sizeof(sub), path, de->d_name)) {
				remove_tree(sub);
			}
		}
		if (dir != NULL) {
			closedir(dir);
		}
		rmdir(path);
	} else {
		unlink(path);
	}
}

/* ---- the tar ---------------------------------------------------------------------------------------------------- */

static bool
read_all(gzFile z, void *out, size_t size)
{
	return gzread(z, out, (unsigned)size) == (int)size;
}

static long long
octal(const unsigned char *s, size_t n)
{
	long long v = 0;
	size_t i = 0;

	while (i < n && s[i] == ' ') {
		i++;
	}
	for (; i < n && s[i] != 0 && s[i] != ' '; i++) {
		if (s[i] < '0' || s[i] > '7') {
			return -1;
		}
		v = v * 8 + (s[i] - '0');
	}
	return v;
}

/* relative, and no component empty, "." or ".." */
static bool
safe_name(const char *name)
{
	for (const char *p = name;;) {
		size_t n = strcspn(p, "/");

		if (n == 0 || (n <= 2 && strncmp(p, "..", n) == 0)) {
			return false;
		}
		if (p[n] == 0) {
			return true;
		}
		p += n + 1;
	}
}

/* the directory NAME lies in, under ROOTFD, opened component by component: never through a link */
static int
parent_of(int rootfd, char *name, const char **leaf)
{
	int fd = dup(rootfd);
	char *p = name, *slash;

	while (fd >= 0 && (slash = strchr(p, '/')) != NULL) {
		int next;

		*slash = 0;
		next = openat(fd, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
		close(fd);
		fd = next;
		*slash = '/';
		p = slash + 1;
	}
	*leaf = p;
	return fd;
}

static bool
unpack_entry(gzFile z, int rootfd, char *name, const char *link, int type, mode_t mode, uid_t uid, gid_t gid, long long size)
{
	const char *leaf;
	size_t len = strlen(name);
	bool ok = false;
	int dfd, fd;

	while (len > 0 && name[len - 1] == '/') {
		name[--len] = 0;
	}
	if (strcmp(name, ".") == 0) {
		return type == '5' && fchown(rootfd, uid, gid) == 0 && fchmod(rootfd, mode) == 0;
	}
	if (!safe_name(name) || (dfd = parent_of(rootfd, name, &leaf)) < 0) {
		say("refused in the tar: %s", name);
		return false;
	}
	if (type == '5') {
		if ((mkdirat(dfd, leaf, 0700) == 0 || errno == EEXIST) &&
		    (fd = openat(dfd, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) >= 0) {
			ok = fchown(fd, uid, gid) == 0 && fchmod(fd, mode) == 0;
			close(fd);
		}
	} else if (type == '2') {
		ok = symlinkat(link, dfd, leaf) == 0 && fchownat(dfd, leaf, uid, gid, AT_SYMLINK_NOFOLLOW) == 0;
	} else if (type == '0' || type == 0) {
		long long left = size;

		fd = openat(dfd, leaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
		ok = fd >= 0;
		while (ok && left > 0) {
			size_t want = left > (long long)sizeof(buffer) ? sizeof(buffer) : (size_t)left;

			ok = read_all(z, buffer, want) && write(fd, buffer, want) == (ssize_t)want;
			left -= (long long)want;
		}
		ok = ok && (size % 512 == 0 || read_all(z, buffer, (size_t)(512 - size % 512)));
		/* owner first: chown takes set-user-ID off */
		ok = ok && fchown(fd, uid, gid) == 0 && fchmod(fd, mode) == 0;
		if (fd >= 0) {
			ok = (close(fd) == 0) && ok;
		}
	} else {
		say("%s: a kind of entry that is not taken (%c)", name, type);
	}
	if (!ok) {
		say("%s: not unpacked: %s", name, strerror(errno));
	}
	close(dfd);
	return ok;
}

/* TARBALL (GNU tar, gzip or not) into the empty directory TO; whole, or false */
static bool
unpack(const char *tarball, const char *to)
{
	unsigned char h[512];
	char name[1024], link[1024], longname[1024] = "", longlink[1024] = "";
	gzFile z = gzopen(tarball, "rb");
	int rootfd = -1, err = Z_OK, entries = 0;
	bool ok = false, end = false;

	if (z == NULL) {
		say("%s: %s", tarball, strerror(errno));
		return false;
	}
	if (mkdir(to, 0700) != 0 || (rootfd = open(to, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) < 0) {
		say("%s: %s", to, strerror(errno));
		goto out;
	}
	while (read_all(z, h, sizeof(h))) {
		unsigned sum = 0;
		long long size, mode, uid, gid;
		int type = h[156];

		if (h[0] == 0) {
			end = true;
			break;
		}
		for (int i = 0; i < 512; i++) {
			sum += i >= 148 && i < 156 ? ' ' : h[i];
		}
		size = octal(h + 124, 12);
		mode = octal(h + 100, 8);
		uid = octal(h + 108, 8);
		gid = octal(h + 116, 8);
		if (octal(h + 148, 8) != (long long)sum || size < 0 || mode < 0 || uid < 0 || gid < 0) {
			say("the tar is damaged after %d entries", entries);
			goto out;
		}
		if (type == 'L' || type == 'K') {       /* a long name or link target for the entry after this one */
			char *into = type == 'L' ? longname : longlink;

			if (size <= 0 || size >= 1024 || !read_all(z, buffer, (size_t)((size + 511) / 512 * 512))) {
				say("the tar is damaged after %d entries", entries);
				goto out;
			}
			memcpy(into, buffer, (size_t)size);
			into[size] = 0;
			continue;
		}
		snprintf(name, sizeof(name), "%s", longname);
		if (name[0] == 0) {
			snprintf(name, sizeof(name), "%.100s", (const char *)h);
		}
		snprintf(link, sizeof(link), "%s", longlink);
		if (link[0] == 0) {
			snprintf(link, sizeof(link), "%.100s", (const char *)h + 157);
		}
		longname[0] = longlink[0] = 0;
		if (!unpack_entry(z, rootfd, name, link, type, (mode_t)(mode & 07777), (uid_t)uid, (gid_t)gid, size)) {
			goto out;
		}
		entries++;
		if (entries % 500 == 0) {
			step();
		}
	}
	/* to the end of the file, so that gzip's checksum is looked at */
	while (end && gzread(z, buffer, sizeof(buffer)) > 0) {
	}
	(void)gzerror(z, &err);
	ok = end && entries > 0 && (err == Z_OK || err == Z_STREAM_END);
	if (!ok) {
		say("the tar is cut short or damaged (%d entries read)", entries);
	} else {
		say("%d entries unpacked", entries);
	}
out:
	if (rootfd >= 0) {
		close(rootfd);
	}
	ok = (gzclose(z) == Z_OK) && ok;
	return ok;
}

/* ---- copies ----------------------------------------------------------------------------------------------------- */

/* root:wheel, the mode as it is but never writable by the group or others */
static bool
copy_file(const char *from, const char *to, mode_t mode)
{
	int in = open(from, O_RDONLY | O_NOFOLLOW), out;
	ssize_t n = 0;
	bool ok = true;

	if (in < 0) {
		return false;
	}
	out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
	if (out < 0) {
		close(in);
		return false;
	}
	while (ok && (n = read(in, buffer, sizeof(buffer))) > 0) {
		ok = write(out, buffer, (size_t)n) == n;
	}
	ok = ok && n == 0 && fchown(out, 0, 0) == 0 && fchmod(out, mode & 07755) == 0;
	ok = (close(out) == 0) && ok;
	close(in);
	return ok;
}

static bool
copy_tree(const char *from, const char *to)
{
	struct stat st, entry;
	DIR *dir;
	struct dirent *de;
	char f[1024], t[1024], link[1024];
	bool ok = true;

	if (lstat(from, &st) != 0 || mkdir(to, 0700) != 0 || (dir = opendir(from)) == NULL) {
		say("%s: %s", from, strerror(errno));
		return false;
	}
	while (ok && (de = readdir(dir)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
			continue;
		}
		ok = join(f, sizeof(f), from, de->d_name) && join(t, sizeof(t), to, de->d_name) && lstat(f, &entry) == 0;
		if (ok && S_ISDIR(entry.st_mode)) {
			ok = copy_tree(f, t);
			continue;
		}
		if (ok && S_ISLNK(entry.st_mode)) {
			ssize_t length = readlink(f, link, sizeof(link) - 1);

			link[length > 0 ? length : 0] = 0;
			ok = length > 0 && symlink(link, t) == 0 && lchown(t, 0, 0) == 0;
		} else if (ok) {
			ok = copy_file(f, t, entry.st_mode);
		}
		if (!ok) {
			say("%s: %s", f, strerror(errno));
		}
	}
	closedir(dir);
	return ok && chown(to, 0, 0) == 0 && chmod(to, st.st_mode & 07755) == 0;
}

static bool
is_app(const char *name)
{
	size_t n = strlen(name);

	return n > 4 && name[0] != '.' && strcmp(name + n - 4, ".app") == 0;
}

static bool
marked(const char *app)
{
	char mark[1100];

	snprintf(mark, sizeof(mark), "%s" APP_MARK, app);
	return there(mark);
}

/* each app of the prefix to /Applications where there is none of that name */
static bool
put_apps(void)
{
	char from[1024], to[1024], aside[1040], mark[1100];
	DIR *dir = opendir(PREFIX "/Applications");
	struct dirent *de;
	bool ok = true;

	while (dir != NULL && (de = readdir(dir)) != NULL) {
		if (!is_app(de->d_name) || !join(from, sizeof(from), PREFIX "/Applications", de->d_name) ||
		    !join(to, sizeof(to), APPS, de->d_name)) {
			continue;
		}
		snprintf(aside, sizeof(aside), "%s.scion-new", to);
		remove_tree(aside);                     /* (what a reset left) */
		if (there(to)) {
			if (!marked(to)) {
				say("%s is there and is not ours: left alone", to);
			}
			continue;
		}
		if (!put_text(LS_PENDING, "")) {
			ok = false;
			break;
		}
		step();
		/* the mark first: a half copy is known as ours and undo takes it */
		snprintf(mark, sizeof(mark), "%s" APP_MARK, aside);
		if (!copy_tree(from, aside) || !put_text(mark, "") || (step(), rename(aside, to) != 0)) {
			say("%s: not copied", to);
			remove_tree(aside);
			ok = false;
			continue;
		}
		if (snprintf(mark, sizeof(mark), "%s/giveMeRoot", to) > 0 && there(mark)) {
			chmod(mark, 04755);
		}
		say("%s: copied from the prefix", to);
		step();
	}
	if (dir != NULL) {
		closedir(dir);
	}
	return ok;
}

/* every marked copy off /Applications */
static void
take_apps(void)
{
	char path[1024];
	DIR *dir = opendir(APPS);
	struct dirent *de;

	while (dir != NULL && (de = readdir(dir)) != NULL) {
		size_t n = strlen(de->d_name);
		bool half = n > 10 && strcmp(de->d_name + n - 10, ".scion-new") == 0;

		if ((!is_app(de->d_name) && !half) || !join(path, sizeof(path), APPS, de->d_name)) {
			continue;
		}
		if (half || marked(path)) {
			(void)put_text(LS_PENDING, "");
			remove_tree(path);
			say("%s removed", path);
			step();
		}
	}
	if (dir != NULL) {
		closedir(dir);
	}
}

/* ---- the rest of the root --------------------------------------------------------------------------------------- */

static void
link_target(char *out, size_t size, const char *name)
{
	snprintf(out, size, "/var/jb/usr/bin/%s", name);
}

static void
put_links(void)
{
	for (size_t i = 0; i < sizeof(bin_names) / sizeof(bin_names[0]); i++) {
		char path[1024], want[64], have[64];
		ssize_t n;

		snprintf(path, sizeof(path), "%s/%s", P("/bin"), bin_names[i]);
		link_target(want, sizeof(want), bin_names[i]);
		if (symlink(want, path) == 0) {
			(void)!lchown(path, 0, 0);
			say("%s -> %s", path, want);
			step();
			continue;
		}
		n = readlink(path, have, sizeof(have) - 1);
		have[n > 0 ? n : 0] = 0;
		if (strcmp(have, want) != 0) {
			say("%s: %s: left as it is", path, errno == EEXIST || n >= 0 ? "there already" : strerror(errno));
		}
	}
}

static void
take_links(void)
{
	for (size_t i = 0; i < sizeof(bin_names) / sizeof(bin_names[0]); i++) {
		char path[1024], want[64], have[64];
		ssize_t n;

		snprintf(path, sizeof(path), "%s/%s", P("/bin"), bin_names[i]);
		link_target(want, sizeof(want), bin_names[i]);
		n = readlink(path, have, sizeof(have) - 1);
		have[n > 0 ? n : 0] = 0;
		if (strcmp(have, want) == 0 && unlink(path) == 0) {
			say("%s removed", path);
			step();
		}
	}
}

/* runs PATH and waits, five minutes at most */
static void
run(const char *path, const char *a1, const char *a2)
{
	static char *const envp[] = { "PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin",
		                      "HOME=/var/root", NULL };
	char *const argv[] = { (char *)path, (char *)a1, (char *)a2, NULL };
	int status = 0;
	pid_t pid, got = 0;

	fflush(stdout);
	pid = fork();
	if (pid == 0) {
		execve(path, argv, envp);
		_exit(127);
	}
	for (int i = 0; pid > 0 && i < 3000; i++) {
		if ((got = waitpid(pid, &status, WNOHANG)) != 0) {
			break;
		}
		usleep(100000);
	}
	if (pid > 0 && got == 0) {
		say("%s: still running after five minutes: ended", path);
		kill(pid, SIGKILL);
		waitpid(pid, &status, 0);
	}
	if (pid < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		say("%s: status %d", path, status);
	}
}

/* prefix programs: on the phone only */
static void
run_prefix(const char *path, const char *a1, const char *a2)
{
#ifdef TESTING
	say("TEST: would run %s %s %s", path, a1 != NULL ? a1 : "", a2 != NULL ? a2 : "");
#else
	run(path, a1, a2);
#endif
}

static void
drop_ls(void)
{
	glob_t g;

	if (!there(LS_PENDING)) {
		return;
	}
	if (glob(P("/private/var/mobile/Containers/Data/InternalDaemon/*/Library/Caches/*com.apple.LaunchServices-*.csstore"),
	    0, NULL, &g) == 0) {
		for (size_t i = 0; i < g.gl_pathc; i++) {
			if (unlink(g.gl_pathv[i]) == 0) {
				say("LaunchServices database dropped: %s", g.gl_pathv[i]);
			}
		}
		globfree(&g);
	}
	if (there(PREFIX "/usr/bin/killall")) {
		run_prefix(PREFIX "/usr/bin/killall", "-9", "lsd");
	} else {
		say("restart the phone once for the home screen to see the change");
	}
	unlink(LS_PENDING);
}

/* sileolists and the user's corner are mobile's (jb_seed's for_mobile) */
static void
for_mobile(const char *root)
{
	static const char *const dirs[] = { "var/mobile", "var/mobile/Library", "var/mobile/Library/Caches",
		                            "var/mobile/Library/Preferences", "var/mobile/Documents",
		                            "var/lib/apt/sileolists", "var/lib/apt/sileolists/partial" };
	char path[1024];

	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		if (join(path, sizeof(path), root, dirs[i])) {
			(void)mkdir(path, 0755);
			(void)!lchown(path, 501, 501);
		}
	}
}

/*
 * The icon service draws an app's icon once and keeps it. Asked while it cannot answer in time (the first starts, with
 * everything being built) it kept its "no icon" picture instead, under a dozen apps' names, for good: Clock, Translate and
 * others showed a grid. That picture is one file that many records of the index name; no real icon is. Then the whole store
 * goes, before anybody asks for an icon, and is drawn anew: three times at most, ever.
 */
#define ICONS        P("/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache")
#define ICONS_AGAIN  P("/private/var/herolte/state/icons-again")
#define ICONS_SHARED 7

static int
hex(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* the name of a picture's file, <UUID>.isdata, as the index has it */
static bool
picture_id(const char *name, unsigned char id[16])
{
	int n = 0;

	if (strlen(name) != 36 + 7 || strcmp(name + 36, ".isdata") != 0) {
		return false;
	}
	for (int i = 0; i < 36; i++) {
		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (name[i] != '-') {
				return false;
			}
			continue;
		}
		if (hex(name[i]) < 0) {
			return false;
		}
		id[n / 2] = (unsigned char)(n % 2 ? id[n / 2] | hex(name[i]) : hex(name[i]) << 4);
		n++;
	}
	return n == 32;
}

/* how many records of STORE's index name the picture that most of them name */
static int
most_shared(const char *store)
{
	char path[1024];
	struct stat st;
	unsigned char *index = NULL;
	struct dirent *de;
	DIR *dir;
	int fd, most = 0;

	if (!join(path, sizeof(path), store, "store.index") || (fd = open(path, O_RDONLY | O_NOFOLLOW)) < 0) {
		return 0;
	}
	if (fstat(fd, &st) == 0 && st.st_size >= 16 && st.st_size <= 64 << 20 && (index = malloc((size_t)st.st_size)) != NULL &&
	    read(fd, index, (size_t)st.st_size) == (ssize_t)st.st_size && (dir = opendir(store)) != NULL) {
		while ((de = readdir(dir)) != NULL) {
			unsigned char id[16];
			int n = 0;

			if (!picture_id(de->d_name, id)) {
				continue;
			}
			for (off_t o = 0; o + 16 <= st.st_size; o += 4) {
				n += index[o] == id[0] && memcmp(index + o, id, 16) == 0;
			}
			most = n > most ? n : most;
		}
		closedir(dir);
	}
	free(index);
	close(fd);
	return most;
}

static void
icons_again(void)
{
	char store[1024], times[2] = { '0', 0 };
	struct dirent *de;
	DIR *dir;
	bool gone = false;
	int fd = open(ICONS_AGAIN, O_RDONLY | O_NOFOLLOW);

	if (fd >= 0) {
		(void)!read(fd, times, 1);
		close(fd);
	}
	if ((dir = opendir(ICONS)) == NULL) {
		return;
	}
	while ((de = readdir(dir)) != NULL) {
		int n;

		if (de->d_name[0] == '.' || !join(store, sizeof(store), ICONS, de->d_name) || (n = most_shared(store)) == 0) {
			continue;
		}
		if (n < ICONS_SHARED || times[0] < '0' || times[0] > '2') {
			say("icons: one picture has at most %d names (made anew %s times)", n, times);
			continue;
		}
		times[0]++;
		if (!put_text(ICONS_AGAIN, times)) {    /* (never without the count) */
			break;
		}
		remove_tree(store);
		gone = true;
		say("icons: %d names had the same picture: all are drawn anew (%s of 3)", n, times);
		break;
	}
	closedir(dir);
	if (gone && there(PREFIX "/usr/bin/killall")) {
		run_prefix(PREFIX "/usr/bin/killall", "-9", "iconservicesagent");
	}
}

/* The graphics programs write their log only into a file that is there, and it never ends: only tests (a 1 in "sample") have one */
static void
test_logs_off(void)
{
	char yes[2] = { '0', 0 };
	int fd = open(P("/private/var/herolte/sample"), O_RDONLY | O_NOFOLLOW);

	if (fd >= 0) {
		(void)!read(fd, yes, 1);
		close(fd);
	}
	if (yes[0] != '1') {
		(void)unlink(P("/private/var/herolte/state/mtl2.log"));
		(void)unlink(P("/private/var/herolte/m2v-cache/u501/pipelines.log"));
		(void)unlink(P("/private/var/herolte/m2v-cache/u0/pipelines.log"));
	}
}

/* ---- what it does ----------------------------------------------------------------------------------------------- */

static int
undo(void)
{
	say("taking the package managers off");
	(void)mkdir(DIRS, 0755);
	if (!put_text(OFF_MARK, "undoing")) {
		return 1;
	}
	step();
	remove_tree(TEMP);
	take_apps();
	take_links();
	drop_ls();                              /* (before the prefix goes: its killall) */
	step();
	if (has_text(MARK, MARK_TEXT)) {
		remove_tree(REMOVING);
		if (rename(PREFIX, REMOVING) != 0) {
			say("%s: %s", PREFIX, strerror(errno));
			return 1;
		}
		step();
	} else if (there(PREFIX)) {
		say("%s is not one this program made: left alone", PREFIX);
	}
	remove_tree(REMOVING);
	unlink(TARBALL);
	unlink(UNDO_FLAG);
	(void)put_text(OFF_MARK, "done");
	sync();
	say("taken off");
	return 0;
}

static unsigned long long
free_bytes(void)
{
	struct statfs fs;

#ifdef TESTING
	if (getenv("APPSTORE27_FREE") != NULL) {
		return strtoull(getenv("APPSTORE27_FREE"), NULL, 10);
	}
#endif
	return statfs(VAR, &fs) == 0 ? (unsigned long long)fs.f_bavail * (unsigned long long)fs.f_bsize : 0;
}

static int
install(void)
{
	if (!has_text(MARK, MARK_TEXT)) {
		if (there(PREFIX)) {
			say("%s is there and was not made by this program: nothing changed", PREFIX);
			return 1;
		}
		if (!there(TARBALL)) {
			say("no %s: nothing to do", TARBALL);
			return 0;
		}
		if (free_bytes() < ROOM) {
			say("only %llu MB free, %llu needed: nothing changed", free_bytes() >> 20, ROOM >> 20);
			return 0;
		}
		sleep(LATE);
		remove_tree(TEMP);
		step();
		if (!unpack(TARBALL, TEMP)) {
			remove_tree(TEMP);
			return 1;
		}
		for_mobile(TEMP);
		step();
		if (!put_text(TEMP "/.seeded", MARK_TEXT)) {
			remove_tree(TEMP);
			return 1;
		}
		sync();
		if (rename(TEMP, PREFIX) != 0) {
			say("rename to %s: %s", PREFIX, strerror(errno));
			remove_tree(TEMP);
			return 1;
		}
		sync();
		say("the prefix is at %s", PREFIX);
		step();
	}
	/* each boot, each of these only where something is missing */
	put_links();
	if (mkdir(P("/private/var/mobile/tmp"), 0755) == 0) {
		(void)!chown(P("/private/var/mobile/tmp"), 501, 501);
	}
	if (!put_apps()) {
		return 1;
	}
	/* prep.sh: dpkg's "firmware" record, the users' database, the apps kept the same in /Applications, uicache wrapped */
	if (there(PREFIX "/prep.sh")) {
		run_prefix(PREFIX "/bin/sh", PREFIX "/prep.sh", NULL);
	}
	drop_ls();
	unlink(TARBALL);                        /* (40 MB; a new drop package writes it again and it goes again) */
	sync();
	say("ready");
	return 0;
}

int
main(int argc, char **argv)
{
	const char *self = argc > 0 ? argv[0] : "";
	const char *base = strrchr(self, '/') != NULL ? strrchr(self, '/') + 1 : self;

	umask(022);
	if (geteuid() != 0) {
		printf("appstore27: needs to be root\n");
		return 1;
	}
	if (argc > 1 && strcmp(argv[1], "undo") == 0) {
		return undo();
	}
	if (argc > 1 && strcmp(argv[1], "redo") == 0) {
		unlink(OFF_MARK);
		return 0;
	}
	if (argc > 1) {
		printf("usage: appstore27 [undo|redo]\n");
		return 2;
	}
	icons_again();
	test_logs_off();
	/* the tool that had the autorun slot before */
	if (strcmp(base, "autorun") == 0 && access(HERO "/autorun-next", X_OK) == 0) {
		run(HERO "/autorun-next", NULL, NULL);
	}
	if (there(REDO_FLAG)) {
		unlink(OFF_MARK);
		unlink(UNDO_FLAG);
		unlink(REDO_FLAG);
	}
	if (there(UNDO_FLAG) || has_text(OFF_MARK, "undoing")) {
		return undo();
	}
	if (there(OFF_MARK)) {
		unlink(TARBALL);
		say("switched off by undo: nothing to do");
		return 0;
	}
	return install();
}
