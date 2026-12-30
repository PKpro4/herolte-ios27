#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""sbca-metal.py SBCA.c OUT.c : Scion's CoreAnimation hook for the Galaxy S7's drop zone. The renderer is chosen by a file:
/private/var/herolte/state/metal there: CoreAnimation's own, over Metal; not there: OpenGL ES over libsbgl, as before.
Each start of backboardd over Metal leaves a byte in state/starts, removed once it has run for 90 s: with six, state/metal goes and
the interface is OpenGL's again without anyone's help. That may have been a phone starting over and over for a reason of its own (a
boot argument did it once), so it is only put aside (state/metal-aside): when OpenGL's start has lasted 90 s, the next one is over
Metal again. After three times aside with no good start over Metal between them it stays OpenGL's.
(state/ is made by autorun, writable by every program.)"""
import sys
t = open(sys.argv[1]).read()


def r(a, b):
    global t
    assert t.count(a) == 1, (t.count(a), a)
    t = t.replace(a, b)


r('#define SBGL "/usr/local/starbite/lib/libsbgl.dylib"', '#define SBGL "/private/var/herolte/lib/libsbgl.dylib"')
r('#include <unistd.h>\n', '#include <unistd.h>\n#include <pthread.h>\n')
# Core Animation reads its own switches (CA_...) once, before the driver is loaded and has read mtl2-env: they are set here, first of all.
# CA_DISABLE_GENERIC_SHADERS=1 without a line that says otherwise: until the function made for an effect is there, Core Animation draws with
# one that can do everything. On this GPU that one is slow, and what it read of the target came back empty: black boxes round labels and
# icons and black corners whenever something new appeared. The functions made for each effect are in the shader pack.
r('''__attribute__((constructor))
''', '''__attribute__((constructor(101))) static void
hero_switches(void)
{
	char line[256];
	FILE *f = fopen("/private/var/herolte/mtl2-env", "r");

	setenv("CA_DISABLE_GENERIC_SHADERS", "1", 0);
	while (f && fgets(line, sizeof(line), f)) {
		char *value = strchr(line, '=');

		line[strcspn(line, "\\r\\n")] = 0;
		if (strncmp(line, "CA_", 3) == 0 && value) {
			*value = 0;
			setenv(line, value + 1, 1);
		}
	}
	if (f) {
		fclose(f);
	}
}

__attribute__((constructor))
''')
r('''static int
gl_wanted(void)
{
	return !scion_boot_arg_is("sbgl", "0");
}
''', '''#define HERO_METAL "/private/var/herolte/state/metal"
#define HERO_STARTS "/private/var/herolte/state/starts"
#define HERO_ASIDE "/private/var/herolte/state/metal-aside"
#define HERO_AGAIN "/private/var/herolte/state/metal-again"
#define HERO_ASIDES "/private/var/herolte/state/asides"

/* One more byte in PATH: how many there are now (0: not to be written). */
static long
hero_count(const char *path)
{
	struct stat st = { 0 };
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd < 0) {
		return 0;
	}
	(void)write(fd, "s", 1);
	(void)fstat(fd, &st);
	close(fd);
	return (long)st.st_size;
}

static void *
hero_gl_lived(void *unused)
{
	(void)unused;
	sleep(90);
	if (rename(HERO_ASIDE, HERO_AGAIN) == 0) {
		say("sbca: 90 s over OpenGL ES: the next start is over Metal again\\n");
	}
	return NULL;
}

static void *
hero_lived(void *unused)
{
	(void)unused;
	sleep(90);
	unlink(HERO_STARTS);
	unlink(HERO_ASIDES);
	say("sbca: 90 s over Metal: this start counts as good\\n");
	return NULL;
}

static int
gl_wanted(void)
{
	pthread_t thread;
	/* (before anything asks for a device: the driver looks for the same file) */
	if (access(HERO_METAL, F_OK) != 0 && rename(HERO_AGAIN, HERO_METAL) != 0) {
		if (access(HERO_ASIDE, F_OK) == 0 && pthread_create(&thread, NULL, hero_gl_lived, NULL) == 0) {
			pthread_detach(thread);
		}
		return !scion_boot_arg_is("sbgl", "0");
	}
	if (hero_count(HERO_STARTS) >= 6) {
		const long asides = hero_count(HERO_ASIDES);
		if (asides > 0 && asides <= 3) {
			(void)rename(HERO_METAL, HERO_ASIDE);
		} else {
			unlink(HERO_METAL);
			unlink(HERO_ASIDES);
		}
		unlink(HERO_STARTS);
		say("sbca: five starts over Metal did not last: OpenGL ES (%s)\\n", asides > 0 && asides <= 3 ? "for now" : "for good");
		return 1;
	}
	if (pthread_create(&thread, NULL, hero_lived, NULL) == 0) {
		pthread_detach(thread);
	}
	return 0;
}
''')
# The switch does not count for a display that is marked to be drawn with the all-purpose function, and is read before mtl2-env can say anything: the one
# place that looks at both (CA::OGL::MetalContext::draw) takes the way of the function made for the effect, always. 24B156's address; the
# instruction is compared before it is replaced.
r('''		say("sbca: sbgl=0: CoreAnimation keeps its own renderer (Metal or CPU)\\n");
''', '''		say("sbca: sbgl=0: CoreAnimation keeps its own renderer (Metal or CPU)\\n");
		const char *off = getenv("CA_DISABLE_GENERIC_SHADERS");
		if (off && strcmp(off, "0") != 0) {
			patch_instruction("MetalContext::draw -> no all-purpose shader", 0x184377704UL, 0x379000b9u, 0x14000005u);
		}
''')
open(sys.argv[2], 'w').write(t)
