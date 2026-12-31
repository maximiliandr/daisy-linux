/* SPDX-License-Identifier: GPL-2.0-only */
/* Additional gate for metered runs. Dark noise can make BF "peak" and pass
 * a recheck while no real detail exists. Look at the same region in luma.
 * The fixed stage 11-13 comparison mode deliberately retains its old timing. */
#define AF_VISIBLE  0x0100
#define AF_SCANNING     0x0200
#define AF_LOCKED   0x0400
#define AF_ABORTED  0x0800
#define AF_START    0x1000
#define AF_DECIDED  0x2000
#define AF_LOST     0x4000
#define AF_WARM 20u

/* 6 x 4 blocks of 4 x 4 samples each, only in this live session. */
#define AF_CELLS 24
struct focus_gate {
	unsigned int next, attempts, moves, good, bad, dim, faded, locks, dropped;
	unsigned int keep, y0, failures;
	unsigned int dark_frames, retry_at, similar, saved_exp, saved_gain;
	u16 cells[AF_CELLS], saved[AF_CELLS];
	bool dark, can_retry;
	bool scanning, locked;
};
static struct focus_gate gate_af = { .next = AF_WARM, .keep = 393 };

/* Sample 24x16 cells in the central mark used by the old r8 check.
 * Integer variance and short-baseline gradient, with black/white gates. */
static unsigned int af_visibility(const unsigned char *p)
{
	int sum=0, sq=0, diff=0, blacks=0, whites=0;
	int xx, yy, n=0;
	struct focus_gate *g=&gate_af;

	memset(g->cells, 0, sizeof(g->cells));

	for (yy=180; yy<304; yy+=8)
		for (xx=228; xx<416; xx+=8) {
			unsigned int offset = OW > 640u ? ((xx/8 + yy/8) % 6) : 0;
			const unsigned char *tile = p + (yy * OW + xx) * (OW / 640u) + offset;
			int y = tile[0];

			g->cells[((yy-180)/32)*6 + (xx-228)/32] += y;
			blacks += y <= 22;
			whites += y >= 229;
			sum += y;
			sq += y*y;
			diff += m_abs(y-tile[3]) + m_abs(y-tile[3*OW]);
			n++;
		}
	g->dark = sum < 33*n;
	if (g->dark || sum > 222*n || 4*blacks > 3*n || 4*whites > 3*n)
		return 0;
	if ((u64)sq*n < (u64)sum*sum + (u64)20*n*n || diff < 2*n)
		return 0;
	return (sum+n/2)/n;
}

/* Revalidate only a previously measured peak at an unmoved lens. A new
 * object, unstable light or unfamiliar texture goes through the full scan.
 * Cell deltas are sums over 16 pixels. These are trial thresholds. */
static bool same_view(const struct focus_gate *g, const struct photo_report *r)
{
	unsigned int i, delta=0;

	if (r->exp != g->saved_exp || r->gain != g->saved_gain ||
	    r8af.lens != g->keep || !r8af.measured)
		return false;
	for (i=0; i<AF_CELLS; i++) {
		unsigned int d = m_abs((int)g->cells[i] - (int)g->saved[i]);

		if (d > 6*16)
			return false;
		delta += d;
	}
	return delta <= 2*16*AF_CELLS;
}

static bool same_peak(unsigned int end)
{
	u64 score = r8_median(end);

	return 100*score >= 92*r8af.measured && 100*score <= 108*r8af.measured;
}

static void next_scan(unsigned int frame)
{
	unsigned int lens=r8af.lens;

	r8af=(struct r8_selection) {
		.positions={393,262,328,459,524}, .used=5, .lens=lens, .best=393,
		.start=frame, .step=AF_NSTEP,
	};
}

static int guarded_search(struct input_path *path, unsigned int y,
			  struct photo_report *r, unsigned int limit)
{
	struct focus_gate *g=&gate_af;
	/* Only the metadata wire field is 16-bit. The scan timer must never
	 * restart on foldover at 65536. */
	unsigned int frame=focus.count;
	unsigned int old=r8af.lens;
	bool stable;
	int rc;

	if (!frame || (u16)frame!=r->frame ||
	    focus.repeats || focus.torn || focus.unfilled)
		return -EPROTO;
	if (y)
		r->flags |= AF_VISIBLE;
	else
		g->dim++;
	/* Gr sharpness and red/blue correction are independent. A white
	 * adjustment every fourth frame must not starve a six-frame gate.
	 * Keep the stricter colour check for recognising a previous scene. */
	stable = y && !(r->flags & M_EXPOSURE);
	g->good = stable ? g->good+1 : 0;
	if (g->locked) {
		bool weaker = frame>2 && 100*r8_median(frame) < 55*r8af.measured;

		g->dark_frames = g->dark ? g->dark_frames+1 : 0;
		g->faded = (!y || weaker) ? g->faded+1 : 0;
		if (g->faded >= 12) {
			g->locked=false;
			r8af.ok=false;
			/* At most one retry per full lock. Never reuse a weak
			 * peak, a clipped scene, or a long-expired reference. */
			if (g->dark_frames==12 && g->can_retry)
				g->retry_at=frame;
			g->can_retry=false;
			g->similar=0;
			r->flags |= AF_LOST;
			g->dropped++;
			g->good=0;
		}
	}
	if (g->retry_at) {
		if (frame-g->retry_at > (fast ? 90u : 45u)) {
			g->retry_at=0;
		} else {
			g->similar = stable && !(r->flags & M_WHITE) && same_view(g,r) ? g->similar+1 : 0;
			if (g->good>=6) {
				g->retry_at=0;
				if (g->similar>=6 && same_peak(frame-3) && same_peak(frame)) {
					/* No new scan or actuator command. Restore only
					 * AF_LOCKED. Preserve the original scan receipt. */
					r8af.ok=true;
					g->locked=true;
					g->good=g->faded=g->dark_frames=0;
				}
			}
		}
	}
	if (!g->scanning && !g->locked && g->good>=6 && frame>=g->next &&
	    frame+8*AF_MAX_STEP<=limit) {
		next_scan(frame);
		g->bad=0;
		g->faded=0;
		g->y0=y;
		g->attempts++;
		g->scanning=true;
		r->flags |= AF_START;
	}
	if (g->scanning) {
		bool scene_bad = !y || 100*m_abs((int)y-(int)g->y0) > (int)(32*g->y0);

		bool abort_scan;

		g->bad = scene_bad ? g->bad+1 : 0;
		abort_scan = g->bad>=3 || (scene_bad && r8af.verify &&
			     frame==r8af.moved+r8af.step);
		if (!abort_scan) {
			rc=r8_update(path,frame,&abort_scan);
			if (rc)
				return rc;
		}
		if (abort_scan) {
			g->scanning=false;
			g->dropped++;
			g->good=0;
			g->next=frame+45;
			r->flags |= AF_ABORTED;
			rc=r8_lens(path,g->keep,frame);
			if (rc)
				return rc;
		} else {
			if (r8af.confirm_frame) {
				g->scanning=false;
				g->locked=r8af.ok;
				g->good=0;
				/* Keep total attempts for telemetry. Aborted scans
				 * do not count as completed failures. */
				g->failures = g->locked ? 0 : g->failures+1;
				g->next=frame+(g->locked ? 60 : (g->failures >= 4 ? 600 : 105));
				r->flags |= AF_DECIDED;
				if (g->locked) {
					g->keep=r8af.lens;
					g->dark_frames=0;
					g->can_retry=true;
					g->saved_exp=r->exp;
					g->saved_gain=r->gain;
					memcpy(g->saved,g->cells,sizeof(g->saved));
					g->locks++;
				} else if (r8af.lens!=g->keep) {
					rc=r8_lens(path,g->keep,frame);
					if (rc)
						return rc;
				}
			}
		}
	}
	if (old!=r8af.lens)
		g->moves++;
	if (g->scanning)
		r->flags |= AF_SCANNING;
	if (g->locked && y)
		r->flags |= AF_LOCKED;
	/* In a metered rear run the fixed weight 960 is redundant. Send the
	 * actual commanded lens position for external audit instead. */
	r->samples=r8af.lens;
	return 0;
}

static void guarded_result(void)
{
	struct focus_gate *g=&gate_af;
	size_t pos=strlen(outcome);

	scnprintf(outcome+pos,sizeof(outcome)-pos,
		  " af_runs=%u af_moves=%u af_locks=%u af_lost=%u af_dim=%u af_pos=%u af_ok=%u af_at=%u",
		  g->attempts,g->moves,g->locks,g->dropped,g->dim,r8af.lens,
		  (g->locked && g->faded==0),r8af.confirm_frame);
	/* User exit in the middle of a focus search is normal. */
}
