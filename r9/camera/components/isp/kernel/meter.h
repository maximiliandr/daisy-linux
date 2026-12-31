/* SPDX-License-Identifier: GPL-2.0-only */
/* Pure integer policy for 4:3 NV12 camera frames. Shared by the matched r8
 * worker and a standalone replay test. No camera I/O or dynamic allocation. */
#ifndef DAISY_METER_H
#define DAISY_METER_H
#define DAISY_METER_BYTES 32
#define M_EXPOSURE 1
#define M_WHITE 2
#define M_DIM 4
#define M_FROZEN 8
#define M_BARS 16
#define M_LIMIT 32
#define M_NOCOLOR 64
#define M_RESET 128

struct photo_state {
	unsigned int exp, gain, red, blue;
};
/* Wire format is little endian, for this ARM64 board only. Entries describe
 * the completed frame and the controls requested AFTER it, not metadata
 * promised by the sensor for this exact frame. */
struct photo_report {
	unsigned short frame, y, p10, p90, whites, blacks, neutral, u, v;
	unsigned short exp, gain, red, blue, flags, edges, samples;
};
static int m_clip(int x, int lo, int hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}
static int m_abs(int x)
{
	return x < 0 ? -x : x;
}

static struct photo_state initial_light(int frontcam, int pattern)
{
	if (pattern)
		return (struct photo_state){1800,128,128,128};
	if (secondary)
		return (struct photo_state){320,32,207,224};
	if (frontcam)
		return (struct photo_state){1800,512,207,224};
	return (struct photo_state){SENSOR_LIMIT,400,242,278};
}

/* 768 locations, weighted a little towards the central half. Average 2x2
 * samples to reduce single pixel noise. Chroma from unsaturated near-neutrals
 * only. Keep all aggregate calculations within signed 32-bit. */
static void light_stats(const unsigned char *pix, const unsigned char *chroma,
			struct photo_report *r)
{
	unsigned short hist[64] = {0};
	int x,y,sum=0,n=0,high=0,dark=0,ns=0,su=0,sv=0,edge=0,used=0;

	for (y = 10; y < 480; y += 20)
		for (x = 10; x < 640; x += 20) {
			int w = 1 + (x >= 160 && x < 480 && y >= 120 && y < 360);
			/* Fixed number of samples at the same normalized positions.
			 * Keep chroma even and compute all strides from the selected mode. */
			unsigned int xx = x * (OW / 640u), yy = y * (OW / 640u);
			/* Decouple repeated patterns (e.g. 6-pixel stripes) from
			 * the 60-pixel sampling pitch of the largest preview. */
			if (OW > 640u)
				xx += 2 * ((x/20 + y/20) % 3);
			const unsigned char *p = pix + OW*yy + xx;
			const unsigned char *uv = chroma + OW*(yy/2) + xx;
			int l = (p[0] + p[1] + p[OW] + p[OW+1] + 2) / 4;
			int u = uv[0]-128, v = uv[1]-128;

			sum += l*w;
			n += w;
			hist[l>>2] += w;
			high += (l >= 228)*w;
			dark += (l <= 21)*w;
			edge += (m_abs(p[0]-p[3])+m_abs(p[0]-p[3*OW]))*w;
			if (l > 46 && l < 210 && m_abs(u) <= 27 &&
			    m_abs(v) <= 27 && m_abs(u)+m_abs(v) <= 35) {
				su += uv[0]*w;
				sv += uv[1]*w;
				ns += w;
			}
		}
	for (x = 0; x < 64; x++) {
		if (10*used < n)
			r->p10 = 4*x + 2;
		if (10*used < 9*n)
			r->p90 = 4*x + 2;
		used += hist[x];
	}
	r->samples = n;
	r->y = (sum+n/2)/n;
	r->whites = (high*1000+n/2)/n;
	r->blacks = (dark*1000+n/2)/n;
	r->neutral = ns;
	r->u = ns ? (su+ns/2)/ns : 128;
	r->v = ns ? (sv+ns/2)/ns : 128;
	r->edges = (edge*10+n)/(2*n);
}

/* Aim near 104 on limited-range Y. Modulate the response at the highlights.
 * Prefer approx. 10 ms multiples for 50 Hz lighting when the scene permits.
 * Fixed frame duration. No digital gain, no long-exposure mode. */
static void expose(int frontcam, struct photo_state *s, struct photo_report *r)
{
	int y=r->y, level, target, ratio, lines, gain, period1, period2, period3;
	int max_gain = secondary ? 128 : frontcam ? 1024 : (fast ? 480 : 448);
	int min_lines = secondary ? 48 : 16;
	int max_level;
	int unity = secondary ? 32 : 128;

	/* 60 fps factory mode: 196 MHz / 2096 pixels, 935 lines ~10 ms.
	 * A 20-ms exposure no longer fits, use gain for the remaining range. */
	period1 = secondary ? 323 : frontcam ? 600 : (fast ? 935 : 802);
	period2 = secondary ? 646 : frontcam ? 1200 : (fast ? 935 : 1603);
	period3 = secondary ? 960 : frontcam ? 1800 : SENSOR_LIMIT;
	max_level = period3 * (secondary ? 4 : fast ? 16 : 8);
	level = frontcam ? (s->exp*s->gain + unity/2)/unity :
		(s->exp*512 + (512-s->gain)/2)/(512-s->gain);
	if (r->whites > 190)
		ratio=62;
	else if (r->whites > 75 && y >= 80)
		ratio=103;
	else if (y >= 97 && y <= 112)
		return;
	else {
		ratio=m_clip(88*128/m_clip(y-16,8,239),40,320);
		if (r->whites>35 && ratio>128)
			ratio=128;
	}
	target=m_clip((level*ratio+64)/128,min_lines,max_level);
	if (target==max_level || target==min_lines)
		r->flags |= M_LIMIT;
	lines = target>=period3 ? period3 : (target>=period2 ? period2 :
		(target>=period1 ? period1 : target));
	gain = frontcam ? (unity*target+lines/2)/lines :
		512-(512*lines+target/2)/target;
	gain = m_clip(gain,frontcam ? unity : 0,max_gain);
	if (lines!=(int)s->exp || gain!=(int)s->gain) {
		s->exp=lines;
		s->gain=gain;
		r->flags |= M_EXPOSURE;
	}
}

/* Correct a residual cast conservatively, keeping some of the illuminant.
 * Reject dim, clipped and strongly colored views. A deliberately limited
 * correction to calibrated start gains, not full scene classification. */
static void neutralize(int frontcam, struct photo_state *s, struct photo_report *r)
{
	struct photo_state init=initial_light(frontcam,0);
	int u=(int)r->u-128, v=(int)r->v-128;
	int red,blue,dr,db;
	if (r->neutral*6 < r->samples || r->y<45 || r->y>197 ||
	    r->whites>90 || m_abs(u)+m_abs(v)>31) {
		r->flags |= M_NOCOLOR;
		return;
	}
	if (m_abs(u)<=3 && m_abs(v)<=3)
		return;
	dr=m_clip(-(3*v+u)/2,-12,12);
	db=m_clip(-(3*u+v)/2,-12,12);
	red=m_clip((int)s->red+dr,init.red*79/100,init.red*122/100);
	blue=m_clip((int)s->blue+db,init.blue*79/100,init.blue*122/100);
	if (red!=(int)s->red || blue!=(int)s->blue) {
		s->red=red;
		s->blue=blue;
		r->flags |= M_WHITE;
	}
}

static struct photo_report meter_next(struct photo_state *s, int frontcam,
				     int pattern, int freeze, unsigned int number,
				     const unsigned char *pixels, const unsigned char *chroma)
{
	struct photo_report r={0};

	r.frame=number;
	light_stats(pixels,chroma,&r);
	if (r.p90<34 || r.blacks>920)
		r.flags |= M_DIM;
	if (pattern) {
		/* Bounded sanity test on the synthetic OV bars only. */
		r.flags |= M_BARS;
		if (number==30 || number==60 || number==90) {
			s->red = number==30 ? 99 : 128;
			s->blue = number==60 ? 99 : 128;
			r.flags |= M_WHITE;
		}
	} else if (freeze) {
		r.flags |= M_FROZEN;
		/* Keep sensor exposure and gain fixed during AF. Allow colour to settle. */
		if (!frontcam && number>=3 && number%4==3)
			neutralize(frontcam,s,&r);
	} else if (number>=3 && number%4==3) {
		expose(frontcam,s,&r);
		if (!(r.flags&M_EXPOSURE) || (r.y>=65 && r.y<=150))
			neutralize(frontcam,s,&r);
	}
	r.red=s->red;
	r.blue=s->blue;
	r.exp=s->exp;
	r.gain=s->gain;
	return r;
}
#endif
