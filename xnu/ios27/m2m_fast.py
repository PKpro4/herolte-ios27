"""m2m_fast.py OLD NEW, or fast(text): scion-kernel's memory-to-memory scaler (drivers/media/m2m/hakios.m2m_core.h) with a quick path."""
import sys
A='''	for (uint32_t tk = k0; tk < k1; tk += M2M_TILE) {
		uint32_t kend = k1 - tk > M2M_TILE ? tk + M2M_TILE : k1;
'''
B='''	if (identity && sr->bits == 8 && (dx == 0 || dy == 0)) {
		m2m_run_plane_even(j, chroma, g, i0, i1, k0, k1, dx, dy);
		return;
	}
'''
F='''/*
 * Bytes in, the same bytes out, and no turn but quarter ones: one of the source's coordinates is the same all along a
 * destination row, the other the same in every row. So both are worked out once a tile and not once a sample (the S7's
 * camera preview, 1504x1128 turned to 750x1002: 30 ms a picture on its fast core before). The same arithmetic, sample for sample.
 */
static inline void
m2m_run_plane_even(const struct m2m_job *j, int chroma, const struct m2m_geom *g, uint32_t i0, uint32_t i1, uint32_t k0,
    uint32_t k1, int64_t dx, int64_t dy)
{
	const struct m2m_plane *sp = &j->src.plane[chroma], *dp = &j->dst.plane[chroma];
	unsigned comps = chroma ? 2 : 1;
	int turned = dx == 0 && dy != 0;        /* a row of the destination is a column of the source */
	size_t along_unit = turned ? sp->bytes_per_row : comps, across_unit = turned ? comps : sp->bytes_per_row;
	int64_t along_lo = turned ? g->lo_y : g->lo_x, along_hi = turned ? g->hi_y : g->hi_x;
	int64_t across_lo = turned ? g->lo_x : g->lo_y, across_hi = turned ? g->hi_x : g->hi_y;
	int64_t step = turned ? dy : dx;
	size_t at_a[M2M_TILE], at_b[M2M_TILE];
	uint32_t part[M2M_TILE];

	for (uint32_t ti = i0; ti < i1; ti += M2M_TILE) {
		uint32_t n = i1 - ti > M2M_TILE ? M2M_TILE : i1 - ti;
		int64_t x, y;

		m2m_index_of(j, g, chroma, ti, k0, &x, &y);
		int64_t p = turned ? y : x;
		for (uint32_t i = 0; i < n; i++, p += step) {
			int64_t a = m2m_floor32(p), b = a + 1;
			a = a < along_lo ? along_lo : a > along_hi ? along_hi : a;
			b = b < along_lo ? along_lo : b > along_hi ? along_hi : b;
			at_a[i] = (size_t)a * along_unit;
			at_b[i] = (size_t)b * along_unit;
			part[i] = (uint32_t)((p >> 24) & 0xff);
		}
		for (uint32_t k = k0; k < k1; k++) {
			m2m_index_of(j, g, chroma, ti, k, &x, &y);
			int64_t q = turned ? x : y, a = m2m_floor32(q), b = a + 1;
			uint32_t f = (uint32_t)((q >> 24) & 0xff), e = 256 - f;
			a = a < across_lo ? across_lo : a > across_hi ? across_hi : a;
			b = b < across_lo ? across_lo : b > across_hi ? across_hi : b;
			const uint8_t *ra = sp->base + (size_t)a * across_unit, *rb = sp->base + (size_t)b * across_unit;
			uint8_t *o = dp->base + (size_t)k * dp->bytes_per_row + (size_t)ti * comps;
			if (comps == 1) {
				for (uint32_t i = 0; i < n; i++) {
					size_t l = at_a[i], m = at_b[i];
					uint32_t s = ra[l] * e + rb[l] * f, t = ra[m] * e + rb[m] * f;
					uint32_t v = (s << 8) + (t - s) * part[i];
					o[i] = (uint8_t)((((v + 128) >> 8) + 128) >> 8);
				}
			} else {
				for (uint32_t i = 0; i < n; i++) {
					size_t l = at_a[i], m = at_b[i];
					uint32_t s = ra[l] * e + rb[l] * f, t = ra[m] * e + rb[m] * f;
					uint32_t v = (s << 8) + (t - s) * part[i];
					o[2 * i] = (uint8_t)((((v + 128) >> 8) + 128) >> 8);
					s = ra[l + 1] * e + rb[l + 1] * f;
					t = ra[m + 1] * e + rb[m + 1] * f;
					v = (s << 8) + (t - s) * part[i];
					o[2 * i + 1] = (uint8_t)((((v + 128) >> 8) + 128) >> 8);
				}
			}
		}
	}
}

'''
H='''/*
 * The common case, one bilinear tap: the same arithmetic'''
def fast(t):
    for a in (A,H): assert t.count(a)==1,('hakios.m2m_core.h has changed',a[:50])
    return t.replace(A,B+A).replace(H,F+H)
if __name__=='__main__': open(sys.argv[2],'w',newline='').write(fast(open(sys.argv[1],newline='').read()))
