/* SPDX-License-Identifier: GPL-2.0-only */
/* Runs with the real QCOM cycle and the existing explicit hardware peers. */
static unsigned int offline_calls;
static int offline_error;

static int offline_effect(void *opaque)
{
	struct qcom_pcie *p = opaque;

	assert(p->retained_owned && perst && fenced && !link);
	assert(!p->retained_core_on && !p->retained_phy_on);
	assert(deinit_calls == 1 && phy_off == 1 && !init_calls && !phy_on);
	assert(!root_restored && !sid && !setup);
	offline_calls++;
	assert(offline_calls == 1);
	return offline_error;
}

int main(int argc, char **argv)
{
	struct dw_pcie pci = {0};
	const struct qcom_pcie_ops ops = {resource_init, resource_deinit, post_init, config_sid};
	const struct qcom_pcie_cfg cfg = {&ops};
	struct qcom_pcie p = {.pci = &pci, .cfg = &cfg};
	int (*effect)(void *) = offline_effect;
	int ret;

	assert(argc == 2);
	if (!strcmp(argv[1], "default"))
		effect = NULL;
	if (!strcmp(argv[1], "effect-fails"))
		offline_error = -EREMOTEIO;
	if (!strcmp(argv[1], "assert-fails"))
		perst_error = -EIO;
	if (!strcmp(argv[1], "phy-off-fails"))
		phy_off_error = -EIO;
	if (!strcmp(argv[1], "later-init-fails"))
		init_error = -EIO;
	if (!strcmp(argv[1], "later-link-fails"))
		link_error = -ETIMEDOUT;
	ret = CALL_CYCLE(&p, effect, &p);
	assert(p.retained_owned);
	if (perst_error || phy_off_error) {
		assert(ret == -EIO && !offline_calls && !init_calls && !phy_on);
	} else {
		assert(offline_calls == (effect ? 1U : 0U));
		if (offline_error) {
			assert(ret == -EREMOTEIO && !init_calls && !phy_on);
			assert(!p.retained_core_on && !p.retained_phy_on && !link);
			assert(!root_restored && !sid && !setup);
		} else if (init_error || link_error) {
			assert(ret == (init_error ? -EIO : -ETIMEDOUT));
		} else {
			assert(ret == 0 && !fenced && !perst && link);
			assert(p.retained_core_on && p.retained_phy_on);
			assert(init_calls == 1 && deinit_calls == 1 && phy_on == 1 && phy_off == 1);
		}
	}
	if (ret) {
		assert(fenced);
		if (!perst_error)
			assert(perst);
	}
	/* Neither a lost reply nor a failed callback may replay any hardware. */
	unsigned int count = offline_calls, reset_count = attempts, inits = init_calls;
	assert(CALL_CYCLE(&p, effect, &p) == -EALREADY);
	assert(offline_calls == count && attempts == reset_count && init_calls == inits);
	printf("PASS: actual offline cycle %s\n", argv[1]);
	return 0;
}
