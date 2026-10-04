// SPDX-License-Identifier: GPL-2.0-only

static struct regmap map;
static struct tfa987x_priv p;
static const unsigned int media[] = { 1, 0, 6, 0, 0, 0 };
static const unsigned int receiver[] = { 0, 1, 13, 3, 0, 0 };
static bool audible(void)
{
	return (map.values[0] & 9) == 8;
}
static void reset(void)
{
	memset(&map, 0, sizeof(map));
	map.values[0] = 0x11;
	map.values[2] = 0x25c8;
	map.values[0x23] = 0x1019;
	map.values[0x61] = 0x198;
	map.values[0x62] = 0x2040;
	map.values[0x64] = 0x40;
	p = (struct tfa987x_priv){ .regmap = &map,
				   .enabled = true,
				   .muted = true };
	operations = fail_at = lost_at = 0;
	stuck = false;
}
static int profile(const unsigned int *values)
{
	for (unsigned int i = 0; i < ARRAY_SIZE(tfa9874_fields); i++) {
		int ret = tfa9874_field_write(&p, i, values[i]);
		if (ret < 0)
			return ret;
	}
	return 0;
}
static void start(void)
{
	p.powered = true;
	assert(!tfa9874_apply_power(&p) && !audible());
	p.muted = false;
	assert(!tfa9874_apply_power(&p) && audible());
}
int main(void)
{
	/* Probe leaves PWDN clear before MANSCONF; reconcile before registration. */
	reset();
	map.values[0] &= ~BIT(0);
	assert(!tfa9874_apply_power(&p));
	assert((map.values[0] & 9) == 1 && !p.powered && p.muted);
	reset();
	struct regmap original = map;
	start();
	assert(tfa9874_field_write(&p, 0, 0) == -EBUSY);
	assert(tfa9874_set_enabled(&p, false) == 1 && !audible());
	int before = operations;
	assert(tfa9874_field_write(&p, 6, 0) == -EINVAL &&
	       operations == before);
	assert(tfa9874_field_write(&p, 0, 2) == -EINVAL &&
	       operations == before);
	assert(!profile(receiver));
	for (unsigned int i = 0; i < ARRAY_SIZE(tfa9874_fields); i++) {
		const struct tfa9874_field *f = &tfa9874_fields[i];
		unsigned int mask = f->max << f->shift;
		assert(((map.values[f->reg] >> f->shift) & f->max) ==
		       receiver[i]);
		if (f->reg)
			assert((map.values[f->reg] & ~mask) ==
			       (original.values[f->reg] & ~mask));
	}
	p.muted = true;
	assert(!tfa9874_apply_power(&p) && !audible());
	p.muted = false;
	assert(!tfa9874_apply_power(&p) && !audible());
	p.powered = false;
	assert(!tfa9874_apply_power(&p) && !audible());
	p.powered = true;
	assert(!tfa9874_apply_power(&p) && !audible());
	assert(tfa9874_set_enabled(&p, true) == 1 && audible());
	assert(tfa9874_set_enabled(&p, false) == 1);
	assert(!profile(media));
	for (unsigned int i = 0; i < ARRAY_SIZE(tfa9874_fields); i++) {
		unsigned int reg = tfa9874_fields[i].reg;
		assert(map.values[reg] == original.values[reg]);
	}
	assert(tfa9874_set_enabled(&p, true) == 1 && audible());
	p.muted = true;
	assert(!tfa9874_apply_power(&p) && !audible());
	/* Each field's read/write/readback boundary, including applied/lost reply. */
	for (unsigned int field = 0; field < 6; field++)
		for (int op = 1; op <= 5; op++) {
			reset();
			assert(tfa9874_set_enabled(&p, false) == 1);
			fail_at = operations + op;
			assert(tfa9874_field_write(&p, field, receiver[field]) <
			       0);
			assert(!audible() &&
			       p.invalid_fields == TFA9874_CONFIG_FIELDS);
			assert(tfa9874_set_enabled(&p, true) == -EIO);
			fail_at = 0;
			assert(!profile(receiver));
			assert(!p.invalid_fields);
			p.powered = true;
			p.muted = false;
			assert(tfa9874_set_enabled(&p, true) == 1 && audible());
		}
	for (unsigned int field = 0; field < 6; field++) {
		reset();
		assert(tfa9874_set_enabled(&p, false) == 1);
		lost_at = operations + 4;
		assert(tfa9874_field_write(&p, field, receiver[field]) ==
		       -ETIMEDOUT);
		assert(!audible() && p.invalid_fields == TFA9874_CONFIG_FIELDS);
		lost_at = 0;
		assert(!profile(media));
		assert(!p.invalid_fields);
	}
	/* A busy shutdown never permits profile programming or power-up. */
	reset();
	start();
	stuck = true;
	assert(tfa9874_set_enabled(&p, false) == -ETIMEDOUT && !audible());
	before = map.values[2];
	assert(tfa9874_field_write(&p, 1, 1) == -ETIMEDOUT);
	assert(map.values[2] == (unsigned)before &&
	       tfa9874_set_enabled(&p, true) == -EIO);
	stuck = false;
	assert(tfa9874_set_enabled(&p, false) == 0);
	assert(!profile(media) && tfa9874_set_enabled(&p, true) == 1 &&
	       audible());
	/* Failed power-up, including lost reply, is latched off until disabled. */
	for (int lost = 0; lost < 2; lost++) {
		reset();
		p.powered = true;
		p.muted = false;
		if (lost)
			lost_at = 1;
		else
			fail_at = 1;
		assert(tfa9874_apply_power(&p) < 0);
		assert(!p.enabled && p.power_fault && !audible());
		assert(tfa9874_set_enabled(&p, true) == -EIO);
		lost_at = fail_at = 0;
		assert(tfa9874_set_enabled(&p, false) == 0);
		assert(tfa9874_set_enabled(&p, true) == 1 && audible());
	}
	/* Actual ALSA callbacks validate signed values, inversion and locking. */
	reset();
	struct snd_soc_component component = { .priv = &p };
	struct snd_kcontrol control = { .component = &component };
	struct snd_ctl_elem_value value = { 0 };
	value.value.integer.value[0] = -1;
	assert(tfa9874_enable_put(&control, &value) == -EINVAL);
	value.value.integer.value[0] = 2;
	assert(tfa9874_enable_put(&control, &value) == -EINVAL);
	value.value.integer.value[0] = 0;
	assert(tfa9874_enable_put(&control, &value) == 1);
	assert(!tfa9874_enable_get(&control, &value) &&
	       !value.value.integer.value[0]);
	struct soc_mixer_control mixer = {
		.reg = TFA987X_TDM_CFG8, .shift = 6, .max = 15, .invert = 1
	};
	control.private_value = (unsigned long)&mixer;
	value.value.integer.value[0] = -1;
	assert(tfa9874_field_put(&control, &value) == -EINVAL);
	value.value.integer.value[0] = 16;
	assert(tfa9874_field_put(&control, &value) == -EINVAL);
	value.value.integer.value[0] = 2;
	assert(tfa9874_field_put(&control, &value) == 1);
	assert(((map.values[0x61] >> 6) & 15) == 13);
	assert(!tfa9874_field_get(&control, &value) &&
	       value.value.integer.value[0] == 2);
	struct snd_soc_dapm_widget widget = { .dapm = &component };
	p.muted = false;
	assert(!tfa9874_power_event(&widget, NULL, SND_SOC_DAPM_PRE_PMU) && !audible());
	value.value.integer.value[0] = 1;
	assert(tfa9874_enable_put(&control, &value) == 1 && audible());
	assert(!tfa9874_power_event(&widget, NULL, SND_SOC_DAPM_POST_PMD) && !audible());
	assert(!p.lock.locked);
	puts("PASS: receiver/media mask preservation, mute/DAPM interleavings, field/power failures and lost replies, shutdown timeout");
}
