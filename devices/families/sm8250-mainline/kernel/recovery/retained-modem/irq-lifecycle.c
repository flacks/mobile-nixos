/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
struct mutex { int depth; };
static void mutex_lock(struct mutex *m) { REQUIRE(m->depth++ == 0); }
static void mutex_unlock(struct mutex *m) { REQUIRE(--m->depth == 0); }
struct mhi_recovery_runtime { struct mutex irq_lock; bool irqs_enabled, blocked; };
struct mhi_event { bool offload_ev; unsigned int irq; int task; };
struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct mhi_event *mhi_event;
	unsigned int total_ev_rings;
	int *irq;
};
static int depths[4], enabled, disabled, killed;
static bool mhi_recovery_blocked(struct mhi_controller *c) { return c->recovery->blocked; }
static void enable_irq(int irq) { REQUIRE(depths[irq] > 0); depths[irq]--; enabled++; }
static void disable_irq(int irq) { depths[irq]++; disabled++; }
static void tasklet_kill(int *task) { (void)task; REQUIRE(depths[0] > 0); killed++; }

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = {0};
	struct mhi_event ev[3] = { { .irq = 1 }, { .irq = 2 }, { .irq = 3 } };
	int irqs[4] = {0, 1, 2, 3};
	struct mhi_controller c = { .recovery = &r, .mhi_event = ev,
		.total_ev_rings = 3, .irq = irqs };
	int handlers = 4, cycles = 1;
	REQUIRE(argc == 2);
	if (!strcmp(argv[1], "shared"))
		for (int i = 0; i < 3; i++) ev[i].irq = 0;
	else if (!strcmp(argv[1], "offload")) { ev[1].offload_ev = true; handlers--; }
	else if (!strcmp(argv[1], "three-cycles")) cycles = 3;
	else REQUIRE(!strcmp(argv[1], "distinct") || !strcmp(argv[1], "double-enable") ||
		!strcmp(argv[1], "quiesce-before-start") || !strcmp(argv[1], "blocked-start"));
	depths[0]++;
	for (int i = 0; i < 3; i++) if (!ev[i].offload_ev) depths[ev[i].irq]++;
	if (!strcmp(argv[1], "blocked-start")) {
		r.blocked = true;
		REQUIRE(mhi_recovery_irq_enable(&c) == -ESHUTDOWN);
		REQUIRE(enabled == 0 && disabled == 0);
	} else if (!strcmp(argv[1], "quiesce-before-start")) {
		r.blocked = true;
		REQUIRE(!mhi_recovery_irq_quiesce(&c));
		REQUIRE(disabled == 0 && killed == 3);
	} else {
		for (int n = 0; n < cycles; n++) {
			r.blocked = false;
			REQUIRE(!mhi_recovery_irq_enable(&c));
			for (int i = 0; i < 4; i++) REQUIRE(depths[i] == 0);
			if (!strcmp(argv[1], "double-enable"))
				REQUIRE(mhi_recovery_irq_enable(&c) == -EALREADY);
			REQUIRE(mhi_recovery_irq_quiesce(&c) == -EPERM);
			r.blocked = true;
			REQUIRE(!mhi_recovery_irq_quiesce(&c));
			REQUIRE(!r.irqs_enabled);
			REQUIRE(!mhi_recovery_irq_quiesce(&c));
		}
		REQUIRE(enabled == handlers * cycles && disabled == handlers * cycles);
		REQUIRE(killed == (handlers - 1) * cycles * 2);
	}
	REQUIRE(r.irq_lock.depth == 0);
	printf("PASS: actual handler IRQ lifecycle %s\n", argv[1]);
	return 0;
}
