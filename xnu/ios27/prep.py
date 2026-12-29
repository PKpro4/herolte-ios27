#!/usr/bin/env python3
"""prep.py SCION S8PLUS S7PATCH...: make Scion's checkout (7b94c047) build the Galaxy S7's (HEROLTE) iOS 27 kernel.

Order, as Cypsix/s8plus-ios' README gives it: Scion's xnu commit, Scion's shared drivers (profiles/ios-27.copy), the S8+'s
versions of those drivers over them, the S8+'s kernel patch; then ours. The build copies the shared drivers after the stage
scripts have run, so a file that a patch makes itself is taken out of the copy list: the patch's version is the one built.
"""
import pathlib, re, shutil, sys
scion, s8, *ours = (pathlib.Path(a).resolve() for a in sys.argv[1:])
patches = [s8 / 'ios27/kernel/s8plus-ios27.patch', *ours]
touched = set()
for p in patches:
    touched |= set(re.findall(r'^\+\+\+ b/(.+?)\s*$', p.read_text(errors='surrogateescape'), re.M))
made = {}                               # the files a patch makes from nothing, with their text
for p in patches:
    for part in re.split(r'(?m)^diff --git ', p.read_text(errors='surrogateescape'))[1:]:
        m = re.search(r'(?m)^--- /dev/null\n\+\+\+ b/(.+?)\s*\n', part)
        if m:
            body = part[m.end():].split('\n')
            keep = [l[1:] for l in body if l.startswith('+')]
            made[m.group(1)] = '\n'.join(keep) + ('' if '\\ No newline at end of file' in body else '\n')
lst = scion / 'profiles/ios-27.copy'
over = s8 / 'ios27/kernel/drivers'
# Several of the S8+'s drivers are single files, as Scion had them before splitting each into these pieces. Beside the
# single file the pieces define the same functions twice, or do not compile against its older headers: they are left out.
split = re.compile(r'bsd/dev/hakios\.(dwc3_\w+|usb_\w+|exynos_camera_\w+|ssp_\w+|sensor_feed|shannon_\w+|cell_\w+|'
    r'brcmfmac_intx|bcm4361|lx_log)\.c')
pieces = []
out, seen, replaced, dropped = [], set(), 0, []
for line in lst.read_text().splitlines():
    if not line.strip() or line.startswith('#'):
        out.append(line); continue
    src, dst, *attr = line.split(None, 2)          # attr: the file's line for conf/files (tools/fork-conf-files.py)
    seen.add(dst)
    if attr and 'scion_generic_arm64' in attr[0] and split.fullmatch(dst):
        pieces.append(dst); continue
    if dst in made:                             # the copy is the patch's own text
        (scion / src).write_text(made[dst], errors='surrogateescape')
        listed = any(re.search(r'(?m)^\+' + re.escape(dst) + r'\s', p.read_text(errors='surrogateescape')) for p in patches)
        out.append(f'{src} {dst}' if listed else line)      # a patch's conf/files line and an attribute here would be two
        dropped.append(dst); continue
    if dst in touched:
        if attr:                                # still to be compiled: the patch's own copy goes through the list
            sys.exit(f'prep: {dst} is made by a patch and has a build line: handle it')
        dropped.append(dst); continue
    if (over / dst).is_file():
        shutil.copyfile(over / dst, scion / src); replaced += 1
    out.append(line)
extra = [f for f in over.rglob('*') if f.is_file() and str(f.relative_to(over)) not in seen]
for f in extra:                         # drivers only the S8+ has
    dst = str(f.relative_to(over))
    if dst in touched: continue
    (scion / 's8plus').mkdir(exist_ok=True)
    shutil.copyfile(f, scion / 's8plus' / f.name); out.append(f's8plus/{f.name} {dst}')
assert len(pieces) == 45, pieces

# The S7's BCM4359 refuses more of Apple's 0xFCE2 family than the S9's chip, with the status alone. The reply handler most of
# the family shares in bluetoothd (24B156, 0x1002a9348) drops a reply without return parameters before it tells whoever waits
# ("Invalid data size 0"), and 15 s later bluetoothd restarts itself (VSCommandStall, SET_EXT_SCAN_LIMITS). So the refusal goes
# up with the sub-command and seven zero bytes behind its status. bt_fce2=0: the status says done instead of refused.
host = scion / 'drivers/bluetooth/bcm/hakios.bt_host.h'
t = host.read_text()
old = """		if (n < 0) {
			return false;
		}
		bt_host_took("""
assert t.count(old) == 1, 'hakios.bt_host.h has changed'
t = t.replace(old, """		if (n < 0 && s->as == BT_VSC_APPLE_FAMILY && s->n >= 1) {
			uint32_t refused = 1;
#ifdef KERNEL
			PE_parse_boot_argn("bt_fce2", &refused, sizeof(refused));
#endif
			memset(ret, 0, 8);
			ret[0] = s->p[0];
			bt_host_note(h, BT_DID_REFUSED, s->as, s->p[0], status, 0, refused ? "with its sub-command" : "but told it is done");
			*len = bt_host_complete(out, h->credits, s->as, refused ? status : BT_ST_OK, ret, 8);
			return true;
		}
		if (n < 0) {
			return false;
		}
		bt_host_took(""")
# iOS 27 takes the donor's Bluetooth 5 controller for granted: it scans with 0x2041 and 0x2042 and connects with 0x2043, asks its
# copy of the Supported Commands first, and gives up on its own when they are not there ("Could not start a LE scan STATUS 628").
# The BCM4359 is a 4.2 controller, with the legacy commands alone. So they are said to be there, sent as the legacy ones, and
# the legacy reports come up as the extended reports of legacy advertising, which bluetoothd's mask asks for (Core
# Specification, Vol 4 Part E, 7.7.65.2, 7.7.65.13, 7.8.12, 7.8.66).
def once(a, b):
    global t
    assert t.count(a) == 1, 'hakios.bt_host.h has changed: ' + a[:60]
    t = t.replace(a, b)
once("""/* a whole command of the client's: what goes to the controller""", """/* LE commands of the legacy group and none of the extended one, as its Supported Commands say */
static inline bool
bt_host_legacy_only(const struct bt_host *h)
{
	return (h->commands[26] & 0x0C) == 0x0C && (h->commands[37] & 0x60) == 0;
}

/* LE Extended Create Connection (0x2043) as LE Create Connection (0x200D): its LE 1M entry, the first; 0: it has none */
static inline uint8_t
bt_host_connect(const uint8_t *p, uint8_t n, uint8_t *out)
{
	unsigned phys = 0;

	for (unsigned bit = 0; bit < 8; bit++) {
		phys += (p[n >= 10 ? 9 : 0] >> bit) & 1u;
	}
	if (n < 26 || n != 10 + 16 * phys || (p[9] & 0x01) == 0) {
		return 0;
	}
	memcpy(out, p + 10, 4);                 /* scan interval and window */
	out[4] = p[0];                          /* the filter policy */
	memcpy(out + 5, p + 2, 7);              /* the peer's address type and address */
	out[12] = p[1];                         /* the own address type */
	memcpy(out + 13, p + 14, 12);           /* the connection's intervals, latency, timeout, event lengths */
	return 25;
}

/* LE Advertising Report as LE Extended Advertising Report; its length, 0: not of that shape */
static inline size_t
bt_host_report(const uint8_t *e, size_t len, uint8_t *out)
{
	static const uint8_t types[] = { 0x13, 0x15, 0x12, 0x10, 0x1B };        /* ADV_IND, _DIRECT_, _SCAN_, _NONCONN_, SCAN_RSP */
	size_t at = 5, to = 5;

	if (len < 5 || e[2] != len - 3 || e[4] == 0) {
		return 0;
	}
	for (unsigned i = 0; i < e[4]; i++) {
		const uint8_t *r = e + at;
		uint8_t data = 0;

		if (at + 10 > len || (data = r[8]) > 31 || at + 10 + data > len || r[0] >= sizeof(types) || to + 24 + data > 3 + 255) {
			return 0;
		}
		memset(out + to, 0, 24);
		out[to] = types[r[0]];
		memcpy(out + to + 2, r + 1, 7);         /* the address type and the address */
		out[to + 9] = 0x01;                     /* on LE 1M */
		out[to + 11] = 0xFF;                    /* no set */
		out[to + 12] = 0x7F;                    /* no transmit power */
		out[to + 13] = r[9 + data];             /* the signal's strength */
		out[to + 23] = data;
		memcpy(out + to + 24, r + 9, data);
		to += 24u + data;
		at += 10u + data;
	}
	out[0] = 0x04;
	out[1] = 0x3E;
	out[2] = (uint8_t)(to - 3);
	out[3] = 0x0D;
	out[4] = e[4];
	return to;
}

/* a whole command of the client's: what goes to the controller""")
once("""	uint8_t n = c[3], q[BT_SCAN_CMD_MAX], qn = 0;
""", """	uint8_t n = c[3], q[25], qn = 0;
""")
once("""	if ((op == BT_OP_APPLE_SCAN_PARAMS || op == BT_OP_APPLE_SCAN_ENABLE) && bt_scan_read(op, p, n, &scan)) {
""", """	if (op == BT_HCI_LE_EVENT_MASK && n == 8 && bt_host_legacy_only(h) && (p[1] & 0x10) != 0) {
		memcpy(q, p, 8);
		q[0] |= 0x02;                   /* the reports this controller has, for the ones that are asked for */
		p = q;
	}
	if (op == 0x2043 && bt_host_legacy_only(h) && (qn = bt_host_connect(p, n, q)) != 0) {
		bt_host_note(h, BT_DID_TRANSLATED, op, -1, BT_ST_OK, 0x200D, "a connection, for a controller without the extended commands");
		to = 0x200D;
		p = q;
		n = qn;
	}
	if ((op == BT_OP_APPLE_SCAN_PARAMS || op == BT_OP_APPLE_SCAN_ENABLE ||
	    ((op == BT_OP_EXT_SCAN_PARAMS || op == BT_OP_EXT_SCAN_ENABLE) && bt_host_legacy_only(h))) && bt_scan_read(op, p, n, &scan)) {
""")
once("""		uint16_t as = bt_scan_write(&scan, bt_host_family(h), q, &qn);
""", """		uint16_t as = bt_scan_write(&scan, bt_host_legacy_only(h) ? BT_FAMILY_LEGACY : bt_host_family(h), q, &qn);
""")
once("""			bt_host_note(h, BT_DID_TRANSLATED, op, -1, BT_ST_OK, as, "Apple's form of an LE scan command");
""", """			bt_host_note(h, BT_DID_TRANSLATED, op, -1, BT_ST_OK, as,
			    bt_scan_is(op) && op >> 10 == 8 ? "for a controller without it" : "Apple's form of an LE scan command");
""")
once("""	if (!complete && !status_event) {
		return len;
	}
""", """	if (!complete && !status_event) {
		size_t n = 0;

		if (e[1] == 0x3E && len >= 5 && e[3] == 0x02 && h->le_ext_reports && bt_host_legacy_only(h)) {
			n = bt_host_report(e, len, out);
			if (n == 0) {
				memcpy(out, e, len);
			}
		}
		return n != 0 ? n : len;
	}
""")
once("""				bt_host_learn(h, op, e + 7, 64);
""", """				bt_host_learn(h, op, e + 7, 64);
				if (bt_host_legacy_only(h)) {
					out[7 + 37] |= 0xE0;    /* 0x2041, 0x2042, 0x2043: translated here */
				}
""")
host.write_text(t)
# the camera's preview: every picture is turned and scaled by the CPU
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from m2m_fast import fast
core = scion / 'drivers/media/m2m/hakios.m2m_core.h'
core.write_text(fast(core.read_text()))
# the S7's front sensor has a dark level for each colour: its back end changes a line before the core packs it
for name, was, now in (
    ('hakios.camera_core.h', '	void (*focus)(const struct hakios_camera_command *c);', '	void (*line)(uint8_t *line, uint32_t w, uint32_t row);   /* a line before it is packed; NULL: as it is */\n'
     '	void (*focus)(const struct hakios_camera_command *c);'),
    ('hakios.camera_node.c', 'static uint8_t line_in[CAM_LINE_PIXELS * 2],', 'static uint8_t line_in[CAM_LINE_PIXELS * 2] __attribute__((aligned(8))),'),
    ('hakios.camera_node.c', '		t1 = mach_absolute_time();\n		cam_raw10_line(', '		if (backend->line != NULL) {\n			backend->line(line_in, w, row);\n		}\n'
     '		t1 = mach_absolute_time();\n		cam_raw10_line(')):
    f = scion / 'drivers/camera/core' / name
    t = f.read_text(); assert t.count(was) == 1, name + ' has changed'
    f.write_text(t.replace(was, now))
lst.write_text('\n'.join(out) + '\n')
stage = scion / 'xnu/stage/90_s7.sh'
stage.write_text('#!/bin/bash\nset -euo pipefail\n' + ''.join(
    f'git apply --ignore-whitespace --whitespace=nowarn "{p}"\n' for p in patches))
conf = scion / 'profiles/ios-27.conf'
t = conf.read_text()
t, a = re.subn(r'(?m)^(\tfork_stage\s+.*)$', r'\1 xnu/stage/90_s7.sh', t)
t, b = re.subn(r'(?m)^(\tmachine\s+)STARLTE$', r'\1HEROLTE', t)
assert (a, b) == (1, 1), (a, b)
conf.write_text(t)
print(f'prep: {replaced} drivers from the S8+, {len(extra)} only its own, {len(dropped)} as the patches have them: {" ".join(dropped)}')