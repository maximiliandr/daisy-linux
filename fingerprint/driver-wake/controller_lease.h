/* SPDX-License-Identifier: GPL-2.0-only */
/* Derived controller lease. Only Daisy QUP5 and its exact DT pin policy. */
#define QUP5_BASE 0x07af5000
#define QUP5_SIZE 0x600
static struct {
 struct platform_device *pdev;
 struct spi_controller *host;
 struct pinctrl *pins;
 struct pinctrl_state *sleep;
 unsigned long original_rate;
} lease;
static int require_pinctrl_policy(struct device_node *node)
{
	struct device_node *tlmm, *def = NULL, *sleep = NULL;
	struct resource resource;
	u32 ranges[4];
	int ret = -EINVAL;

	tlmm = of_find_node_by_path("/soc@0/pinctrl@1000000");
	if (!tlmm || !of_device_is_compatible(tlmm, "qcom,msm8953-pinctrl") ||
	    of_address_to_resource(tlmm, 0, &resource) ||
	    resource_type(&resource) != IORESOURCE_MEM ||
	    resource.start != 0x01000000 || resource_size(&resource) != 0x00300000)
		goto out;
	if (of_property_count_u32_elems(tlmm, "gpio-reserved-ranges") != 4 ||
	    of_property_read_u32_array(tlmm, "gpio-reserved-ranges", ranges, 4) ||
	    ranges[0] != 0 || ranges[1] != 4 ||
	    ranges[2] != 135 || ranges[3] != 4)
		goto out;
	if (of_property_count_strings(node, "pinctrl-names") != 2 ||
	    of_property_match_string(node, "pinctrl-names", "default") != 0 ||
	    of_property_match_string(node, "pinctrl-names", "sleep") != 1 ||
	    of_property_count_u32_elems(node, "pinctrl-0") != 1 ||
	    of_property_count_u32_elems(node, "pinctrl-1") != 1)
		goto out;
	def = of_parse_phandle(node, "pinctrl-0", 0);
	sleep = of_parse_phandle(node, "pinctrl-1", 0);
	if (!def || !sleep || def->parent != tlmm || sleep->parent != tlmm ||
	    !of_node_name_eq(def, "spi-5-default-state") ||
	    !of_node_name_eq(sleep, "spi-5-sleep-state"))
		goto out;
	ret = 0;
out:
	of_node_put(sleep);
	of_node_put(def);
	of_node_put(tlmm);
	return ret;
}

static int require_unused_node(struct device_node *node)
{
	struct platform_device *existing;
	struct device_node *child;

	if (!node || of_device_is_available(node))
		return -EINVAL;
	existing = of_find_device_by_node(node);
	if (existing) {
		put_device(&existing->dev);
		return -EBUSY;
	}
	child = of_get_next_child(node, NULL);
	if (child) {
		of_node_put(child);
		return -EBUSY;
	}
	return 0;
}

static int count_child(struct device *dev, void *data)
{
	unsigned int *count = data;

	(*count)++;
	return 0;
}


static int lease_open(void)
{
	struct device_node *node = NULL, *peer = NULL;
	struct platform_device *parent = NULL, *pdev = NULL;
	struct platform_device_info info = { };
	struct spi_controller *host;
	struct pinctrl *pins = NULL;
	struct pinctrl_state *default_state = NULL, *sleep_state = NULL;
	struct device *existing;
	struct resource resource, peer_resource;
	unsigned int children = 0;
	bool probed = false;
	bool dma_ready = false, dma_fallback_cleanup = false;
	bool dma_rx_present = false, dma_tx_present = false;
	bool default_confirmed = false, sleep_applied = false;
	int sleep_ret = -ENODATA;
	int ret, irq, bus_num = -1;
	node = of_find_node_by_path("/soc@0/spi@7af5000");
	peer = of_find_node_by_path("/soc@0/i2c@7af5000");
	ret = require_unused_node(node);
	if (ret)
		goto out;
	ret = require_unused_node(peer);
	if (ret)
		goto out;
	if (!of_device_is_compatible(node, "qcom,spi-qup-v2.2.1") ||
	    !of_device_is_compatible(peer, "qcom,i2c-qup-v2.2.1")) {
		ret = -ENODEV;
		goto out;
	}
	ret = require_pinctrl_policy(node);
	if (ret)
		goto out;
	ret = of_address_to_resource(node, 0, &resource);
	if (ret)
		goto out;
	ret = of_address_to_resource(peer, 0, &peer_resource);
	if (ret)
		goto out;
	if (resource.start != QUP5_BASE || resource_size(&resource) != QUP5_SIZE ||
	    resource_type(&resource) != IORESOURCE_MEM ||
	    peer_resource.start != resource.start ||
	    resource_size(&peer_resource) != resource_size(&resource)) {
		ret = -EINVAL;
		goto out;
	}
	existing = bus_find_device_by_name(&platform_bus_type, NULL, "spi_qup");
	if (existing) {
		put_device(existing);
		ret = -EBUSY;
		goto out;
	}
	parent = of_find_device_by_node(node->parent);
	if (!parent) {
		ret = -ENODEV;
		goto out;
	}

	/* Ordinary OF matching and pinctrl_bind_pins are intentional here.
	 * The disabled original node is explicitly instantiated once, without
	 * changing DT status or adding a child during controller registration.
	 * Driver core attempts default
	 * before probe; the explicit public selection below qualifies the result.
	 */
	info.parent = &parent->dev;
	info.name = "spi_qup";
	info.id = PLATFORM_DEVID_NONE;
	info.fwnode = of_fwnode_handle(node);
	info.of_node_reused = false;
	info.res = &resource;
	info.num_res = 1;
	info.dma_mask = DMA_BIT_MASK(32);
	pr_info("DAISY_GOODIX_FRAME token=%s phase=before_register base=0x07af5000 size=0x600 reused=0 profile=dn2_one_frame\n",
		"detect-once");
	pdev = platform_device_register_full(&info);
	if (IS_ERR(pdev)) {
		ret = PTR_ERR(pdev);
		pdev = NULL;
		goto out;
	}
	pr_info("DAISY_GOODIX_FRAME token=%s phase=registered device=%s\n",
		"detect-once", dev_name(&pdev->dev));
	/* No retry/attach loop. A registered but unbound/deferred device fails
	 * this one attempt and is unregistered through the same cleanup path.
	 */
	device_lock(&pdev->dev);
	pins = pinctrl_get(&pdev->dev);
	if (!IS_ERR(pins)) {
		default_state = pinctrl_lookup_state(pins, "default");
		sleep_state = pinctrl_lookup_state(pins, "sleep");
	}
	if (!pdev->dev.driver || strcmp(pdev->dev.driver->name, "spi_qup")) {
		ret = -ENODEV;
		goto unlock;
	}
	host = dev_get_drvdata(&pdev->dev);
	if (!host || host->dev.parent != &pdev->dev ||
	    !device_is_registered(&host->dev)) {
		ret = -ENXIO;
		goto unlock;
	}
	ret = device_for_each_child(&host->dev, &children, count_child);
	if (ret || children) {
		ret = ret ? ret : -EBUSY;
		goto unlock;
	}
	dma_ready = host->can_dma != NULL;
	dma_rx_present = !IS_ERR_OR_NULL(host->dma_rx);
	dma_tx_present = !IS_ERR_OR_NULL(host->dma_tx);
	if (!dma_ready) {
		/* Pinned init_dma releases every acquired channel on failure but
		 * leaves stale pointers. A non-DEFER failure can still bind in
		 * FIFO mode. Clear only this verified, childless controller's
		 * released pointers so ordinary remove does not release twice.
		 * Successful DMA setup sets can_dma and never takes this branch.
		 */
		host->dma_rx = NULL;
		host->dma_tx = NULL;
		dma_fallback_cleanup = true;
		pr_info("DAISY_GOODIX_FRAME token=%s phase=dma_fallback_cleanup old_rx_pointer=%u old_tx_pointer=%u\n",
			"detect-once", dma_rx_present, dma_tx_present);
	}
	irq = platform_get_irq(pdev, 0);
	if (irq < 0) {
		ret = irq;
		goto unlock;
	}
	/* Do not infer success from driver binding: bind_pins can ignore errors.
	 * Public explicit selection either confirms already-current default
	 * without another write, applies it, or reports a real failure.
	 */
	if (IS_ERR_OR_NULL(pins) || IS_ERR_OR_NULL(default_state) ||
	    IS_ERR_OR_NULL(sleep_state)) {
		ret = -ENXIO;
		goto unlock;
	}
	pr_info("DAISY_GOODIX_FRAME token=%s phase=before_default api=select_state default_lookup=1 sleep_lookup=1\n",
		"detect-once");
	ret = pinctrl_select_state(pins, default_state);
	pr_info("DAISY_GOODIX_FRAME token=%s phase=after_default rc=%d\n",
		"detect-once", ret);
	if (ret)
		goto unlock;
	default_confirmed = true;
	bus_num = host->bus_num;
	pr_info("DAISY_GOODIX_FRAME token=%s phase=bound driver=spi_qup controller=%s bus_num=%d irq=%d children=%u dma_ready=%u dma_rx_pointer=%u dma_tx_pointer=%u dma_fallback_cleanup=%u\n",
		"detect-once", dev_name(&host->dev), bus_num, irq, children,
		dma_ready, dma_rx_present, dma_tx_present, dma_fallback_cleanup);
	probed = true;
	ret = 0;
unlock:
	device_unlock(&pdev->dev);
	if (!ret) {
		lease.pdev = pdev; lease.host = host; lease.pins = pins;
		lease.sleep = sleep_state;
		put_device(&parent->dev); of_node_put(peer); of_node_put(node);
		return 0;
	}
out:
	if (pdev) {
		device_lock(&pdev->dev);
		if (!IS_ERR_OR_NULL(pins) && !IS_ERR_OR_NULL(sleep_state)) {
			pr_info("DAISY_GOODIX_FRAME token=%s phase=before_sleep api=select_state\n", "detect-once");
			sleep_ret = pinctrl_select_state(pins, sleep_state);
			sleep_applied = !sleep_ret;
		}
		pr_info("DAISY_GOODIX_FRAME token=%s phase=after_sleep rc=%d applied=%u endpoint=dt_sleep\n",
			"detect-once", sleep_ret, sleep_applied);
		device_unlock(&pdev->dev);
		if (!IS_ERR_OR_NULL(pins))
			pinctrl_put(pins);
		pins = NULL;
		if (sleep_ret && !ret)
			ret = sleep_ret;
		pr_info("DAISY_GOODIX_FRAME token=%s phase=before_unregister probed=%u\n",
			"detect-once", probed);
		platform_device_unregister(pdev);
		pdev = NULL;
		pr_info("DAISY_GOODIX_FRAME token=%s phase=unregistered\n", "detect-once");
	}
	if (parent)
		put_device(&parent->dev);
	of_node_put(peer);
	of_node_put(node);
	pr_info("DAISY_GOODIX_FRAME token=%s phase=cleanup rc=%d probed=%u bus_num=%d resources_held=0 dt_edited=0 dma_fallback_cleanup=%u default_confirmed=%u sleep_applied=%u\n",
		"detect-once", ret, probed, bus_num, dma_fallback_cleanup,
		default_confirmed, sleep_applied);
	return ret;
}

static int lease_close(void)
{
 int ret=0;
 if (!lease.pdev) return 0;
 if (ff.spi) { spi_unregister_device(ff.spi); ff.spi=NULL; }
 if (ff.core) {
  ret=dev_pm_opp_set_rate(&lease.pdev->dev, lease.original_rate);
  if (!ret && clk_get_rate(ff.core)!=lease.original_rate) ret=-EIO;
  clk_put(ff.core); ff.core=NULL;
 }
 if (lease.pins) {
  int r=pinctrl_select_state(lease.pins,lease.sleep);
  if (!ret) ret=r;
  pinctrl_put(lease.pins);
 }
 platform_device_unregister(lease.pdev);
 memset(&lease,0,sizeof(lease));
 ff_free(); memzero_explicit(&ff,sizeof(ff));
 return ret;
}
static int sensor_open(void)
{
 struct spi_device *spi;
 int ret=lease_open();
 if (ret) return ret;
 ff.core=clk_get(&lease.pdev->dev,"core");
 if (IS_ERR(ff.core)) { ret=PTR_ERR(ff.core);ff.core=NULL;goto fail; }
 lease.original_rate=clk_get_rate(ff.core);
 if (!lease.original_rate || clk_round_rate(ff.core,lease.original_rate)!=lease.original_rate ||
     clk_round_rate(ff.core,960000)!=960000) {ret=-ERANGE;goto fail;}
 ff.tx=kzalloc(FF_WIRE,GFP_KERNEL);ff.rx=kzalloc(FF_WIRE,GFP_KERNEL);
 ff.frame=kzalloc(FF_FRAME,GFP_KERNEL);
 if (!ff.tx || !ff.rx || !ff.frame) {ret=-ENOMEM;goto fail;}
 spi=spi_alloc_device(lease.host);
 if (!spi) {ret=-ENOMEM;goto fail;}
 spi->mode=SPI_MODE_0;spi->bits_per_word=8;spi->max_speed_hz=9600000;
 spi_set_chipselect(spi,0,0);spi->cs_index_mask=BIT(0);
 strscpy(spi->modalias,"daisy-goodix-fdt",sizeof(spi->modalias));
 ret=spi_add_device(spi);
 if (ret) {spi_dev_put(spi);goto fail;}
 ff.spi=spi;
 device_lock(&spi->dev);ret=spi->dev.driver ? -EBUSY : 0;device_unlock(&spi->dev);
 if (ret) goto fail;
 return 0;
fail:
 lease_close();return ret;
}
