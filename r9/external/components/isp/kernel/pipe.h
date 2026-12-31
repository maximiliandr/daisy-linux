/* SPDX-License-Identifier: GPL-2.0-only */
/* MSM8953, VFE40 ABI / ISP42. Only validated 4:3 outputs.
 * Four distinct IOVAs with guard regions. No raw mapping outside the driver. */
#include <linux/dma-mapping.h>
#include <linux/scatterlist.h>
#include <linux/highmem.h>
#include <linux/iommu.h>
#include <linux/sizes.h>
#include <linux/vmalloc.h>
#include "camss-vfe-gen1.h"

#include "tone.h"
#define YLEN (OW * OH)
#define USIZE (YLEN + YLEN/2)
#define STORAGE (SZ_4M)
#define LEAD SZ_4K
#define CHECK_BYTE 0x59
#define FRAME_IRQ (BIT(25) | BIT(8) | BIT(9))
#define BLOCKS (BIT(2) | BIT(4) | BIT(11) | BIT(17) | BIT(23) | BIT(27))
#define BUS_ERR (0x0000fe81U | (stage >= 9 ? BIT(18) : 0U))
struct pxplane {
	u8 *virt;
	dma_addr_t dma;
	struct sg_table *sg;
	bool cpu;
};
struct pixmem {
	struct pxplane p[6];
	struct device *device;
};
#include "focus.h"
/* Cached output for the CPU. The device still sees one contiguous IOVA.
 * Each plane gets its own mapping and guard pages. Never map these pages
 * into userspace. Only read a completed, inactive bank. */
static size_t pixel_alloc(int i)
{
	if (i >= 4)
		return BF_MEM;
	return PAGE_ALIGN((i & 1 ? YLEN/2 : YLEN) + 2 * LEAD);
}
static void pixel_cpu(struct pixmem *b, int i)
{
	struct pxplane *p = b->p + i;

	if (p->sg && !p->cpu) {
		dma_sync_sgtable_for_cpu(b->device, p->sg, DMA_BIDIRECTIONAL);
		invalidate_kernel_vmap_range(p->virt, pixel_alloc(i));
		p->cpu = true;
	}
}
static void pixel_dev(struct pixmem *b, int i)
{
	struct pxplane *p = b->p + i;

	if (p->sg && p->cpu) {
		flush_kernel_vmap_range(p->virt, pixel_alloc(i));
		dma_sync_sgtable_for_device(b->device, p->sg, DMA_BIDIRECTIONAL);
		p->cpu = false;
	}
}


static void free_pix(struct device *d, struct pixmem *b)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(b->p); i++) {
		struct pxplane *p = &b->p[i];
		size_t size = pixel_alloc(i);

		if (p->sg) {
			if (p->virt)
				dma_vunmap_noncontiguous(d, p->virt);
			dma_free_noncontiguous(d, size, p->sg, DMA_BIDIRECTIONAL);
		} else if (p->virt) {
			dma_free_coherent(d, size, p->virt, p->dma);
		}
	}
}

static int prep_pix(struct device *d, struct pixmem *b)
{
	struct iommu_domain *dom = iommu_get_domain_for_dev(d);
	int i;

	b->device = d;
	if (!device_iommu_mapped(d) || !dom || dom->type == IOMMU_DOMAIN_IDENTITY)
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(b->p); i++) {
		struct pxplane *p = &b->p[i];
		size_t len = pixel_alloc(i);

		if (i >= 4 && stage < 9)
			break;

		if ((stage >= 13 || small_sensor) && i < 4) {
			if (len < (i & 1 ? YLEN/2 : YLEN) + 2 * LEAD)
				return -EINVAL;
			p->sg = dma_alloc_noncontiguous(d, len, DMA_BIDIRECTIONAL,
							GFP_KERNEL, 0);
			if (!p->sg)
				return -ENOMEM;
			if (p->sg->nents != 1 || sg_dma_len(p->sg->sgl) < len)
				return -ERANGE;
			p->dma = sg_dma_address(p->sg->sgl);
			p->virt = dma_vmap_noncontiguous(d, len, p->sg);
		} else {
			p->virt = dma_alloc_coherent(d, len, &p->dma, GFP_KERNEL);
		}
		if (!p->virt)
			return -ENOMEM;
		if (!p->dma || !IS_ALIGNED(p->dma, 128) ||
		    p->dma > U32_MAX - (len - 1u) ||
		    !iommu_iova_to_phys(dom, p->dma) ||
		    !iommu_iova_to_phys(dom, p->dma + len - 1)) {
			scnprintf(outcome, sizeof(outcome),
				  "stage=%d failed_mapping=%d zero=%d unaligned=%d over32=%d missing_head=%d missing_end=%d",
				  stage, i, !p->dma, !IS_ALIGNED(p->dma, 128),
				  p->dma > U32_MAX - (len - 1u),
				  !iommu_iova_to_phys(dom, p->dma),
				  !iommu_iova_to_phys(dom, p->dma + len - 1));
			return -ERANGE;
		}
		pixel_cpu(b, i);
		memset(p->virt, CHECK_BYTE, len);
		pixel_dev(b, i);
	}
	dma_wmb();
	return 0;
}

static void cfg_writer(struct vfe_device *v, struct pixmem *b, int i)
{
	u32 wm = MASTER(i);
	u32 h = i == 0 ? OH : OH / 2;
	u32 wpl = OW / 8;
	/* e.g. one Y and one interleaved UV plane, partitioned in 16-byte units. */
	u32 ub = i ? (1754u << 16) | 924u : 1753u;

	vw(v, wm, 0);
	vw(v, wm + 0x04, lower_32_bits(b->p[i].dma + LEAD));
	vw(v, wm + 0x08, lower_32_bits(b->p[i + 2].dma + LEAD));
	vw(v, wm + 0x0c, 0);
	vw(v, wm + 0x10, ub);
	vw(v, wm + 0x14, ((wpl/2 - 1) << 16) | (h-1));
	/* MSM8953 line based mode uses a 3-bit burst field, unlike 8916. */
	vw(v, wm + 0x18, (wpl << 16) | ((h-1) << 3) | 3u);
	vw(v, wm + 0x1c, ~0U);
	vw(v, wm + 0x20, ~0U);
}

static u32 phase(u32 in, u32 out)
{
	u32 r = vfe_calc_interp_reso(in, out);

	return (r << 20) | ((in << (13 + r)) / out);
}

static void geometry(struct vfe_device *v, u32 inw, u32 inh)
{
	/* Encoder scale and crop, NV12, centered chroma plane at half size. */
	vw(v, 0x75c, 3);
	vw(v, 0x760, (OW << 16) | inw);
	vw(v, 0x764, phase(inw, OW));
	vw(v, 0x768, 0);
	vw(v, 0x76c, (OH << 16) | inh);
	vw(v, 0x770, phase(inh, OH));
	vw(v, 0x774, 0);
	vw(v, 0x778, 3);
	vw(v, 0x77c, (OW/2 << 16) | inw);
	vw(v, 0x780, phase(inw, OW/2));
	vw(v, 0x784, 0);
	vw(v, 0x788, 0);
	vw(v, 0x78c, inw);
	vw(v, 0x790, (OH/2 << 16) | inh);
	vw(v, 0x794, phase(inh, OH/2));
	vw(v, 0x798, 0);
	vw(v, 0x79c, 0);
	vw(v, 0x7a0, inh);
	vw(v, 0x978, inw);
	vw(v, 0x97c, inh);
	vw(v, 0x854, OW-1);
	vw(v, 0x858, OH-1);
	vw(v, 0x85c, OW/2-1);
	vw(v, 0x860, OH/2-1);
	vw(v, 0x874, 0xffffff);
	vw(v, 0x878, 0);
}

static void colour(struct vfe_device *v)
{
	int i;

	/* DEMUX RGGB, neutral gains in Q7, non-stereo. */
	vw(v, 0x424, 1);
	vw(v, 0x428, 0x00800080);
	vw(v, 0x42c, 0x00800080);
	vw(v, 0x430, 0);
	vw(v, 0x434, 0);
	vw(v, 0x438, small_sensor ? 0x9c : 0xc9);
	vw(v, 0x43c, small_sensor ? 0xca : 0xac);
	/* Interpolation weights per the Ofilm preview tuning. */
	vw(v, 0x440, 0);
	vw(v, 0x518, 0x00400080);
	vw(v, 0x51c, 0x00400080);
	vw(v, 0x568, 0x0080ff00);
	vw(v, 0x56c, 0x0001a020);
	for (i = 0; i < 18; i++)
		vw(v, 0x520 + 4*i, BIT(31) | ((i%9) << 24) |
		   ((i < 9 ? 3u : 1022u) << 12) | 102u);
	vw(v, 0x580, 128u | (128u << 9) | (128u << 18));
	/* Limited-range conversion. Q8 coefficients. */
	vw(v, 0x640, 66);
	vw(v, 0x644, 129);
	vw(v, 0x648, 25);
	vw(v, 0x64c, 16);
	vw(v, 0x650, 112u | (112u << 16));
	vw(v, 0x654, 0xfaau | (0xfaau << 16));
	vw(v, 0x658, 112u | (112u << 16));
	vw(v, 0x65c, 0xfd6u | (0xfd6u << 16));
	vw(v, 0x660, 128u | (128u << 16));
	vw(v, 0x888, vr(v, 0x888) | 1);
}

static void program_pix(struct vfe_device *v, struct pixmem *b)
{
	vw(v, CLOCK_EN_TG, vr(v, CLOCK_EN_TG) | 3);
	vw(v, IOCFG, 1 << 12);
	light = initial_light(small_sensor, bars);
	colour(v);
	if (stage >= 6 && !bars)
		tone_start(v);
	geometry(v, stage >= 5 ? INPUT_W : TW, stage >= 5 ? INPUT_H : TH);
	if (stage >= 9)
		bf_set(v, b);
	vw(v, MODCFG, BLOCKS | (stage >= 6 && !bars ? BIT(0) | BIT(14) : 0) |
	   (stage >= 9 ? BIT(7) : 0));
	vw(v, 0x058, 0x00320000);
	cfg_writer(v, b, 0);
	cfg_writer(v, b, 1);
	vw(v, 0x040, 3);
	vw(v, BUSCFG, 0x10000001);
	vw(v, MASTER(0), 1);
	vw(v, MASTER(1), 1);
	vw(v, 0x04c, 3);
}

static int halt_pix(struct vfe_device *v)
{
	u32 status;
	int r;

	vw(v, MASTER(0), 0);
	vw(v, MASTER(1), 0);
	vw(v, UPDATE, 1);
	vw(v, MASK1, BIT(8));
	vw(v, 0x2c0, 1);
	r = readl_poll_timeout(v->base + IRQ1, status, status & BIT(8), 50, 150000);
	vw(v, 0x2c0, 0);
	vw(v, BUSCFG, 0);
	vw(v, MODCFG, 0);
	return !r;
}

static void examine_data(struct pixmem *b, bool finished)
{
	int i;
	unsigned int touched = 0, tail = 0, guard = 0;
	size_t pos = strlen(outcome);

	dma_rmb();
	for (i = 0; i < 4; i++) {
		u8 *p = b->p[i].virt;
		u32 len = i & 1 ? YLEN/2 : YLEN;

		pixel_cpu(b, i);
		if (memchr_inv(p, CHECK_BYTE, LEAD) ||
		    memchr_inv(p + LEAD + len, CHECK_BYTE, pixel_alloc(i) - LEAD - len))
			guard |= BIT(i);
		if (memchr_inv(p + LEAD, CHECK_BYTE, OW))
			touched |= BIT(i);
		if (memchr_inv(p + LEAD + len - OW, CHECK_BYTE, OW))
			tail |= BIT(i);
	}
	scnprintf(outcome + pos, sizeof(outcome)-pos, " head=%x tail=%x guard_bad=%x",touched,tail,guard);
}
