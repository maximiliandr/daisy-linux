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
#define AF_NSTEP (fast ? 14u : 7u)
#define AF_WARM 20u

struct focus_gate {
	unsigned int next, attempts, moves, good, bad, dim, faded, locks, dropped;
	unsigned int keep, y0;
	bool scanning, locked;
};
static struct focus_gate gate_af = { .next = AF_WARM, .keep = 393 };

/* Sample 24x16 cells in the central mark used by the old r8 check.
 * Integer variance and short-baseline gradient, with black/white gates. */
static unsigned int af_visibility(const unsigned char *p)
{
	int sum=0, sq=0, diff=0, blacks=0, whites=0;
	int xx, yy, n=0;

	for (yy=180; yy<304; yy+=8)
		for (xx=228; xx<416; xx+=8) {
			unsigned int offset = OW > 640u ? ((xx/8 + yy/8) % 6) : 0;
			const unsigned char *tile = p + (yy * OW + xx) * (OW / 640u) + offset;
			int y = tile[0];

			blacks += y <= 22;
			whites += y >= 229;
			sum += y;
			sq += y*y;
			diff += m_abs(y-tile[3]) + m_abs(y-tile[3*OW]);
			n++;
		}
	if (sum < 33*n || sum > 222*n || 4*blacks > 3*n || 4*whites > 3*n)
		return 0;
	if ((u64)sq*n < (u64)sum*sum + (u64)20*n*n || diff < 2*n)
		return 0;
	return (sum+n/2)/n;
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
	stable = y && !(r->flags & (M_EXPOSURE | M_WHITE));
	g->good = stable ? g->good+1 : 0;
	if (g->locked) {
		bool weaker = frame>2 && 100*r8_median(frame) < 55*r8af.measured;

		g->faded = (!y || weaker) ? g->faded+1 : 0;
		if (g->faded >= 12) {
			g->locked=false;
			r8af.ok=false;
			r->flags |= AF_LOST;
			g->dropped++;
			g->good=0;
		}
	}
	if (!g->scanning && !g->locked && g->good>=6 && frame>=g->next &&
	    frame+8*AF_NSTEP<=limit) {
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

		g->bad = scene_bad ? g->bad+1 : 0;
		if (g->bad>=3 || (scene_bad && r8af.verify &&
		    frame==r8af.moved+AF_NSTEP)) {
			g->scanning=false;
			g->dropped++;
			g->good=0;
			g->next=frame+45;
			r->flags |= AF_ABORTED;
			rc=r8_lens(path,g->keep,frame);
			if (rc)
				return rc;
		} else {
			rc=r8_update(path,frame);
			if (rc)
				return rc;
			if (r8af.confirm_frame) {
				g->scanning=false;
				g->locked=r8af.ok;
				g->good=0;
				g->next=frame+(g->locked ? 60 : (g->attempts >= 4 ? 600 : 105));
				r->flags |= AF_DECIDED;
				if (g->locked) {
					g->keep=r8af.lens;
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
