/*
 * t.dylib: iOS 27's flashlight on the Galaxy S7, with no back camera. Inserted into SpringBoard only
 * (sweetinject=...;/private/var/herolte/lib/t.dylib,SpringBoard).
 *
 * Control Center's button and slider go through SpringBoard's SBUIFlashlightController to AVFoundation's AVFlashlight,
 * which normally asks cameracaptured for the back camera's torch. Here AVFlashlight's methods are replaced and write the
 * level (0 to 1000, a 32-bit number) to the kernel's /dev/hakios-torch. MobileGestalt's camera-flash is answered YES so
 * that the control is offered; still-camera and front-facing-camera too when /dev/hakios-camera is there (a MobileGestalt
 * cache from an earlier boot without the camera would otherwise keep the Camera icon hidden).
 *
 * The file is held open only while the light is on. A SpringBoard that dies closes it; the kernel turns the light off on
 * the last close (kernel/torch-close-off.patch: without that patch the light stays on until the kernel's 10 minute limit).
 *
 * Without /dev/hakios-torch nothing is replaced and every answer is MobileGestalt's own.
 * NOT RUN ON A PHONE.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef TORCH_NODE
#define TORCH_NODE      "/dev/hakios-torch"
#endif
#ifndef CAMERA_NODE
#define CAMERA_NODE     "/dev/hakios-camera"
#endif

extern const char *getprogname(void);
extern CFTypeRef MGCopyAnswer(CFStringRef key, CFDictionaryRef options);
extern Boolean MGGetBoolAnswer(CFStringRef key);

static bool in_springboard, have_torch, have_camera;

static void
say(const char *format, ...)
{
	char line[300];
	va_list ap;
	int n = snprintf(line, sizeof(line), "HEROTORCH[%d]: ", getpid());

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

/* ---- the light ---------------------------------------------------------------------------------------------------- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int node = -1;
static float level;             /* as last taken by the kernel, 0 to 1 */
static id owner;                /* the AVFlashlight that lit it (not retained) */

/* true: the kernel took it */
static bool
torch_write(float wanted)
{
	uint32_t thousandths;
	bool ok;
	int error = 0;

	wanted = wanted > 1 ? 1 : wanted > 0 ? wanted : 0;      /* (a NaN is off) */
	thousandths = (uint32_t)(wanted * 1000 + 0.5f);
	if (wanted > 0 && thousandths == 0) {
		thousandths = 1;
	}
	pthread_mutex_lock(&lock);
	if (node < 0) {
		node = open(TORCH_NODE, O_WRONLY | O_CLOEXEC);
	}
	ok = node >= 0 && write(node, &thousandths, sizeof(thousandths)) == (ssize_t)sizeof(thousandths);
	if (ok) {
		level = wanted;
	} else {
		error = errno;
	}
	/* closed whenever the light is meant to be off, and after a failed write: the last close turns it off */
	if (node >= 0 && (!ok || thousandths == 0)) {
		close(node);
		node = -1;
		level = 0;
	}
	pthread_mutex_unlock(&lock);
	say("the flashlight at %u of 1000%s%s", thousandths, ok ? "" : " NOT TAKEN: ", ok ? "" : strerror(error));
	errno = error;
	return ok;
}

/* ---- AVFlashlight's methods --------------------------------------------------------------------------------------- */

static void
changing(id self, bool will)
{
	((void (*)(id, SEL, CFStringRef))objc_msgSend)(self,
	    sel_registerName(will ? "willChangeValueForKey:" : "didChangeValueForKey:"), CFSTR("flashlightLevel"));
}

static BOOL
set_level(id self, float wanted, id *error)
{
	bool ok;

	changing(self, true);
	ok = torch_write(wanted);
	owner = ok && level > 0 ? self : NULL;
	changing(self, false);
	if (!ok && error != NULL) {
		*error = (id)CFAutorelease(CFErrorCreate(NULL, CFSTR("NSPOSIXErrorDomain"), errno, NULL));
	}
	return ok;
}

static BOOL
fl_has(id self, SEL sel)
{
	(void)self, (void)sel;
	return YES;
}

static id
fl_init(id self, SEL sel)
{
	struct objc_super up = { self, objc_getClass("NSObject") };

	/* (AVFlashlight's own -init would connect to cameracaptured, which has no torch to give) */
	return ((id (*)(struct objc_super *, SEL))objc_msgSendSuper)(&up, sel);
}

static void
fl_dealloc(id self, SEL sel)
{
	struct objc_super up = { self, objc_getClass("NSObject") };

	if (owner == self) {
		(void)torch_write(0);
		owner = NULL;
	}
	((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&up, sel);
}

static BOOL
fl_yes(id self, SEL sel)
{
	(void)self, (void)sel;
	return YES;
}

static BOOL
fl_no(id self, SEL sel)
{
	(void)self, (void)sel;
	return NO;
}

static float
fl_level(id self, SEL sel)
{
	(void)self, (void)sel;
	return level;
}

static BOOL
fl_set(id self, SEL sel, float wanted, id *error)
{
	(void)sel;
	return set_level(self, wanted, error);
}

static BOOL
fl_on(id self, SEL sel, id *error)
{
	(void)sel;
	return set_level(self, 1, error);
}

static void
fl_off(id self, SEL sel)
{
	(void)sel;
	(void)set_level(self, 0, NULL);
}

static const struct replacement {
	const char *selector;
	bool meta, needed;
	unsigned arguments;
	IMP imp;
} replacements[] = {
	{ "hasFlashlight", true, true, 2, (IMP)fl_has },
	{ "init", false, true, 2, (IMP)fl_init },
	{ "setFlashlightLevel:withError:", false, true, 4, (IMP)fl_set },
	{ "turnPowerOnWithError:", false, true, 3, (IMP)fl_on },
	{ "turnPowerOff", false, true, 2, (IMP)fl_off },
	{ "flashlightLevel", false, true, 2, (IMP)fl_level },
	{ "dealloc", false, false, 2, (IMP)fl_dealloc },
	{ "isAvailable", false, false, 2, (IMP)fl_yes },
	{ "isOverheated", false, false, 2, (IMP)fl_no },
	{ "isBeamWidthControlSupported", false, false, 2, (IMP)fl_no },
};
#define REPLACEMENTS (sizeof(replacements) / sizeof(replacements[0]))

static void
image_added(const struct mach_header *header, intptr_t slide)
{
	static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;
	static bool done;
	Class cls;

	(void)header, (void)slide;
	pthread_mutex_lock(&once);
	if (done || (cls = objc_getClass("AVFlashlight")) == Nil) {
		pthread_mutex_unlock(&once);
		return;
	}
	done = true;
	Method found[REPLACEMENTS];
	for (size_t i = 0; i < REPLACEMENTS; i++) {
		const struct replacement *r = &replacements[i];
		SEL sel = sel_registerName(r->selector);

		found[i] = r->meta ? class_getClassMethod(cls, sel) : class_getInstanceMethod(cls, sel);
		if (found[i] != NULL && method_getNumberOfArguments(found[i]) != r->arguments) {
			found[i] = NULL;
		}
		if (found[i] == NULL && r->needed) {
			say("AVFlashlight's %s is not as expected: nothing replaced, no flashlight", r->selector);
			pthread_mutex_unlock(&once);
			return;
		}
	}
	for (size_t i = 0; i < REPLACEMENTS; i++) {
		const struct replacement *r = &replacements[i];

		if (found[i] == NULL) {
			continue;
		}
		/* (added to AVFlashlight itself, never to a superclass it inherits the method from) */
		(void)class_replaceMethod(r->meta ? object_getClass((id)cls) : cls, sel_registerName(r->selector), r->imp,
		    method_getTypeEncoding(found[i]));
	}
	say("AVFlashlight replaced: the flashlight is " TORCH_NODE);
	pthread_mutex_unlock(&once);
}

/* ---- MobileGestalt ------------------------------------------------------------------------------------------------ */

static bool
said_yes(CFStringRef key)
{
	if (!in_springboard || key == NULL || CFGetTypeID(key) != CFStringGetTypeID()) {
		return false;
	}
	if (have_torch && CFEqual(key, CFSTR("camera-flash"))) {
		return true;
	}
	return have_camera && (CFEqual(key, CFSTR("still-camera")) || CFEqual(key, CFSTR("front-facing-camera")));
}

static CFTypeRef
my_MGCopyAnswer(CFStringRef key, CFDictionaryRef options)
{
	return said_yes(key) ? CFRetain(kCFBooleanTrue) : MGCopyAnswer(key, options);
}

static Boolean
my_MGGetBoolAnswer(CFStringRef key)
{
	return said_yes(key) ? 1 : MGGetBoolAnswer(key);
}

#ifndef HOST_TEST
__attribute__((used)) static const struct { const void *replacement, *replacee; } interposers[]
    __attribute__((section("__DATA,__interpose"))) = {
	{ (const void *)my_MGCopyAnswer, (const void *)MGCopyAnswer },
	{ (const void *)my_MGGetBoolAnswer, (const void *)MGGetBoolAnswer },
};
#endif

__attribute__((constructor)) static void
torch_library_init(void)
{
	const char *name = getprogname();

	if (name == NULL || strcmp(name, "SpringBoard") != 0) {
		return;
	}
	have_torch = access(TORCH_NODE, F_OK) == 0;
	have_camera = access(CAMERA_NODE, F_OK) == 0;
	in_springboard = true;
	if (!have_torch) {
		return;
	}
	say("in SpringBoard: " TORCH_NODE " is there");
	_dyld_register_func_for_add_image(image_added);
}
