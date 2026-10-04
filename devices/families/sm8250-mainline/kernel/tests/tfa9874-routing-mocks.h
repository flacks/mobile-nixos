// SPDX-License-Identifier: GPL-2.0-only

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define BIT(x) (1U << (x))
#define GENMASK(h, l) (((~0U) << (l)) & ((~0U) >> (31 - (h))))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
struct mutex {
	bool locked;
};
static void mutex_lock(struct mutex *m)
{
	assert(!m->locked);
	m->locked = true;
}
static void mutex_unlock(struct mutex *m)
{
	assert(m->locked);
	m->locked = false;
}
struct snd_soc_component {
	void *priv;
};
struct snd_kcontrol {
	struct snd_soc_component *component;
	unsigned long private_value;
};
struct snd_ctl_elem_value {
	struct {
		struct {
			long value[2];
		} integer;
	} value;
};
struct soc_mixer_control {
	unsigned int reg, shift, max, invert;
};
struct snd_soc_dapm_widget {
	struct snd_soc_component *dapm;
};
#define snd_kcontrol_chip(c) ((c)->component)
#define snd_soc_component_get_drvdata(c) ((c)->priv)
#define snd_soc_dapm_to_component(c) (c)
#define SND_SOC_DAPM_PRE_PMU 1
#define SND_SOC_DAPM_POST_PMU 2
#define SND_SOC_DAPM_POST_PMD 8
#define SND_SOC_DAPM_EVENT_ON(e) ((e) & (SND_SOC_DAPM_PRE_PMU | SND_SOC_DAPM_POST_PMU))

struct regmap {
	unsigned int values[256];
};
static int operations, fail_at, lost_at;
static bool stuck;
static int regmap_read(struct regmap *m, unsigned int r, unsigned int *v)
{
	if (++operations == fail_at)
		return -EIO;
	*v = m->values[r];
	return 0;
}
static int regmap_update_bits(struct regmap *m, unsigned int r,
			      unsigned int mask, unsigned int v)
{
	if (++operations == fail_at)
		return -EIO;
	m->values[r] = (m->values[r] & ~mask) | (v & mask);
	if (r == 0 && !stuck)
		m->values[0x11] = (m->values[r] & BIT(0)) ? 0 :
							    (BIT(7) | BIT(13));
	return operations == lost_at ? -ETIMEDOUT : 0;
}
#define regmap_read_poll_timeout(m, r, v, condition, delay, timeout) \
	({                                                           \
		int ret = regmap_read(m, r, &v);                     \
		ret ?: ((condition) ? 0 : -ETIMEDOUT);               \
	})
