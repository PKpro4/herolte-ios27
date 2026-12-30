/*
 * g.dylib: keeps an iOS 27 service up that this phone gives no path to, and says why a service ends.
 * Inserted into dasd (sweetinject=...;/private/var/herolte/lib/g.dylib,dasd).
 *
 * dasd ends itself at every start on the Galaxy S7: +[NSURL fileURLWithPath:] raises on a nil path (S7's logs of
 * 29 December 2026). Here a nil path is answered with an address under /private/var/tmp that is not there, and its callers
 * are said, so that the place can be named. An uncaught Objective-C exception's name, reason and callers are said too.
 *
 * In SpringBoard, only when /private/var/herolte/tour is there (test packages): the phone shows itself around, for a test
 * nobody watches. One step a line, SECONDS after SpringBoard's start and what to do: unlock, open BUNDLE, home, cc, uncc,
 * bright 0..100, url PAGE (prefs:root=Bluetooth), power, louder, quieter, buzz, sound N, stacks (the programs that listen say their threads), noalert (the alert in front is put away, as its own time limit would).
 *
 * In SpringBoard, always: a main thread that stands still for 20 s is said, with its callers, and one that has not moved for
 * 120 s ends SpringBoard, which launchd starts again (twice a start of the phone at most): seen on 29 December 2026, a
 * start whose screen stayed as it was, with nothing running. /private/var/herolte/no-restart: only say it. With the first
 * such report all threads of SpringBoard are said, and those of chronod (the widgets' server, where SpringBoard's start waited).
 *
 * In SpringBoard, always too: the Power key turns the display off and on (display27.c).
 *
 * In audiomxd: whether the sound plug-in was taken, and if not, why.
 *
 * In any other program, only when /private/var/herolte/sample says 1 (test packages): its busy threads, 6 and 12 s after
 * its start, and all of them at 20 s. In cameracaptured, backboardd and iconservicesagent instead, at the tour's step "stacks": a profile.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <notify.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define NOWHERE CFSTR("/private/var/tmp/herolte-no-path")

typedef void (*uncaught_fn)(id);
extern uncaught_fn objc_setUncaughtExceptionHandler(uncaught_fn fn);
extern const char *getprogname(void);
extern void display27_start(void);      /* display27.c */
void say(const char *format, ...) __attribute__((visibility("hidden")));       /* (display27.c logs with it too) */

void
say(const char *format, ...)
{
	char line[400];
	va_list ap;
	int n = snprintf(line, sizeof(line), "HEROGUARD %s[%d]: ", getprogname(), getpid());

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

/* image+offset, nearest name, for each caller: offsets do not move with the slide */
static void
say_callers(void *const *at, int count)
{
	for (int i = 0; i < count; i++) {
		Dl_info info;

		if (dladdr(at[i], &info) == 0 || info.dli_fname == NULL) {
			say("  %p", at[i]);
			continue;
		}
		const char *slash = strrchr(info.dli_fname, '/');
		say("  %s+0x%lx (%s)", slash ? slash + 1 : info.dli_fname, (unsigned long)((const char *)at[i] -
		    (const char *)info.dli_fbase), info.dli_sname ? info.dli_sname : "?");
	}
}

static id (*o_url_path)(id, SEL, id);
static id (*o_url_path_dir)(id, SEL, id, BOOL);

static void
nil_path(const char *what)
{
	static unsigned said;
	void *at[24];

	if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) >= 8) {
		return;
	}
	say("%s with no path: answered with one that is not there; the callers:", what);
	int n = backtrace(at, 24);
	say_callers(at + (n > 2 ? 2 : 0), n > 2 ? n - 2 : n);
}

static id
w_url_path(id self, SEL sel, id path)
{
	if (path == nil) {
		nil_path("+[NSURL fileURLWithPath:]");
		path = (id)NOWHERE;
	}
	return o_url_path(self, sel, path);
}

static id
w_url_path_dir(id self, SEL sel, id path, BOOL directory)
{
	if (path == nil) {
		nil_path("+[NSURL fileURLWithPath:isDirectory:]");
		path = (id)NOWHERE;
	}
	return o_url_path_dir(self, sel, path, directory);
}

static uncaught_fn o_uncaught;

static void
text_of(id object, const char *selector, char *out, size_t cap)
{
	SEL sel = sel_registerName(selector);

	snprintf(out, cap, "?");
	if (object != nil && class_respondsToSelector(object_getClass(object), sel)) {
		id text = ((id (*)(id, SEL))objc_msgSend)(object, sel);
		if (text != nil && CFGetTypeID((CFTypeRef)text) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)text, out, (CFIndex)cap, kCFStringEncodingUTF8);
		}
	}
}

static void
uncaught(id exception)
{
	char name[80], reason[240];

	text_of(exception, "name", name, sizeof(name));
	text_of(exception, "reason", reason, sizeof(reason));
	say("uncaught %s: %s", name, reason);
	SEL sel = sel_registerName("callStackReturnAddresses"), value = sel_registerName("unsignedLongLongValue");
	if (exception != nil && class_respondsToSelector(object_getClass(exception), sel)) {
		CFArrayRef list = (CFArrayRef)((id (*)(id, SEL))objc_msgSend)(exception, sel);
		void *at[24];
		int n = 0;
		for (CFIndex i = 0; list != NULL && i < CFArrayGetCount(list) && n < 24; i++) {
			at[n++] = (void *)(uintptr_t)((unsigned long long (*)(id, SEL))objc_msgSend)((id)CFArrayGetValueAtIndex(list, i), value);
		}
		say_callers(at, n);
	}
	if (o_uncaught != NULL) {
		o_uncaught(exception);
	}
}

static void *
replace(Class c, const char *selector, IMP with)
{
	Method m = class_getClassMethod(c, sel_registerName(selector));

	return m != NULL ? (void *)method_setImplementation(m, with) : NULL;
}

/* ---- SpringBoard's main thread ---- */

#define STILL_SAID      20              /* seconds */
#define STILL_ENDED     120
#define RESTARTS        2
#define RESTARTS_FILE   "/private/var/herolte/state/springboard-restarts"

static mach_port_t main_thread;
static uint64_t main_beat;              /* CLOCK_UPTIME_RAW, in seconds: the main queue's last turn */

static uint64_t
uptime(void)
{
	return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000000ull;
}

static void
beat(void *context)
{
	(void)context;
	__atomic_store_n(&main_beat, uptime(), __ATOMIC_RELAXED);
}

/* A thread's callers. Nothing is called while it is held: it may have a lock that we would wait for. */
static int
thread_callers(thread_act_t thread, void **at, int room)
{
	arm_thread_state64_t state;
	mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
	const uintptr_t address = 0xfffffffffull;       /* without a signature */
	int n = 0;

	if (thread_suspend(thread) != KERN_SUCCESS) {
		return 0;
	}
	if (thread_get_state(thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) == KERN_SUCCESS) {
		uintptr_t fp = (uintptr_t)arm_thread_state64_get_fp(state) & address;

		at[n++] = (void *)((uintptr_t)arm_thread_state64_get_pc(state) & address);
		at[n++] = (void *)((uintptr_t)arm_thread_state64_get_lr(state) & address);
		while (n < room && fp != 0 && (fp & 7) == 0) {
			uintptr_t frame[2];
			vm_size_t got = 0;

			if (vm_read_overwrite(mach_task_self(), fp, sizeof(frame), (vm_address_t)frame, &got) != KERN_SUCCESS ||
			    got != sizeof(frame) || (frame[1] & address) == 0) {
				break;
			}
			at[n++] = (void *)(frame[1] & address);
			if ((frame[0] & address) <= fp) {
				break;
			}
			fp = frame[0] & address;
		}
	}
	thread_resume(thread);
	return n;
}

#define STACKS_WANTED   "org.herolte.guard.stacks"

/* Every thread but this one: those that use at least `least' thousandths of a core, and their callers. */
static void
say_threads(const char *why, int least)
{
	thread_act_array_t list = NULL;
	mach_msg_type_number_t count = 0;
	const mach_port_t self = mach_thread_self();

	if (task_threads(mach_task_self(), &list, &count) == KERN_SUCCESS) {
		say("%s: %u threads", why, count);
		for (mach_msg_type_number_t i = 0; i < count; i++) {
			thread_basic_info_data_t info = { 0 };
			mach_msg_type_number_t size = THREAD_BASIC_INFO_COUNT;
			void *at[20];

			if (list[i] != self && i < 48 &&
			    thread_info(list[i], THREAD_BASIC_INFO, (thread_info_t)&info, &size) == KERN_SUCCESS && info.cpu_usage >= least) {
				const int n = thread_callers(list[i], at, 20);
				say(" thread %u, %d thousandths of a core:", i, info.cpu_usage);
				say_callers(at, n);
			}
			mach_port_deallocate(mach_task_self(), list[i]);
		}
		vm_deallocate(mach_task_self(), (vm_address_t)list, count * sizeof(*list));
	}
	mach_port_deallocate(mach_task_self(), self);
}

/*
 * Where a program's processor time goes: its running threads looked at every 7 ms for 3.5 s, each with its callers. A line for
 * each look into state/prof-PROGRAM.txt (the innermost first), to be put together elsewhere; the most seen ones are said.
 */
#define LOOKS           500
#define LOOK_DEEP       24
#define PROFILES        6               /* of one program */

struct seen {
	const void *image, *start;
	const char *file, *name;
	unsigned self, all, look;
};

static void *
profile(void *context)
{
	static struct seen seen[600];
	static unsigned profiles;
	const mach_port_t self = mach_thread_self();
	char path[96];
	unsigned n = 0, stacks = 0, looks;

	(void)context;
	if (++profiles > PROFILES) {
		return NULL;
	}
	memset(seen, 0, sizeof(seen));
	snprintf(path, sizeof(path), "/private/var/herolte/state/prof-%.32s.txt", getprogname());
	FILE *f = fopen(path, "a");
	const uint64_t from = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	for (looks = 0; looks < LOOKS && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - from < 6000000000ull; looks++) {
		thread_act_array_t list = NULL;
		mach_msg_type_number_t count = 0;

		if (task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS) {
			break;
		}
		for (mach_msg_type_number_t i = 0; i < count; i++) {
			thread_basic_info_data_t info = { 0 };
			mach_msg_type_number_t size = THREAD_BASIC_INFO_COUNT;
			void *at[LOOK_DEEP];

			if (list[i] != self && thread_info(list[i], THREAD_BASIC_INFO, (thread_info_t)&info, &size) == KERN_SUCCESS &&
			    info.run_state == TH_STATE_RUNNING) {
				const int deep = thread_callers(list[i], at, LOOK_DEEP);

				stacks++;
				if (f != NULL) {
					fprintf(f, "%u %u", looks, i);
				}
				for (int k = 0; k < deep; k++) {
					Dl_info d = { 0 };
					unsigned j;

					if (dladdr(at[k], &d) == 0 || d.dli_fname == NULL) {
						continue;
					}
					const char *file = strrchr(d.dli_fname, '/') != NULL ? strrchr(d.dli_fname, '/') + 1 : d.dli_fname;
					const void *start = d.dli_saddr != NULL ? d.dli_saddr : d.dli_fbase;
					if (f != NULL) {
						fprintf(f, " %s+0x%lx", file, (unsigned long)((uintptr_t)at[k] - (uintptr_t)d.dli_fbase));
					}
					for (j = 0; j < n && seen[j].start != start; j++) {
					}
					if (j == n) {
						if (n == sizeof(seen) / sizeof(seen[0])) {
							continue;
						}
						seen[n++] = (struct seen){ .image = d.dli_fbase, .start = start, .file = file, .name = d.dli_sname };
					}
					seen[j].self += k == 0;
					if (seen[j].look != stacks) {   /* once a stack */
						seen[j].look = stacks;
						seen[j].all++;
					}
				}
				if (f != NULL) {
					fputc('\n', f);
				}
			}
			mach_port_deallocate(mach_task_self(), list[i]);
		}
		vm_deallocate(mach_task_self(), (vm_address_t)list, count * sizeof(*list));
		usleep(7000);
	}
	const uint64_t took = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - from) / 1000000;
	if (f != NULL) {
		fprintf(f, "== %u looks, %llu ms, %u running threads seen\n", looks, took, stacks);
		fclose(f);
	}
	say("profile: %u looks in %llu ms, %u running threads seen (%s)", looks, took, stacks, f != NULL ? path : "no file");
	for (int by = 0; by < 2; by++) {
		for (int line = 0; line < 22; line++) {
			unsigned best = 0, most = 0;

			for (unsigned j = 0; j < n; j++) {
				const unsigned v = by == 0 ? seen[j].self : seen[j].all;
				if (v > most) {
					most = v;
					best = j;
				}
			}
			if (most < 3) {
				break;
			}
			say(" %s %u: %s+0x%lx (%.60s)", by == 0 ? "at" : "in", most, seen[best].file,
			    (unsigned long)((uintptr_t)seen[best].start - (uintptr_t)seen[best].image), seen[best].name != NULL ? seen[best].name : "?");
			*(by == 0 ? &seen[best].self : &seen[best].all) = 0;
		}
	}
	mach_port_deallocate(mach_task_self(), self);
	return NULL;
}

static void
stacks_when_asked(int least)
{
	static int token;

	notify_register_dispatch(STACKS_WANTED, &token, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(int t) {
		(void)t;
		static bool busy;

		if (least < 0) {
			if (!__atomic_exchange_n(&busy, true, __ATOMIC_ACQUIRE)) {
				(void)profile(NULL);
				__atomic_store_n(&busy, false, __ATOMIC_RELEASE);
			}
		} else {
			say_threads("asked by SpringBoard's guard", least);
		}
	});
}

static void *
sample(void *context)
{
	(void)context;
	sleep(6);
	say_threads("6 s after the start", 50);
	sleep(6);
	say_threads("12 s after the start", 50);
	sleep(8);
	say_threads("20 s after the start", 0);
	return NULL;
}

/* How often it was ended since the phone started; one more is written down. */
static int
restarts_so_far(void)
{
	struct timeval boot = { 0 };
	size_t size = sizeof(boot);
	int name[2] = { CTL_KERN, KERN_BOOTTIME };
	long long when = 0;
	int n = 0;

	(void)sysctl(name, 2, &boot, &size, NULL, 0);
	FILE *f = fopen(RESTARTS_FILE, "r");
	if (f != NULL) {
		/* (the clock may be set after the start: the same start within two minutes) */
		if (fscanf(f, "%lld %d", &when, &n) != 2 || llabs(when - (long long)boot.tv_sec) > 120) {
			n = 0;
		}
		fclose(f);
	}
	f = fopen(RESTARTS_FILE, "w");
	if (f == NULL) {
		return RESTARTS;                        /* not to be counted: not ended either */
	}
	fprintf(f, "%lld %d\n", (long long)boot.tv_sec, n + 1);
	fclose(f);
	return n;
}

static void *
watch(void *context)
{
	void *first[2] = { NULL, NULL };
	unsigned said = 0;
	bool moved = false;

	(void)context;
	for (;;) {
		dispatch_async_f(dispatch_get_main_queue(), NULL, beat);
		sleep(5);
		const uint64_t still = uptime() - __atomic_load_n(&main_beat, __ATOMIC_RELAXED);
		if (still < STILL_SAID) {
			if (said) {
				say("the main thread runs again");
			}
			said = 0;
			moved = false;
			continue;
		}
		void *at[32];
		const int n = thread_callers(main_thread, at, 32);
		if (n < 2) {
			continue;
		}
		if (said == 0) {
			first[0] = at[0];
			first[1] = at[1];
		} else if (first[0] != at[0] || first[1] != at[1]) {
			moved = true;                   /* busy, not stuck */
		}
		if (said == 0 || said == 8) {
			say("the main thread stands still for %llu s, at:", still);
			say_callers(at, n);
			if (said == 0) {
				say_threads("the others", 0);
				notify_post(STACKS_WANTED);
			}
		}
		said++;
		if (still >= STILL_ENDED && !moved && access("/private/var/herolte/no-restart", F_OK) != 0) {
			const int before = restarts_so_far();
			if (before < RESTARTS) {
				say("SpringBoard is started again (%d before)", before);
				_exit(1);
			}
			say("still stuck after %d restarts: left as it is", before);
			return NULL;
		}
	}
	return NULL;
}

/* ---- the tour ---- */

#define TOUR "/private/var/herolte/tour"

struct step { double at; char what[16], arg[80]; };

static id
shared(const char *class_name, const char *selector)
{
	Class c = objc_getClass(class_name);
	SEL sel = sel_registerName(selector);

	return c != Nil && class_getClassMethod(c, sel) != NULL ? ((id (*)(Class, SEL))objc_msgSend)(c, sel) : nil;
}

static bool
answers(id object, const char *selector)
{
	return object != nil && class_respondsToSelector(object_getClass(object), sel_registerName(selector));
}

static void *
symbol(const char *library, const char *name)
{
	void *l = dlopen(library, RTLD_NOW);

	return l != NULL ? dlsym(l, name) : NULL;
}

static void
tour_step(void *context)
{
	struct step *s = context;
	const char *how = "no such step";

	if (!strcmp(s->what, "unlock")) {
		id m = shared("SBLockScreenManager", "sharedInstance");
		how = "no way in";
		if (answers(m, "unlockUIFromSource:withOptions:")) {
			((void (*)(id, SEL, int, id))objc_msgSend)(m, sel_registerName("unlockUIFromSource:withOptions:"), 2, nil);
			how = "asked";
		}
	} else if (!strcmp(s->what, "open")) {
		id w = shared("LSApplicationWorkspace", "defaultWorkspace");
		how = "no workspace";
		if (answers(w, "openApplicationWithBundleID:")) {
			CFStringRef name = CFStringCreateWithCString(NULL, s->arg, kCFStringEncodingUTF8);
			how = ((BOOL (*)(id, SEL, id))objc_msgSend)(w, sel_registerName("openApplicationWithBundleID:"), (id)name) ? "yes" : "NO";
			CFRelease(name);
		}
	} else if (!strcmp(s->what, "home")) {
		id a = shared("UIApplication", "sharedApplication");
		how = "no home button";
		if (answers(a, "_simulateHomeButtonPressWithCompletion:")) {
			((void (*)(id, SEL, void (^)(void)))objc_msgSend)(a, sel_registerName("_simulateHomeButtonPressWithCompletion:"), ^{ });
			how = "asked";
		}
	} else if (!strcmp(s->what, "cc") || !strcmp(s->what, "uncc")) {
		/* iOS 27 has one for each display: the application's scene manager's active scene's */
		id c = shared("UIApplication", "sharedApplication");
		c = answers(c, "windowSceneManager") ? ((id (*)(id, SEL))objc_msgSend)(c, sel_registerName("windowSceneManager")) : nil;
		const char *scenes[] = {"embeddedDisplayWindowScene", "activeDisplayWindowScene"};
		for (int i = 0; i < 2; i++) {
			if (answers(c, scenes[i])) {
				c = ((id (*)(id, SEL))objc_msgSend)(c, sel_registerName(scenes[i]));
				break;
			}
		}
		c = answers(c, "controlCenterController") ? ((id (*)(id, SEL))objc_msgSend)(c, sel_registerName("controlCenterController")) : nil;
		const char *sel = s->what[0] == 'c' ? "presentAnimated:" : "dismissAnimated:";
		how = "no controller";
		if (answers(c, sel)) {
			((void (*)(id, SEL, BOOL))objc_msgSend)(c, sel_registerName(sel), YES);
			how = "asked";
		}
	} else if (!strcmp(s->what, "stacks")) {
		how = notify_post(STACKS_WANTED) == NOTIFY_STATUS_OK ? "asked" : "not posted";
	} else if (!strcmp(s->what, "noalert")) {
		id c = shared("SBAlertItemsController", "sharedInstance");
		id item = answers(c, "visibleAlertItem") ? ((id (*)(id, SEL))objc_msgSend)(c, sel_registerName("visibleAlertItem")) : nil;
		how = c == nil ? "no controller" : !answers(c, "visibleAlertItem") ? "no such question" : "none there";
		if (item != nil) {
			how = "not to be put away";
			if (answers(c, "deactivateAlertItem:")) {
				((void (*)(id, SEL, id))objc_msgSend)(c, sel_registerName("deactivateAlertItem:"), item);
				how = "asked";
			}
		}
	} else if (!strcmp(s->what, "url")) {
		/* a page of Settings, prefs:root=Bluetooth */
		id w = shared("LSApplicationWorkspace", "defaultWorkspace");
		CFStringRef text = CFStringCreateWithCString(NULL, s->arg, kCFStringEncodingUTF8);
		CFURLRef url = text != NULL ? CFURLCreateWithString(NULL, text, NULL) : NULL;
		how = "no openSensitiveURL";
		if (url != NULL && answers(w, "openSensitiveURL:withOptions:")) {
			how = ((BOOL (*)(id, SEL, id, id))objc_msgSend)(w, sel_registerName("openSensitiveURL:withOptions:"), (id)url, nil) ? "yes" : "NO";
		}
		if (url != NULL) {
			CFRelease(url);
		}
		if (text != NULL) {
			CFRelease(text);
		}
	} else if (!strcmp(s->what, "power")) {
		id a = shared("UIApplication", "sharedApplication");
		how = "no Power button";
		if (answers(a, "_simulateLockButtonPress")) {
			((void (*)(id, SEL))objc_msgSend)(a, sel_registerName("_simulateLockButtonPress"));
			how = "asked";
		}
	} else if (!strcmp(s->what, "louder") || !strcmp(s->what, "quieter")) {
		const char *sel = s->what[0] == 'l' ? "increaseVolume" : "decreaseVolume";
		id v = shared("SBVolumeControl", "sharedInstance");
		if (!answers(v, sel)) {
			v = shared("UIApplication", "sharedApplication");
			v = answers(v, "volumeControl") ? ((id (*)(id, SEL))objc_msgSend)(v, sel_registerName("volumeControl")) : nil;
		}
		how = "no volume control";
		if (answers(v, sel)) {
			((void (*)(id, SEL))objc_msgSend)(v, sel_registerName(sel));
			/* the key is let go again, or iOS takes it for held down and keeps its bar on the screen */
			if (answers(v, "cancelVolumeEvent")) {
				((void (*)(id, SEL))objc_msgSend)(v, sel_registerName("cancelVolumeEvent"));
			}
			how = "asked";
		}
	} else if (!strcmp(s->what, "recents") || !strcmp(s->what, "back")) {
		/* the kernel's capacitive keys, pressed without a finger (xnu/ios27/s7-keys.patch; only in a test with herotwrp) */
		int key = s->what[0] == 'r' ? 1 : 2;
		how = sysctlbyname("kern.hero_tkey", NULL, NULL, &key, sizeof(key)) == 0 ? "asked" : strerror(errno);
	} else if (!strcmp(s->what, "torch")) {
		/* as Control Center does it, percent: through AVFlashlight, which torch27.c answers for */
		static id light;
		(void)dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_NOW);
		Class c = objc_getClass("AVFlashlight");
		if (light == nil && c != Nil) {
			light = ((id (*)(id, SEL))objc_msgSend)(((id (*)(Class, SEL))objc_msgSend)(c, sel_registerName("alloc")), sel_registerName("init"));
		}
		how = "no AVFlashlight";
		if (answers(light, "setFlashlightLevel:withError:")) {
			how = ((BOOL (*)(id, SEL, float, id *))objc_msgSend)(light, sel_registerName("setFlashlightLevel:withError:"),
			    (float)atof(s->arg) / 100.0f, NULL) ? "yes" : "NO";
		}
	} else if (!strcmp(s->what, "bright")) {
		void (*set)(float, int) = (void (*)(float, int))symbol("/System/Library/PrivateFrameworks/BackBoardServices.framework/BackBoardServices",
		    "BKSDisplayBrightnessSet");
		how = "no BKSDisplayBrightnessSet";
		if (set != NULL) {
			set((float)atof(s->arg) / 100.0f, 1);
			how = "asked";
		}
	} else if (!strcmp(s->what, "buzz") || !strcmp(s->what, "sound")) {
		void (*play)(uint32_t) = (void (*)(uint32_t))symbol("/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox",
		    "AudioServicesPlaySystemSound");
		how = "no AudioToolbox";
		if (play != NULL) {
			play(s->what[0] == 'b' ? 4095 : (uint32_t)atoi(s->arg));
			how = "asked";
		}
	}
	say("tour: %.0f s: %s %s: %s", s->at, s->what, s->arg, how);
	free(s);
}

static void *
tour(void *context)
{
	FILE *f = context;
	struct timespec t0, now;
	char line[160];

	clock_gettime(CLOCK_MONOTONIC, &t0);
	while (fgets(line, sizeof(line), f) != NULL) {
		struct step *s = calloc(1, sizeof(*s));
		if (s == NULL) {
			break;
		}
		if (sscanf(line, "%lf %15s %79s", &s->at, s->what, s->arg) < 2) {
			free(s);
			continue;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
		const double left = s->at - ((double)(now.tv_sec - t0.tv_sec) + (double)(now.tv_nsec - t0.tv_nsec) / 1e9);
		if (left > 0 && left < 3600) {
			usleep((useconds_t)(left * 1e6));
		}
		dispatch_async_f(dispatch_get_main_queue(), s, tour_step);
	}
	fclose(f);
	return NULL;
}

/* ---- the time a widget has ---- */

/*
 * chronod ends a widget's program that has not answered in 10, 20 or 30 s. With a dozen of them after a start, on this phone's
 * processors, none has: each was ended and started again, over and over, at a whole core's cost (S7's logs of 29 December
 * 2026: Weather's eight times in five minutes). WidgetKit's function that says the time answers 3 minutes more. Only if its code is the one
 * of iOS 27.2.1 (24B156); this program's own copy of the page is written, nobody else's.
 *
 * The questions that count nothing (which widgets are there, their relevance, ...) have their times in a table, 30 s most of
 * them: they get the 3 minutes too, or a program was ended while it still answered the first of these (seen after that).
 */
#define WIDGET_TIME_AT  0x1a82d4u
#define WIDGET_TIME_AT2 0x1a87b8u       /* the same once more, inside DefaultWatchdogTimeoutProvider: the one chronod's sessions ask */

static void
widgets_have_time(void)
{
	static const uint32_t was[] = { 0xf9400288, 0x39402289, 0x7100053f, 0x5400012d, 0x7100093f, 0x54000240, 0x71000d3f, 0x54000281,
		0x9e620100, 0x1e649001, 0x1e610800, 0xd65f03c0, 0x9e620100, 0x1e629001, 0x1e612801, 0x1e649002, 0x1e626821, 0x1e622800,
		0x1e669002, 0x1e626800, 0x7100013f, 0x1e600c20, 0xd65f03c0, 0x9e620100, 0x1e67d001, 0x1e610800, 0xd65f03c0,
		0x90000429, 0x913a0129, 0xfc687920, 0xd65f03c0 };
	static const uint32_t now[] = {
		0xf9400288,     /* ldr x8, [x20]          how many are asked for */
		0x39402289,     /* ldrb w9, [x20, #8]     of what */
		0x71000d3f,     /* cmp w9, #3 */
		0x54000108,     /* b.hi 1f                the ones that count nothing */
		0x9e620100,     /* scvtf d0, x8 */
		0x1e67d001,     /* fmov d1, #30.0 */
		0x1e610800,     /* fmul d0, d0, d1 */
		0x52801689,     /* mov w9, #180 */
		0x1e620121,     /* scvtf d1, w9 */
		0x1e612800,     /* fadd d0, d0, d1 */
		0xd65f03c0,     /* ret */
		0x90000429,     /* 1: adrp x9, its table  (the function's own three, from its end) */
		0x913a0129,     /*    add x9, x9, #0xe80 */
		0xfc687920,     /*    ldr d0, [x9, x8, lsl #3] */
		0x52801689,     /*    mov w9, #180 */
		0x1e620121,     /*    scvtf d1, w9 */
		0x1e612800,     /*    fadd d0, d0, d1 */
		0xd65f03c0,     /*    ret */
	};
	/* the second: its argument in x0, its answer an optional Double in x0 and w1 */
	static const uint32_t was2[] = { 0xf9400008, 0x39402009, 0x7100053f, 0x5400012d, 0x7100093f, 0x54000240, 0x71000d3f, 0x54000281,
		0x9e620100, 0x1e649001, 0x1e610800, 0x14000013, 0x9e620100, 0x1e629001, 0x1e612801, 0x1e649002, 0x1e626821, 0x1e622800,
		0x1e669002, 0x1e626800, 0x7100013f, 0x1e600c20, 0x14000008, 0x9e620100, 0x1e67d001, 0x1e610800, 0x14000004,
		0x90000429, 0x913a0129, 0xfc687920, 0x9e660000, 0x52800001, 0xd65f03c0 };
	static const uint32_t now2[] = {
		0xf9400008,     /* ldr x8, [x0] */
		0x39402009,     /* ldrb w9, [x0, #8] */
		0x71000d3f,     /* cmp w9, #3 */
		0x540000a8,     /* b.hi 1f */
		0x9e620100,     /* scvtf d0, x8 */
		0x1e67d001,     /* fmov d1, #30.0 */
		0x1e610800,     /* fmul d0, d0, d1 */
		0x14000004,     /* b 2f */
		0x90000429,     /* 1: adrp x9, the table */
		0x913a0129,     /*    add x9, x9, #0xe80 */
		0xfc687920,     /*    ldr d0, [x9, x8, lsl #3] */
		0x52801689,     /* 2: mov w9, #180 */
		0x1e620121,     /*    scvtf d1, w9 */
		0x1e612800,     /*    fadd d0, d0, d1 */
		0x9e660000,     /*    fmov x0, d0 */
		0x52800001,     /*    mov w1, #0 */
		0xd65f03c0,     /*    ret */
	};
	const char *how = "no WidgetKit";

	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *name = _dyld_get_image_name(i);

		if (name == NULL || strcmp(name, "/System/Library/Frameworks/WidgetKit.framework/WidgetKit") != 0) {
			continue;
		}
		uint32_t *at = (uint32_t *)((uintptr_t)_dyld_get_image_header(i) + WIDGET_TIME_AT);
		uint32_t *at2 = (uint32_t *)((uintptr_t)_dyld_get_image_header(i) + WIDGET_TIME_AT2);
		const vm_address_t page = (vm_address_t)at & ~(vm_address_t)(vm_page_size - 1);

		if (page != (((vm_address_t)at2 + sizeof(was2)) & ~(vm_address_t)(vm_page_size - 1)) || memcmp(at, was, sizeof(was)) != 0 ||
		    memcmp(at2, was2, sizeof(was2)) != 0) {
			how = "another WidgetKit: left as it is";
		} else if (vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
			how = "its code cannot be written";
		} else {
			memcpy(at, now, sizeof(now));
			memcpy(at2, now2, sizeof(now2));
			sys_icache_invalidate(at, sizeof(now));
			sys_icache_invalidate(at2, sizeof(now2));
			how = vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) == KERN_SUCCESS ?
			    "3 minutes more" : "written, but not to be run";
		}
		break;
	}
	say("widgets' time: %s", how);
}

/* ---- the sound plug-in ---- */

/*
 * Sound and vibration both go through one plug-in of the audio server, HakiosAudio.driver. The server passes over a plug-in
 * it does not like without a word: here is said, 25 s after its start, whether it is loaded, and if not, what the system's own
 * bundle functions have against it.
 */
#define SOUND_DRIVER    "/System/Library/Audio/Plug-Ins/HAL/HakiosAudio.driver"

static void *
sound_watch(void *arg)
{
	(void)arg;
	sleep(25);
	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *name = _dyld_get_image_name(i);

		if (name != NULL && strstr(name, "HakiosAudio") != NULL) {
			say("sound: the plug-in is loaded (%s)", name);
			return NULL;
		}
	}
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)SOUND_DRIVER, strlen(SOUND_DRIVER), true);
	CFBundleRef bundle = url != NULL ? CFBundleCreate(NULL, url) : NULL;
	CFErrorRef error = NULL;
	char why[256] = "no reason given";

	if (bundle == NULL) {
		say("sound: the plug-in is NOT loaded: no bundle at " SOUND_DRIVER);
	} else if (!CFBundlePreflightExecutable(bundle, &error)) {
		CFStringRef text = error != NULL ? CFErrorCopyDescription(error) : NULL;

		if (text != NULL) {
			(void)CFStringGetCString(text, why, sizeof(why), kCFStringEncodingUTF8);
			CFRelease(text);
		}
		say("sound: the plug-in is NOT loaded: refused before loading: %s", why);
	} else {
		say("sound: the plug-in is NOT loaded, though nothing is wrong with it: the server did not look");
	}
	if (error != NULL) {
		CFRelease(error);
	}
	if (bundle != NULL) {
		CFRelease(bundle);
	}
	if (url != NULL) {
		CFRelease(url);
	}
	return NULL;
}

__attribute__((constructor)) static void
guard_init(void)
{
	if (!strcmp(getprogname(), "SpringBoard")) {
		FILE *f = fopen(TOUR, "r");
		pthread_t thread;

		o_uncaught = objc_setUncaughtExceptionHandler(uncaught);
		main_thread = mach_thread_self();       /* (dyld runs this on the main thread) */
		main_beat = uptime();
		display27_start();                      /* the Power key and the display */
		if (pthread_create(&thread, NULL, watch, NULL) == 0) {
			pthread_detach(thread);
		}
		if (f != NULL && pthread_create(&thread, NULL, tour, f) == 0) {
			pthread_detach(thread);
			say("the tour begins");
		}
		return;
	}
	if (!strcmp(getprogname(), "audiomxd")) {
		pthread_t thread;

		if (pthread_create(&thread, NULL, sound_watch, NULL) == 0) {
			pthread_detach(thread);
		}
		return;
	}
	if (!strcmp(getprogname(), "chronod")) {
		stacks_when_asked(0);
		widgets_have_time();
	}
	int wanted = open("/private/var/herolte/sample", O_RDONLY | O_CLOEXEC);
	char yes = '0';
	if (wanted >= 0) {
		(void)read(wanted, &yes, 1);
		close(wanted);
	}
	if (!strcmp(getprogname(), "cameracaptured") || !strcmp(getprogname(), "backboardd") || !strcmp(getprogname(), "iconservicesagent")) {
		if (yes == '1') {
			stacks_when_asked(-1);          /* the tour's step "stacks" */
		}
		return;
	}
	if (yes == '1') {
		pthread_t thread;

		if (pthread_create(&thread, NULL, sample, NULL) == 0) {
			pthread_detach(thread);
		}
	}
	Class url = objc_getClass("NSURL");

	o_uncaught = objc_setUncaughtExceptionHandler(uncaught);
	if (url != Nil) {
		o_url_path = (id (*)(id, SEL, id))replace(url, "fileURLWithPath:", (IMP)w_url_path);
		o_url_path_dir = (id (*)(id, SEL, id, BOOL))replace(url, "fileURLWithPath:isDirectory:", (IMP)w_url_path_dir);
	}
	say("watching (%s)", o_url_path != NULL ? "empty paths answered" : "NSURL not there yet: exceptions only");
}
