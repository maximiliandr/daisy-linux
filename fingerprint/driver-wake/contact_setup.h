// SPDX-License-Identifier: GPL-2.0-only
/* Daisy-only single FDT observation across one suspend. No authentication or frame export.
 * Single fixed profile, no userspace register access. No retry on an IRQ.
 * All SPI is synchronous. SPI is closed before sleep and reacquired on file release.
 */
#include "includes.h"
#include <linux/miscdevice.h>
static atomic_t cancel_capture = ATOMIC_INIT(0);
static int setup_rc, stop_rc, close_rc, started, duration_ms, stop_ok;
static int irq_before, irq_after;
static u64 begin;
static int reopen_rc, status_rc, final_close, completed;
static atomic_t used = ATOMIC_INIT(0);
module_param(reopen_rc, int, 0400);
module_param(status_rc, int, 0400);
module_param(final_close, int, 0400);
module_param(completed, int, 0400);
module_param(setup_rc, int, 0400);
module_param(stop_rc, int, 0400);
module_param(close_rc, int, 0400);
module_param(started, int, 0400);
module_param(duration_ms, int, 0400);
module_param(stop_ok, int, 0400);
module_param(irq_before, int, 0400);
module_param(irq_after, int, 0400);
/* Generated function prefix ends immediately after factory calibration. */
#include "detect_prefix.h"
    }
    BUILD_BUG_ON(sizeof(dn2_detect) != sizeof(ff.image));
    memcpy(ff.image, dn2_detect, sizeof(ff.image));
    /* Existing OTP checks require both copies of the 2-bit offset to agree.
     * Vendor 5ece0..5ed76 and 526bc, record +420. See otp-init/RESULT.txt. */
    t = (ff.otp[0x2a] + 16) & 0x1f0;
    if (!t) { ret = -EINVAL; goto done; }
    delay = ((51200 + 25600 * (ff.otp[0x2a] & 15)) / t) / 48;
    if (!delay || delay > 255) { ret = -ERANGE; goto done; }
    ff_set_be16(ff.image + 0x56 - 0x20, 0x2004 + (ff.otp[0x1b] & 3));
    ff.image[0x82 - 0x20] = delay;
    FF_TRY(ff_command(0xc0));
    usleep_range(1000,1500);
    FF_TRY(ff_write16(0x124, 0xffff));
    FF_TRY(ff_read16(0x126, &value));
    irq_before = value;
    if (value) { ret = -EAGAIN; goto done; }
    ff.tx[0] = 0xf0;
    ff_set_be16(ff.tx + 1, 0x20);
    ff_set_be16(ff.tx + 3, sizeof(ff.image)/2);
    memcpy(ff.tx+5, ff.image, sizeof(ff.image));
    FF_TRY(ff_xfer(5+sizeof(ff.image), false, 960000, "detect-config"));
    FF_TRY(ff_write16(0x228, 0));
    FF_TRY(ff_command(0xc1));
    started = 1;
    begin = ktime_get_boottime_ns();
    usleep_range(1500,2000);
    FF_TRY(ff_read16(0x126, &value));
    if (value) { ret = -EAGAIN; goto done; }
    return 0;
done:
    if (ff.mutated) {
        stop_ret = ff_stop();
        stop_rc = stop_ret;
        stop_ok = ff.stop_observed;
        if (!ret) ret = stop_ret;
    }
    return ret;
}
#undef FF_TRY
#include "controller_lease.h"
/* The independent live module remains installed but idle. The caller owns
 * store/lock for the entire cycle. No access to this node from the gate. */
static void finish_detector(void)
{
    u16 status;
    duration_ms = div_u64(ktime_get_boottime_ns() - begin, 1000000);
    reopen_rc = sensor_open();
    if (reopen_rc)
        return;
    ff.deadline_ns = ktime_get_ns() + 1500000000ULL;
    status_rc = ff_read16(0x126, &status);
    if (!status_rc) irq_after = status;
    stop_rc = ff_stop();
    stop_ok = ff.stop_observed;
    final_close = lease_close();
    completed = 1;
}
