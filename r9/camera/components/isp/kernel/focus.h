/* SPDX-License-Identifier: GPL-2.0-only */
/* Daisy/8953 ISP42. One centered Bayer Focus region while PIX streams.
 * No statistics settings, raw samples or addresses accepted from userspace.
 * Registers matched to include41/bf_stats_reg.h and the QDLMIXM BF module.
 * DMA and UB layout matched to Xiaomi msm_isp40.c, not ISP47. */
#define BF_EVENT BIT(18)
#define BF_MEM SZ_64K
#define BF_DMA 0x198
#define BF_WORDS 4
#define BF_BYTES (BF_WORDS * sizeof(u64))
/* The estimator consumes at most the last three samples.
 * Keep enough history to cross a wrap during a focus scan. */
#define BF_LIMIT 64u
#define BF_AT(i) focus.obs[(i) % BF_LIMIT]
static struct {
	u64 obs[BF_LIMIT][BF_WORDS];
	u32 count, repeats, torn, unfilled, changed[2];
	int last;
} focus;

static void bf_set(struct vfe_device *v, struct pixmem *b)
{
	/* The measured area is 960 x 704, (528,402) in 2016 x 1508.
	 * The BF LUT encodes inclusive extents. Its final entry is repeated. */
	const u64 center = (528ULL << 46) | (402ULL << 31) |
			   (959ULL << 15) | 703ULL;
	/* Match the old 600 x 400 center in the r8 preview. */
	const u64 r8 = (708ULL << 46) | (554ULL << 31) |
		       (599ULL << 15) | 399ULL;
	const u64 roi = stage >= 11 ? r8 : center;
	/* Gr only. Generic startup H1 FIR + 2 biquads (Q14), V IIR.
	 * No downscaling or BF gamma, no H2. See set_default_filter_cfg.
	 * Words 41..46 belong to other fields; never write them here. */
	static const u32 coef[50] = {
		[0] = 0x013f3e3f, 0x080a0805, 0x3e3f0105, 0x0000003f,
		[4] = 0x000005e9, 0xf8c5fa17, 0xcbd26d94, 0x0000073b, 0xc67b77a9,
		[20] = 0x000005e9, 0x0000fa17, 0xcbd26d94,
		[23] = 0x0000000d, /* H1 shift -3 */
		[24] = BIT(16), 0x10410400, 0x10410410, 0x10410410, 0x410,
		[34] = BIT(16), 0x10410400, 0x10410410, 0x10410410, 0x410,
		[39] = 16, 16,
		[47] = 0x0000073b, 0x0000f8c5, 0xc67b77a9,
	};
	/* Stage 12. Each axis uses two identical three-tap feed-forward
	 * sections on Gr with Q14 b0=+1/2, b1=0, b2=-1/2 and no feedback.
	 * Combined response [1,0,-2,0,1]/4, zero DC and Nyquist. No H FIR.
	 * Same region, threshold, gain, 32-byte payload and motor policy. */
	static const u32 edges[50] = {
		[4] = 0x00002000, 0xe000e000, 0, 0x00002000, 0,
		[20] = 0x00002000, 0x0000e000, 0,
		[23] = 0,
		[24] = BIT(16), 0x10410400, 0x10410410, 0x10410410, 0x410,
		[34] = BIT(16), 0x10410400, 0x10410410, 0x10410410, 0x410,
		[39] = 16, 16,
		[47] = 0x00002000, 0x0000e000, 0,
	};
	const u32 *table = stage >= 12 ? edges : coef;
	u32 cfg = BIT(16) | BIT(13) | BIT(9);
	int j;

	focus.last = -1;
	vw(v, CLOCK_EN_TG, vr(v, CLOCK_EN_TG) | BIT(10));
	vw(v, BF_DMA, lower_32_bits(b->p[4].dma + LEAD));
	vw(v, BF_DMA+4, lower_32_bits(b->p[5].dma + LEAD));
	vw(v, BF_DMA+8, 0);
	vw(v, BF_DMA+12, (2u << 30) | (2752u << 16) | 127u);
	vw(v, BF_DMA+16, ~0U);
	vw(v, BF_DMA+20, ~0U);
	select_table(v, 0x17);
	for (j = 0; j < 2; j++) {
		vw(v, 0x918, upper_32_bits(roi));
		vw(v, 0x91c, lower_32_bits(roi));
	}
	select_table(v, 0);
	for (j = 0; j < ARRAY_SIZE(coef); j++)
		if (j < 41 || j >= 47)
			vw(v, 0xaf0 + j * 4, table[j]);
	vw(v, 0xae4, stage >= 12 ? cfg : cfg | BIT(8));
}

static void bf_collect(struct vfe_device *v, struct pixmem *b)
{
	u32 bank = (vr(v, 0x268) >> 10) & 1;
	unsigned int n = focus.count;
	u8 *p = b->p[4 + (bank ^ 1)].virt + LEAD;

	if (focus.last == bank)
		focus.repeats++;
	focus.last = bank;
	dma_rmb();
	memcpy(BF_AT(n), p, BF_BYTES);
	if (!memchr_inv(BF_AT(n), CHECK_BYTE, BF_BYTES))
		focus.unfilled++;
	dma_rmb();
	if (bank != ((vr(v, 0x268) >> 10) & 1))
		focus.torn++;
	focus.count++;
}

static bool bf_finish(struct pixmem *b)
{
	u32 guards = 0;
	size_t pos = 0;
	int i;

	dma_rmb();
	for (i = 0; i < 2; i++) {
		u8 *p = b->p[4+i].virt;
		size_t end = BF_MEM;

		while (end > LEAD && p[end-1] == CHECK_BYTE)
			end--;
		focus.changed[i] = end - LEAD;
		/* One 32-byte region. Allow at most one 128-byte bus burst of padding. */
		if (memchr_inv(p, CHECK_BYTE, LEAD) || end > LEAD + 128)
			guards |= BIT(i);
	}
	pos = strlen(outcome);
	scnprintf(outcome+pos, sizeof(outcome)-pos,
		  " bf_n=%u bf_repeat=%u bf_race=%u bf_empty=%u bf_end=%u/%u bf_guard=%u",
		  focus.count, focus.repeats, focus.torn, focus.unfilled,
		  focus.changed[0], focus.changed[1], guards);
	return !guards && !focus.torn && !focus.repeats && !focus.unfilled;
}
