// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Mi A2 Lite r8 experimental capture processing. Included by q6adm.c.
 * No per-sample CPU work. Only accept the exact local packet tested on Daisy.
 */
#define DAISY_MONO_TX 0x10315
#define DAISY_EANS 0x10c4a
#define DAISY_SWITCH 0x10c4b
#define DAISY_TUNING 0x10c4c
#define DAISY_FW "daisy-mic-r8/top-eans-v1.bin"

static unsigned int daisy_profile = 2;
module_param(daisy_profile, uint, 0600);
MODULE_PARM_DESC(daisy_profile, "2: calibrated EANS on the upper microphone; other values bypass it");

static bool daisy_verify;
module_param(daisy_verify, bool, 0600);
MODULE_PARM_DESC(daisy_verify, "Check EANS on each new stream instead of only the first");

static bool daisy_calibrated;
module_param(daisy_calibrated, bool, 0444);

static atomic_t daisy_counter = ATOMIC_INIT(0);
static atomic_t daisy_applied = ATOMIC_INIT(0);
static atomic_t daisy_verified = ATOMIC_INIT(0);
static atomic_t daisy_failures = ATOMIC_INIT(0);

static int daisy_stat_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%d\n", atomic_read((atomic_t *)kp->arg));
}

static const struct kernel_param_ops daisy_stats = {
	.get = daisy_stat_get,
};

module_param_cb(daisy_applied, &daisy_stats, &daisy_applied, 0444);
module_param_cb(daisy_verified, &daisy_stats, &daisy_verified, 0444);
module_param_cb(daisy_failures, &daisy_stats, &daisy_failures, 0444);

static void daisy_load(struct q6adm *adm)
{
	static const u8 expected[SHA256_DIGEST_SIZE] = {
		0xad, 0xf3, 0xf2, 0xfb, 0xd6, 0x69, 0xb7, 0x22,
		0xf7, 0x1a, 0x0d, 0x51, 0x4c, 0x4f, 0xc3, 0xa7,
		0xd1, 0x70, 0x74, 0x6d, 0x53, 0x35, 0x47, 0x5d,
		0x63, 0x5e, 0xca, 0x41, 0x6c, 0xe2, 0x9a, 0xe9,
	};
	const struct firmware *fw;
	u8 digest[SHA256_DIGEST_SIZE];

	if (!of_machine_is_compatible("xiaomi,daisy"))
		return;
	WRITE_ONCE(daisy_calibrated, false);
	if (request_firmware_direct(&fw, DAISY_FW, adm->dev))
		return;
	if (fw->size == sizeof(adm->daisy_cal)) {
		sha256(fw->data, fw->size, digest);
		if (!memcmp(digest, expected, sizeof(digest))) {
			memcpy(adm->daisy_cal, fw->data, fw->size);
			adm->daisy_ready = true;
			WRITE_ONCE(daisy_calibrated, true);
		}
	}
	release_firmware(fw);
	if (!adm->daisy_ready)
		dev_warn(adm->dev, "Daisy: ignoring unsupported capture calibration\n");
}

static unsigned int daisy_select(struct q6adm *adm, int port, int path, int rate,
				 int channels, int topology, int bits, int app, int acdb)
{
	if (!adm->daisy_ready || READ_ONCE(daisy_profile) != 2 ||
	    port != TERTIARY_MI2S_TX || path != ADM_PATH_LIVE_REC ||
	    rate != 48000 || channels != 1 || bits != 16 || app || acdb ||
	    topology != NULL_COPP_TOPOLOGY)
		return 0;
	return 2;
}

/* Reply format: status followed by adm_param_data_v5 and in-band data.
 * This runs with copps_list_lock held so a timeout cannot race a free. */
static void daisy_receive(struct q6copp *c, const struct apr_resp_pkt *data)
{
	const u8 *p = data->payload;
	u32 status;
	u16 n;

	if (data->payload_size < 4 || !c->daisy_len ||
	    data->hdr.token != c->daisy_token)
		return;
	status = get_unaligned_le32(p);
	if (!status) {
		if (data->payload_size < 16 ||
		    get_unaligned_le32(p + 4) != DAISY_EANS ||
		    get_unaligned_le32(p + 8) != c->daisy_pid)
			goto bad;
		n = get_unaligned_le16(p + 12);
		if (n != c->daisy_len || n > sizeof(c->daisy_reply) ||
		    data->payload_size < 16 + n)
			goto bad;
		memcpy(c->daisy_reply, p + 16, n);
	}
	goto done;
bad:
	status = ADSP_EBADPARAM;
done:
	c->result.status = status;
	smp_store_release(&c->result.opcode, ADM_CMDRSP_GET_PP_PARAMS_V5);
	wake_up(&c->wait);
}

/* One request per processor block, same ABI as Qualcomm adm_cmd_*_pp_params_v5.
 * The middle byte and the high byte of the echoed token disambiguate replies. */
static int daisy_cmd(struct q6copp *c, const u8 *set, size_t bytes, u32 pid, u16 len)
{
	struct q6adm *a = c->adm;
	struct apr_pkt *pkt;
	u16 seq = (u16)atomic_inc_return(&daisy_counter);
	size_t size = APR_HDR_SIZE + (set ? 16 + bytes : 24 + 12 + len);
	u8 *p;
	u32 token;
	int ret;
	void *mem __free(kfree) = NULL;

	if (c->id < 0 || bytes > 120 || (bytes & 3) ||
	    (!set && ((len != 4 && len != 76) || len > sizeof(c->daisy_reply))))
		return -EINVAL;

	mem = kzalloc(size, GFP_KERNEL);
	if (!mem)
		return -ENOMEM;

	pkt = mem;
	p = (u8 *)mem + APR_HDR_SIZE;
	pkt->hdr.hdr_field = APR_HDR_FIELD(APR_MSG_TYPE_SEQ_CMD,
					    APR_HDR_LEN(APR_HDR_SIZE), APR_PKT_VER);
	pkt->hdr.pkt_size = size;
	pkt->hdr.src_port = q6afe_get_port_id(c->afe_port);
	pkt->hdr.dest_port = c->id;
	token = (u32)c->afe_port << 16 | c->copp_idx |
		(u32)(seq & 0xff) << 8 | (u32)(seq >> 8) << 24;
	pkt->hdr.token = token;

	if (set) {
		pkt->hdr.opcode = ADM_CMD_SET_PP_PARAMS_V5;
		put_unaligned_le32(bytes, p + 12);
		memcpy(p + 16, set, bytes);
	} else {
		pkt->hdr.opcode = ADM_CMD_GET_PP_PARAMS_V5;
		put_unaligned_le32(DAISY_EANS, p + 12);
		put_unaligned_le32(pid, p + 16);
		put_unaligned_le16(12 + len, p + 20);
	}
	spin_lock_irq(&a->copps_list_lock);
	c->daisy_pid = pid;
	c->daisy_len = len;
	c->daisy_token = token;
	spin_unlock_irq(&a->copps_list_lock);

	ret = q6adm_apr_send_copp_pkt(a, c, pkt, set ? 0 : ADM_CMDRSP_GET_PP_PARAMS_V5);
	spin_lock_irq(&a->copps_list_lock);
	c->daisy_token = 0;
	c->daisy_len = 0;
	spin_unlock_irq(&a->copps_list_lock);
	if (ret < 0)
		return ret;
	return 0;
}

static int daisy_program(struct q6copp *c)
{
	/* Keep these five transactions byte-identical to the listening test. */
	static const u8 sizes[] = { 16, 120, 16, 88, 16 };
	const u8 *cal = c->adm->daisy_cal;
	unsigned int i, offset = 0;
	int ret;

	for (i = 0; i < ARRAY_SIZE(sizes); i++) {
		if (offset + sizes[i] > sizeof(c->adm->daisy_cal))
			return -EOVERFLOW;
		ret = daisy_cmd(c, cal + offset, sizes[i], 0, 0);
		if (ret)
			return ret;
		offset += sizes[i];
	}

	if (!READ_ONCE(c->adm->daisy_checked) || READ_ONCE(daisy_verify)) {
		ret = daisy_cmd(c, NULL, 0, DAISY_SWITCH, 4);
		if (ret)
			return ret;
		if (get_unaligned_le32(c->daisy_reply) != 1)
			return -EIO;
		ret = daisy_cmd(c, NULL, 0, DAISY_TUNING, 76);
		if (ret)
			return ret;
		/* 152 bytes of preceding blocks, then 12 bytes of APR data header. */
		if (memcmp(c->daisy_reply, cal + 164, 76))
			return -EIO;
		WRITE_ONCE(c->adm->daisy_checked, true);
		atomic_inc(&daisy_verified);
		dev_info(c->adm->dev, "Daisy: EANS enabled and 76 tuning bytes verified\n");
	}
	atomic_inc(&daisy_applied);
	return 0;
}
