/*
 * display27.c, part of g.dylib: the Power key turns the Galaxy S7's display off and on under iOS 27. In SpringBoard only.
 *
 * SpringBoard asks BacklightServices for the display's changes, and that never finishes one on this phone, so a press of the
 * power key was taken for "wake" with the display on, and the panel stayed lit. Here SpringBoard's SBBacklightController
 * answers with the state it asked for last, each request is finished after 0.3 s, and off and on are written to the kernel's
 * kern.sweet_display (0 the panel off, 1 on).
 *
 * The display is on whenever something is not clear: it is written on at SpringBoard's start; it goes off only with the
 * Power button's press hooked; and a press of Power or Home writes it on before SpringBoard looks at the press.
 *
 * The backlight hooks, the trampoline and the check are ported from ios27/userland/sbwall.m of Cypsix/s8plus-ios
 * (MIT, ios27/userland/LICENSE.hakios). The button hooks and the rules above are this file's.
 *
 * MIT License
 *
 * Copyright (c) 2025-2026 the HakiOS authors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
 * files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
 * modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
 * WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#include <dispatch/dispatch.h>
#include <errno.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

/* guard27.c's log */
extern void say(const char *format, ...);

#define CHECK_EVERY     4               /* seconds */
#define HOOK_TRIES      15              /* of CHECK_EVERY: then a method is "not there" */
#define PRESS_GRACE     10              /* seconds after a press in which the check does not turn the display off */

/* all of these are the main thread's */
static int display_now = 1;
static uint64_t pressed_at;             /* CLOCK_UPTIME_RAW, ns */
static bool power_hooked;

static void
display(int on, const char *who)
{
	static int said, failed;

	if (!on && !power_hooked) {
		return;                 /* nothing that surely brings it back */
	}
	if (sysctlbyname("kern.sweet_display", NULL, NULL, &on, sizeof(on)) != 0 && failed++ < 4) {
		say("display: kern.sweet_display not written: %s", strerror(errno));
	}
	if (on != display_now && said++ < 120) {
		say("display %s (%s)", on ? "on" : "off", who);
	}
	display_now = on;
}

/* ---- the backlight controller ---- */

/*
 * SpringBoard's controller goes to a factor, 0 is off. A hook that sees the call and passes it on with every register as it
 * was (the method takes a double): note_will() first, then the method itself.
 */
static IMP was_will __attribute__((used));
static void note_will(void *self, void *cmd, uintptr_t x2, double d0) __attribute__((used));

__attribute__((naked)) static void
tramp_will(void)
{
	__asm__ volatile(
	    "stp x29, x30, [sp, #-16]!\n mov x29, sp\n sub sp, sp, #208\n"
	    "stp x0, x1, [sp]\n stp x2, x3, [sp, #16]\n stp x4, x5, [sp, #32]\n stp x6, x7, [sp, #48]\n str x8, [sp, #64]\n"
	    "stp q0, q1, [sp, #80]\n stp q2, q3, [sp, #112]\n stp q4, q5, [sp, #144]\n stp q6, q7, [sp, #176]\n"
	    "bl _note_will\n"
	    "ldp q0, q1, [sp, #80]\n ldp q2, q3, [sp, #112]\n ldp q4, q5, [sp, #144]\n ldp q6, q7, [sp, #176]\n"
	    "ldp x0, x1, [sp]\n ldp x2, x3, [sp, #16]\n ldp x4, x5, [sp, #32]\n ldp x6, x7, [sp, #48]\n ldr x8, [sp, #64]\n"
	    "mov sp, x29\n ldp x29, x30, [sp], #16\n"
	    "adrp x16, _was_will@PAGE\n ldr x16, [x16, _was_will@PAGEOFF]\n br x16\n");
}

/* ("did" speaks of the change before: it comes with the next request, as BacklightServices never finishes one here) */
static void
note_will(void *self, void *cmd, uintptr_t x2, double d0)
{
	uint64_t bits;

	(void)self;
	(void)cmd;
	(void)x2;
	memcpy(&bits, &d0, sizeof(bits));
	display(bits != 0, "will animate");
}

/* The controller answers with the state it asked for last (1 on, 2 dimmed, 3 always on, 4 off). */
static long wished, wishes;
static long (*was_state)(id, SEL);
static BOOL (*was_ison)(id, SEL), (*was_isdim)(id, SEL);
static void (*was_set)(id, SEL, long, long, BOOL, id);

static long my_state(id self, SEL cmd) { return wished ? wished : was_state(self, cmd); }
static BOOL my_ison(id self, SEL cmd) { return wished ? wished <= 2 : was_ison(self, cmd); }
static BOOL my_isdim(id self, SEL cmd) { return wished ? wished != 1 : was_isdim(self, cmd); }

static void
my_set(id self, SEL cmd, long state, long source, BOOL animated, id completion)
{
	static int said;
	const long mine = ++wishes, before = my_state(self, sel_registerName("backlightState"));

	if (said++ < 80) {
		say("backlight: %ld -> %ld, source %ld%s", before, state, source, animated ? ", animated" : "");
	}
	was_set(self, cmd, state, source, animated, completion);
	if (state < 1 || state > 4 || mine != wishes) {
		return;
	}
	wished = state;
	if (display_now != (state <= 2)) {
		display(state <= 2, "the state");
	}
	/* (self is not retained by the block: the controller is SpringBoard's one, there for good) */
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
		static const long bls[5] = { 0, 2, 3, 1, 0 };
		SEL done = sel_registerName("backlight:didCompleteUpdateToState:forEvent:");
		Ivar v = class_getInstanceVariable(object_getClass(self), "_backlightCompletion");

		if (mine != wishes || v == NULL || *(void **)((char *)self + ivar_getOffset(v)) == NULL ||
		    !class_respondsToSelector(object_getClass(self), done)) {
			return;
		}
		((void (*)(id, SEL, id, long, id))objc_msgSend)(self, done, nil, bls[state], nil);
	});
}

/* ---- the buttons ---- */

/* A press: the display on first, whatever SpringBoard thinks of it; what follows may turn it off again. */
static void
press(const char *who)
{
	pressed_at = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	display(1, who);        /* (written even if it should be on already) */
}

/* (up to two arguments and a result, passed on as they are) */
#define PRESS(n, who) \
	static void *(*was_##n)(id, SEL, void *, void *); \
	static void *my_##n(id self, SEL cmd, void *a, void *b) { press(who); return was_##n(self, cmd, a, b); }
PRESS(pdown, "Power down")
PRESS(psingle, "Power press")
PRESS(paction, "Power action")
PRESS(plong, "Power held")
PRESS(hdown, "Home down")
PRESS(hup, "Home up")
PRESS(haction, "Home action")

/* ---- the clock's icon ---- */

/*
 * Its second hand glides, and for it the whole home screen is drawn 52 times a second, always: half a core and the GPU (S7's logs of 29
 * December 2026). It ticks once a second instead, which is iOS's own way in Low Power Mode.
 */
static BOOL (*was_sweeps)(id, SEL);
static BOOL
my_sweeps(id self, SEL cmd)
{
	(void)self;
	(void)cmd;
	return NO;
}

/* ---- the hooks ---- */

static struct hook {
	const char *cls, *sel;
	IMP mine, *was;
	bool power;             /* a sure way to see the Power button */
	bool done;
} hooks[] = {
#define H(c, s, m, w, p) { c, s, (IMP)(m), (IMP *)&(w), p, false }
	H("SBLockHardwareButton", "buttonDown:", my_pdown, was_pdown, true),
	H("SBLockHardwareButton", "singlePress:", my_psingle, was_psingle, false),
	H("SBLockHardwareButtonActions", "performSinglePressAction", my_paction, was_paction, false),
	H("SBLockHardwareButtonActions", "performLongPressActions", my_plong, was_plong, false),
	H("SBHomeHardwareButton", "initialButtonDown:", my_hdown, was_hdown, false),
	H("SBHomeHardwareButton", "singlePressUp:", my_hup, was_hup, false),
	H("SBHomeHardwareButtonActions", "performSinglePressUpActions", my_haction, was_haction, false),
	H("SBBacklightController", "_notifyObserversWillAnimateToFactor:source:", tramp_will, was_will, false),
	H("SBBacklightController", "backlightState", my_state, was_state, false),
	H("SBBacklightController", "screenIsOn", my_ison, was_ison, false),
	H("SBBacklightController", "screenIsDim", my_isdim, was_isdim, false),
	H("SBBacklightController", "setBacklightState:source:animated:completion:", my_set, was_set, false),
	H("SBHClockApplicationIconImageView", "sweepsSecondHand", my_sweeps, was_sweeps, false),
#undef H
};

/* those whose class is there now; with `last', those still missing are said */
static void
install(bool last)
{
	for (size_t i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++) {
		struct hook *h = &hooks[i];

		if (h->done) {
			continue;
		}
		Class c = objc_getClass(h->cls);
		Method m = c != Nil ? class_getInstanceMethod(c, sel_registerName(h->sel)) : NULL;

		if (m != NULL) {
			*h->was = method_getImplementation(m);  /* before the hook can be called */
			(void)method_setImplementation(m, h->mine);
			h->done = true;
			power_hooked = power_hooked || h->power;
		}
		if (m != NULL || last) {
			say("-[%s %s]: %s", h->cls, h->sel, m != NULL ? "hooked" : "not there");
		}
	}
}

/* now and then: the display must not stay as it is when SpringBoard means it to be otherwise (twice in a row) */
static void
display_check(void)
{
	static int off_by;
	Class c = objc_getClass("SBBacklightController");
	SEL shared = sel_registerName("sharedInstance"), is = sel_registerName("screenIsOn");

	if (c == Nil || class_getClassMethod(c, shared) == NULL) {
		return;
	}
	id b = ((id (*)(Class, SEL))objc_msgSend)(c, shared);
	if (b == nil || !class_respondsToSelector(object_getClass(b), is)) {
		return;
	}
	const int on = ((BOOL (*)(id, SEL))objc_msgSend)(b, is) != 0;

	/* off only on a state SpringBoard has asked for, and not just after a press */
	if (on == display_now || (!on && (wished == 0 ||
	    clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - pressed_at < PRESS_GRACE * NSEC_PER_SEC))) {
		off_by = 0;
	} else if (++off_by >= 2) {
		off_by = 0;
		display(on, "the check");
	}
}

static void
tick(void *context)
{
	static unsigned ticks;

	(void)context;
	if (ticks <= HOOK_TRIES) {
		install(ticks++ == HOOK_TRIES);
	}
	display_check();
}

static void *
ticking(void *context)
{
	(void)context;
	for (;;) {
		sleep(CHECK_EVERY);
		dispatch_async_f(dispatch_get_main_queue(), NULL, tick);
	}
	return NULL;
}

/* from guard27.c's constructor in SpringBoard, on the main thread */
void
display27_start(void)
{
	pthread_t thread;
	int on = 1;

	/* a SpringBoard that ended with the display off: on again */
	(void)sysctlbyname("kern.sweet_display", NULL, NULL, &on, sizeof(on));
	install(false);
	if (pthread_create(&thread, NULL, ticking, NULL) == 0) {
		pthread_detach(thread);
	} else {
		power_hooked = false;   /* no check: the display stays on */
	}
}
