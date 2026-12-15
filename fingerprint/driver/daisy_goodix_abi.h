/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef DAISY_GOODIX_ABI_H
#define DAISY_GOODIX_ABI_H
#include <linux/types.h>
#include <linux/ioctl.h>
#define DG_MAGIC 0x31464744
#define DG_CAPTURE _IO('G',1)
#define DG_CANCEL _IO('G',2)
#define DG_RAW_SIZE 10564
/* Fixed little endian packet; no kernel pointers or architecture-sized fields.
 * flags: bit0 sensor stop confirmed; bit1 frame CRC valid.
 * Negative status in signed32 representation; length=0 on any failure.
 * Padding makes size10616 on both32 and64-bit ABIs. */
struct dg_packet {
 __le32 magic,version,sequence,status;
 __le64 timestamp_ns,elapsed_ns;
 __le32 messages,hwid,length,flags;
 __u8 raw[DG_RAW_SIZE];
 __le32 reserved;
};
#endif
