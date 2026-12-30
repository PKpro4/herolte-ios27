/*
 * bt.dylib: what iOS 27's bluetoothd and BlueTool need on the Galaxy S7 (BCM4359 on UART1, powered and patched by the
 * kernel, herobt=1). One library, inserted into both by name:
 *   sweetinject=...;/private/var/herolte/lib/bt.dylib,bluetoothd,BlueTool
 *
 * In bluetoothd: BT_HCI_TRANSPORT is set to the kernel's com.apple.uart.bluetooth at 115200 before main() reads it;
 * the scan core and LP core overrides are written to com.apple.MobileBluetooth.debug; openpty()'s central end is made
 * non-blocking (as Scion's hakios_bluetoothd.c).
 * In BlueTool: MobileGestalt's ReleaseType is "Vendor" (as Scion's hakios_bluetool.c), so that it runs our scripts, and
 * /etc/bluetool/ is looked for in the drop zone, so that the system volume needs no file (the redirection is that of
 * scion-kernel userland/src/inject_bluetool.c, Apple Public Source License 2.0).
 *
 * Without herobt= on the boot line, or without the kernel's /dev/cu.bluetooth, nothing is changed.
 * Run on the phone on 29 December 2026: the chip answers, bluetoothd starts its stack.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <termios.h>
#include <unistd.h>
#include <util.h>

#ifndef BT_NODE
#define BT_NODE         "/dev/cu.bluetooth"
#endif
#ifndef BT_SCRIPTS
#define BT_SCRIPTS      "/private/var/herolte/bluetool/"
#endif
#define BT_TRANSPORT    "H4:POSIX:com.apple.uart.bluetooth,115200"      /* the only rate the S7's kernel runs */
#define ETC             "/etc/bluetool/"
#define BT_WAIT_S       20      /* the kernel patches the chip for some seconds after the start */

extern const char *getprogname(void);
extern CFTypeRef MGCopyAnswer(CFStringRef key, CFDictionaryRef options);
extern CFStringRef MGGetStringAnswer(CFStringRef key);

static bool in_bluetool;        /* BlueTool, with the kernel's Bluetooth: its answers and paths are changed */

static void
say(const char *format, ...)
{
	char line[300];
	va_list ap;
	int n = snprintf(line, sizeof(line), "HEROBT[%d]: ", getpid());

	va_start(ap, format);
	n += vsnprintf(line + n, sizeof(line) - (size_t)n, format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 2) {
		n = sizeof(line) - 2;
	}
	line[n++] = '\n';
	int console = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	(void)write(console >= 0 ? console : 2, line, (size_t)n);
	if (console >= 0) {
		close(console);
	}
}

/* herobt=1 on the boot line (2, 5 and 6 are the kernel's looks: the chip is not handed to iOS) */
static bool
line_has_herobt(const char *line)
{
	for (const char *p = line; (p = strstr(p, "herobt=1")) != NULL; p++) {
		if ((p == line || p[-1] == ' ') && (p[8] == '\0' || p[8] == ' ')) {
			return true;
		}
	}
	return false;
}

static bool
wanted(void)
{
	size_t n = 0;
	char *line;
	bool yes;

	if (sysctlbyname("kern.bootargs", NULL, &n, NULL, 0) != 0 || n == 0 || (line = calloc(1, n + 1)) == NULL) {
		return false;
	}
	yes = sysctlbyname("kern.bootargs", line, &n, NULL, 0) == 0 && line_has_herobt(line);
	free(line);
	return yes;
}

static void
no_scan_core(const char *group, const char *key, CFBooleanRef value)
{
	CFStringRef g = CFStringCreateWithCString(NULL, group, kCFStringEncodingUTF8);
	CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	CFDictionaryRef d = CFDictionaryCreate(NULL, (const void **)&k, (const void **)&value, 1, &kCFTypeDictionaryKeyCallBacks,
	    &kCFTypeDictionaryValueCallBacks);

	CFPreferencesSetAppValue(g, d, CFSTR("com.apple.MobileBluetooth.debug"));
	CFRelease(d);
	CFRelease(k);
	CFRelease(g);
}

/* ---- BlueTool ------------------------------------------------------------------------------------------------------ */

/* /etc/bluetool/X or /private/etc/bluetool/X -> the drop zone's X, where the drop zone has it */
static const char *
moved(const char *path, char *buf, size_t cap)
{
	const char *rest = NULL;
	int saved = errno;

	if (!in_bluetool || path == NULL) {
		return path;
	}
	if (strncmp(path, ETC, sizeof(ETC) - 1) == 0) {
		rest = path + sizeof(ETC) - 1;
	} else if (strncmp(path, "/private" ETC, sizeof("/private" ETC) - 1) == 0) {
		rest = path + sizeof("/private" ETC) - 1;
	}
	if (rest == NULL || (size_t)snprintf(buf, cap, BT_SCRIPTS "%s", rest) >= cap) {
		return path;
	}
	/* (inside this library, access() is libsystem's own: interposing does not apply to the interposer) */
	const char *use = access(buf, F_OK) == 0 ? buf : path;
	errno = saved;
	return use;
}

static int my_stat(const char *path, struct stat *st) { char b[1024]; return stat(moved(path, b, sizeof(b)), st); }
static int my_lstat(const char *path, struct stat *st) { char b[1024]; return lstat(moved(path, b, sizeof(b)), st); }
static int my_access(const char *path, int mode) { char b[1024]; return access(moved(path, b, sizeof(b)), mode); }
static FILE *my_fopen(const char *path, const char *mode) { char b[1024]; return fopen(moved(path, b, sizeof(b)), mode); }

static int
my_open(const char *path, int flags, ...)
{
	char b[1024];
	int mode = 0;

	if (flags & O_CREAT) {
		va_list ap;

		va_start(ap, flags);
		mode = va_arg(ap, int);
		va_end(ap);
	}
	return open(moved(path, b, sizeof(b)), flags, mode);
}

static CFTypeRef
my_MGCopyAnswer(CFStringRef key, CFDictionaryRef options)
{
	if (in_bluetool && key != NULL && CFEqual(key, CFSTR("ReleaseType"))) {
		return CFRetain(CFSTR("Vendor"));
	}
	return MGCopyAnswer(key, options);
}

static CFStringRef
my_MGGetStringAnswer(CFStringRef key)
{
	if (in_bluetool && key != NULL && CFEqual(key, CFSTR("ReleaseType"))) {
		return CFSTR("Vendor");
	}
	return MGGetStringAnswer(key);
}

/* ---- bluetoothd ---------------------------------------------------------------------------------------------------- */

static int
my_openpty(int *central, int *peripheral, char *name, struct termios *termp, struct winsize *winp)
{
	int r = openpty(central, peripheral, name, termp, winp);
	int saved = errno;

	if (r == 0 && central != NULL) {
		int flags = fcntl(*central, F_GETFL);

		if (flags >= 0) {
			(void)fcntl(*central, F_SETFL, flags | O_NONBLOCK);
		}
	}
	errno = saved;
	return r;
}

#ifndef HOST_TEST
__attribute__((used)) static const struct { const void *replacement, *replacee; } interposers[]
    __attribute__((section("__DATA,__interpose"))) = {
	{ (const void *)my_stat, (const void *)stat },
	{ (const void *)my_lstat, (const void *)lstat },
	{ (const void *)my_access, (const void *)access },
	{ (const void *)my_fopen, (const void *)fopen },
	{ (const void *)my_open, (const void *)open },
	{ (const void *)my_MGCopyAnswer, (const void *)MGCopyAnswer },
	{ (const void *)my_MGGetStringAnswer, (const void *)MGGetStringAnswer },
	{ (const void *)my_openpty, (const void *)openpty },
};
#endif

/*
 * Tests only, with a 1 in /private/var/herolte/bt/log: bluetoothd's own log. The logging library looks at OS_ACTIVITY_DT_MODE
 * before this library's constructor runs, so the program is started again in place (the same pid: launchd's) with it set.
 */
#define BT_LOG_WANTED   "/private/var/herolte/bt/log"

static void
own_log(void)
{
	static const char *const places[] = { "/private/var/herolte/state/bluetoothd.log", "/private/var/mobile/Library/Logs/bluetoothd.log",
		"/private/var/tmp/bluetoothd.log", "/dev/console" };

	int wanted = open(BT_LOG_WANTED, O_RDONLY | O_CLOEXEC);
	char yes = '0';

	if (wanted >= 0) {
		(void)read(wanted, &yes, 1);
		close(wanted);
	}
	if (yes != '1') {               /* a package cannot take a file away again, only write another one: 0 is off */
		(void)unlink(places[0]);
		return;
	}
	if (getenv("OS_ACTIVITY_DT_MODE") == NULL) {
		char **argv = *_NSGetArgv(), path[1024];
		uint32_t n = sizeof(path);

		setenv("OS_ACTIVITY_DT_MODE", "YES", 1);
		if (_NSGetExecutablePath(path, &n) == 0) {
			execv(path, argv);
		}
		say("bluetoothd was not started again for its log: error %d", errno);
		return;
	}
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		int fd = open(places[i], O_WRONLY | O_CREAT | O_APPEND | O_NOCTTY, 0644);

		if (fd >= 0) {
			(void)dup2(fd, 2);
			close(fd);
			say("bluetoothd's log goes to %s", places[i]);
			fprintf(stderr, "==== bluetoothd %d\n", getpid());
			return;
		}
	}
}

__attribute__((constructor)) static void
bt_library_init(void)
{
	const char *name = getprogname();
	bool tool = name != NULL && strcmp(name, "BlueTool") == 0;
	bool daemon = name != NULL && strcmp(name, "bluetoothd") == 0;

	if ((!tool && !daemon) || !wanted()) {
		return;
	}
	for (int i = 0; access(BT_NODE, F_OK) != 0; i++) {
		if (i >= BT_WAIT_S * 10) {
			say("in %s: no " BT_NODE " after %d s: nothing changed", name, BT_WAIT_S);
			return;
		}
		usleep(100000);
	}
	if (tool) {
		in_bluetool = true;
		say("in BlueTool: ReleaseType Vendor, " ETC " is " BT_SCRIPTS);
		return;
	}
	own_log();
	setenv("BT_HCI_TRANSPORT", BT_TRANSPORT, 1);
	no_scan_core("ScanCore", "EnableScanCore", kCFBooleanFalse);
	no_scan_core("LowPowerCoreScan", "DisableLowPowerCoreScan", kCFBooleanTrue);
	(void)CFPreferencesAppSynchronize(CFSTR("com.apple.MobileBluetooth.debug"));
	say("in bluetoothd: BT_HCI_TRANSPORT=" BT_TRANSPORT);
}
