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
 * bright 0..100, buzz, sound N.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define NOWHERE CFSTR("/private/var/tmp/herolte-no-path")

typedef void (*uncaught_fn)(id);
extern uncaught_fn objc_setUncaughtExceptionHandler(uncaught_fn fn);
extern const char *getprogname(void);

static void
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

__attribute__((constructor)) static void
guard_init(void)
{
	if (!strcmp(getprogname(), "SpringBoard")) {
		FILE *f = fopen(TOUR, "r");
		pthread_t thread;

		o_uncaught = objc_setUncaughtExceptionHandler(uncaught);
		if (f != NULL && pthread_create(&thread, NULL, tour, f) == 0) {
			pthread_detach(thread);
			say("the tour begins");
		}
		return;
	}
	Class url = objc_getClass("NSURL");

	o_uncaught = objc_setUncaughtExceptionHandler(uncaught);
	if (url != Nil) {
		o_url_path = (id (*)(id, SEL, id))replace(url, "fileURLWithPath:", (IMP)w_url_path);
		o_url_path_dir = (id (*)(id, SEL, id, BOOL))replace(url, "fileURLWithPath:isDirectory:", (IMP)w_url_path_dir);
	}
	say("watching (%s)", o_url_path != NULL ? "empty paths answered" : "NSURL not there yet: exceptions only");
}
