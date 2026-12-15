/* SPDX-License-Identifier: GPL-2.0-only */
/* Experimental GF3258DN2 one-frame profile. See README.md for provenance.
 * No generic register interface, retries, OTP programming, firmware upload,
 * reset GPIO, power-rail changes, enrollment or matching.
 * spi_sync is synchronous: a software deadline NEVER frees a live transfer.
 */
#include <linux/delay.h>
/* The IMAGE settings are generated locally from a verified input. */
#include <linux/vmalloc.h>
#include "dn2_image_defaults.h"

#define FF_PAYLOAD 10560
#define FF_FRAME (FF_PAYLOAD + 4)
#define FF_WIRE (FF_FRAME + 1)
#define FF_TRACE_SIZE (256 * 1024)
#define FF_MAX_MESSAGES 1000
#define FF_POLL_LIMIT 100

static struct {
	bool initialized;
	struct spi_device *spi;
	struct clk *core;
	u8 *tx, *rx, *frame;
	u8 otp[64], image[268];
	char *trace;
	size_t trace_len;
	unsigned int messages, polls, otp_bytes, frame_bytes, selector, read_hz;
	u32 hwid, expected_crc, computed_crc;
	u16 factory_id, stop_status[2];
	u64 start_ns, deadline_ns;
	bool mutated, cleanup, crc_ok, started, stop_observed, image_config_prepared;
	int primary_rc, stop_command_rc, stop_ack_rc, stop_read_rc, result_rc;
	const char *phase, *primary_phase;
	char summary[2048];

} ff;

static void ff_phase(const char *phase)
{
	ff.phase = phase;

}

static u16 ff_be16(const u8 *p) { return ((u16)p[0] << 8) | p[1]; }
static void ff_set_be16(u8 *p, u16 v) { p[0] = v >> 8; p[1] = v; }

static void ff_free(void)
{

	kfree_sensitive(ff.tx); ff.tx = NULL;
	kfree_sensitive(ff.rx); ff.rx = NULL;
	kfree_sensitive(ff.frame); ff.frame = NULL;
	vfree(ff.trace); ff.trace = NULL;
}

static int ff_xfer(unsigned int len, bool receive, unsigned int hz,
		   const char *tag)
{
	struct spi_transfer x = { };
	struct spi_message m;
	u64 started, elapsed;
	unsigned long actual_hz;
	int ret;
	if (!len || len > FF_WIRE || ff.messages >= FF_MAX_MESSAGES)
		return -E2BIG;
	if (!ff.cleanup && atomic_read(&cancel_capture))
		return -ECANCELED;
	if (!ff.cleanup && ktime_get_ns() >= ff.deadline_ns)
		return -ETIMEDOUT;
	x.tx_buf = ff.tx;
	x.rx_buf = receive ? ff.rx : NULL;
	x.len = len; x.bits_per_word = 8; x.speed_hz = hz;
	if (receive)
		memset(ff.rx, 0, len);
	spi_message_init(&m);
	spi_message_add_tail(&x, &m);
	ff.messages++;
	started = ktime_get_ns();
	ret = spi_sync(ff.spi, &m);
	elapsed = ktime_get_ns() - started;
	actual_hz = clk_get_rate(ff.core);
	if (!ret && (m.status || m.actual_length != len || actual_hz != hz))
		ret = m.status ? m.status : -EIO;
	if (ff.trace && ff.trace_len < FF_TRACE_SIZE)
		ff.trace_len += scnprintf(ff.trace + ff.trace_len,
			FF_TRACE_SIZE - ff.trace_len,
			"%u,%s,%s,%u,%u,%u,%d,%d,%llu,%lu\n", ff.messages,
			ff.phase, tag, len, hz, m.actual_length, ret, m.status,
			(unsigned long long)elapsed, actual_hz);
	return ret;
}

static int ff_command(u8 command)
{
	ff.tx[0] = command;
	return ff_xfer(1, false, 960000, "command");
}

static int ff_read(u16 reg, unsigned int len, unsigned int hz)
{
	int ret;
	if (!len || len > FF_FRAME)
		return -EINVAL;
	ff.tx[0] = 0xf0; ff_set_be16(ff.tx + 1, reg);
	ret = ff_xfer(3, false, 960000, "read-address");
	if (ret)
		return ret;
	/* Explicit Linux adaptation: native CS per message, zero dummy MOSI.
	 * The original QSEE TX descriptor has length1, RX has lengthN+1.
	 */
	memset(ff.tx, 0, len + 1); ff.tx[0] = 0xf1;
	return ff_xfer(len + 1, true, hz, "read-data");
}

static int ff_read16(u16 reg, u16 *value)
{
	int ret = ff_read(reg, 2, 960000);
	if (!ret)
		*value = ff_be16(ff.rx + 1);
	return ret;
}

static int ff_write16(u16 reg, u16 value)
{
	ff.tx[0] = 0xf0; ff_set_be16(ff.tx + 1, reg);
	ff_set_be16(ff.tx + 3, 1); ff_set_be16(ff.tx + 5, value);
	return ff_xfer(7, false, 960000, "write16");
}

static int ff_rmw16(u16 reg, u16 mask, u16 value)
{
	u16 old;
	int ret = ff_read16(reg, &old);
	return ret ? ret : ff_write16(reg, (old & mask) | value);
}

/* Direct vendor reset-IRQ idle path, intentionally no FDT maintenance scan.
 * Observation of two clear status samples is not a hardware power-off proof.
 * All operations below are attempted once even after a preceding error.
 */
static int ff_stop(void)
{
	int r0, r1;
	if (ff.cleanup) return -EALREADY;
	ff.cleanup = true; ff_phase("stop");
	ff.stop_command_rc = ff_command(0xc0);
	usleep_range(1000, 1500);
	ff.stop_ack_rc = ff_write16(0x124, 0xffff);
	r0 = ff_read16(0x126, &ff.stop_status[0]);
	usleep_range(2000, 3000);
	r1 = ff_read16(0x126, &ff.stop_status[1]);
	ff.stop_read_rc = r0 ? r0 : r1;
	ff.stop_observed = !ff.stop_command_rc && !ff.stop_ack_rc && !r0 && !r1 &&
		!ff.stop_status[0] && !ff.stop_status[1];
	if (ff.stop_command_rc) return ff.stop_command_rc;
	if (ff.stop_ack_rc) return ff.stop_ack_rc;
	if (ff.stop_read_rc) return ff.stop_read_rc;
	return ff.stop_observed ? 0 : -EAGAIN;
}

static u8 ff_crc8_add(u8 crc, u8 value)
{
	int i;
	crc ^= value;
	for (i = 0; i < 8; i++)
		crc = (crc << 1) ^ ((crc & 0x80) ? 7 : 0);
	return crc;
}

static u8 ff_crc8_group(unsigned int group)
{
	u8 crc = 0;
	unsigned int i;
	for (i = 0; i < 64; i++) {
		bool take = group == 0 ?
			((i >= 0x16 && i < 0x1c) || (i >= 0x1d && i < 0x24) ||
			 (i >= 0x28 && i < 0x32)) : group == 1 ?
			((i >= 0x0b && i < 0x16) || i == 0x1c ||
			 (i >= 0x32 && i < 0x3c) || i == 0x3e) :
			(i < 0x0b || (i >= 0x24 && i < 0x28));
		if (take) crc = ff_crc8_add(crc, ff.otp[i]);
	}
	return crc ^ 0xff;
}

static u8 ff_choose(u8 a, u8 b, u8 c)
{
	u8 inverse = c ^ 0xff;
	if (a && a == inverse) return a;
	if (b && b == inverse) return b;
	if (a && a == b) return a;
	return 0;
}

static int ff_check_otp(u8 *dac0, u8 *dac1)
{
	if (ff_crc8_group(0) != ff.otp[0x3f] ||
	    ff_crc8_group(1) != ff.otp[0x3d] ||
	    ff_crc8_group(2) != ff.otp[0x3c])
		return -EBADMSG;
	/* Narrow normal-FT profile: no vendor saved-data or repair fallback. */
	if (!ff.otp[0x24] || ff.otp[0x24] != ff.otp[0x38] ||
	    !ff.otp[0x26] || ff.otp[0x26] != ff.otp[0x3a] ||
	    !ff.otp[0x13] || ff.otp[0x13] != ff.otp[0x36] ||
	    !ff.otp[0x2a] || ff.otp[0x2a] != ff.otp[0x2d] ||
	    (ff.otp[0x1b] & 3) != ((ff.otp[0x1b] >> 4) & 3))
		return -EOPNOTSUPP;
	*dac0 = ff_choose(ff.otp[0x24], ff.otp[0x38], ff.otp[0x39]);
	*dac1 = ff_choose(ff.otp[0x26], ff.otp[0x3a], ff.otp[0x3b]);
	return (*dac0 && *dac1) ? 0 : -EOPNOTSUPP;
}

static u32 ff_crc32(const u8 *data, size_t count)
{
	u32 crc = 0xffffffff;
	size_t i;
	int bit;
	for (i = 0; i < count; i++) {
		crc ^= (u32)data[i] << 24;
		for (bit = 0; bit < 8; bit++)
			crc = (crc << 1) ^ ((crc & 0x80000000) ? 0x04c11db7 : 0);
	}
	return crc;
}

#define FF_TRY(call) do { ret = (call); if (ret) goto done; } while (0)
static int ff_protocol(void)
{
	unsigned int i, t, denominator;
	u16 value, irq;
	u8 a = 0, b = 0;
	int ret = 0, stop_ret;
	if (!ff.initialized) {
	ff_phase("identity");
	FF_TRY(ff_read(0, 4, 960000));
	ff.hwid = ((u32)ff.rx[1] << 8) | ff.rx[2] |
		((u32)ff.rx[3] << 24) | ((u32)ff.rx[4] << 16);
	if ((ff.hwid >> 8) != 0x220f) { ret = -ENODEV; goto done; }
	ff.mutated = true; ff_phase("prefix");
	/* 54446,545f6,555f4,547a8: exact successful DN2 prefix. */
	FF_TRY(ff_write16(0x124, 0xffff));
	FF_TRY(ff_write16(0x12, 0x1303));
	FF_TRY(ff_rmw16(0x130, 0xffff, 0x8000));
	FF_TRY(ff_rmw16(0x140, 0xffff, 1));
	FF_TRY(ff_write16(0x210, 0x50));
	/* 5d4f8 -> 50e38 with OTP not yet valid. */
	FF_TRY(ff_command(0xc0)); usleep_range(1000, 1500);
	FF_TRY(ff_write16(0x124, 0xffff));
	FF_TRY(ff_write16(0x220, 8));
	FF_TRY(ff_write16(0x236, 0));
	FF_TRY(ff_write16(0x238, 0));
	FF_TRY(ff_write16(0x23a, 0));
	ff_phase("otp");
	for (i = 0; i < 64; i++) {
		FF_TRY(ff_write16(0x102, 0));
		FF_TRY(ff_write16(0x102, i * 0x80));
		FF_TRY(ff_write16(0x102, i * 0x80 + 1));
		FF_TRY(ff_write16(0x102, i * 0x80));
		FF_TRY(ff_read16(0x106, &value));
		ff.otp[i] = value >> (8 * (i & 1));
		ff.otp_bytes = i + 1;
	}
	FF_TRY(ff_check_otp(&a, &b));
	ff_phase("calibration");
	FF_TRY(ff_write16(0x130, 0xd064));
	FF_TRY(ff_rmw16(0x140, 0xfffe, b >> 6));
	FF_TRY(ff_rmw16(0x220, 0xefff, (b << 5) & 0x1000));
	FF_TRY(ff_rmw16(0x200, 0xc0c0, (a | (b << 8)) & 0x3f3f));
	/* Fresh read of220 is required after its previous RMW. */
	FF_TRY(ff_rmw16(0x220, 0xe00f, ff.otp[0x32] << 4));
	FF_TRY(ff_write16(0x236, ff.otp[0x33]));
	FF_TRY(ff_write16(0x238, ff.otp[0x34]));
	FF_TRY(ff_write16(0x23a, ff.otp[0x35]));
	FF_TRY(ff_write16(8, 0x1010));
	FF_TRY(ff_read16(6, &ff.factory_id));
	FF_TRY(ff_write16(8, 0x1111));
	/* Only IMAGE block4 is transmitted. FDT offset/delay patches affect
	 * other blocks; no FDT/navigation operation is present in this profile.
	 */
	memcpy(ff.image, dn2_image_default, sizeof(ff.image));
	t = (ff.otp[0x2a] + 16) & 0x1f0;
	ff_set_be16(ff.image + 0x5c - 0x20, t);
	if (ff_be16(ff.image + 0x66 - 0x20) != 0x0200 ||
	    ff_be16(ff.image + 0x7c - 0x20) != 0x5801) {
		ret = -EOPNOTSUPP; goto done;
	}
	ff.image_config_prepared = true;
	denominator = 2 * (64 + t + 8) / 5;
	ff.selector = min(10U, 9 * (12 * 88 / denominator) / 10);
	ff.read_hz = ff.selector <= 4 ? 960000 : ff.selector <= 9 ? 4800000 : 9600000;
	if (clk_round_rate(ff.core, ff.read_hz) != ff.read_hz) {
		ret = -ERANGE; goto done;
	}
	ff.initialized = true;
	}
	/* Explicit idle again; no reliance on a fabricated cached state. */
	ff_phase("preimage-idle");
	FF_TRY(ff_command(0xc0)); usleep_range(1000, 1500);
	FF_TRY(ff_write16(0x124, 0xffff));
	ff_phase("image-start");
	ff.tx[0] = 0xf0; ff_set_be16(ff.tx + 1, 0x20);
	ff_set_be16(ff.tx + 3, sizeof(ff.image) / 2);
	memcpy(ff.tx + 5, ff.image, sizeof(ff.image));
	FF_TRY(ff_xfer(5 + sizeof(ff.image), false, 960000, "image-config"));
	FF_TRY(ff_command(0xc2)); usleep_range(1000, 1500);
	/* Any partial start must take the same stop path. No second trigger. */
	ff.started = true;
	FF_TRY(ff_write16(0x54, 0x0110));
	ff_phase("poll");
	for (i = 0; i < FF_POLL_LIMIT; i++) {
		FF_TRY(ff_read16(0x126, &irq)); ff.polls++;
		/* Reset or any unrelated flag aborts; do not run the full IRQ handler. */
		if (irq & ~0x0008) { ret = -EPROTO; goto done; }
		if (irq & 8) break;
		usleep_range(5000, 6000);
	}
	if (i == FF_POLL_LIMIT) { ret = -ETIMEDOUT; goto done; }
	ff_phase("frame");
	FF_TRY(ff_write16(0x124, 8));
	FF_TRY(ff_read(0xaaaa, FF_FRAME, ff.read_hz));
	memcpy(ff.frame, ff.rx + 1, FF_FRAME); ff.frame_bytes = FF_FRAME;
	ff.computed_crc = ff_crc32(ff.frame, FF_PAYLOAD);
	ff.expected_crc = ((u32)ff.frame[FF_PAYLOAD + 2] << 24) |
		((u32)ff.frame[FF_PAYLOAD + 3] << 16) |
		((u32)ff.frame[FF_PAYLOAD] << 8) | ff.frame[FF_PAYLOAD + 1];
	ff.crc_ok = ff.computed_crc == ff.expected_crc;
	if (!ff.crc_ok) ret = -EBADMSG;
done:
	ff.primary_rc = ret;
	ff.primary_phase = ff.phase;

	if (ff.mutated) {
		stop_ret = ff_stop();
		if (!ret) ret = stop_ret;
	}
	return ret;
}
#undef FF_TRY
