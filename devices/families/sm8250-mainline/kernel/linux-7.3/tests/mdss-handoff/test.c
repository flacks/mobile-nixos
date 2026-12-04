#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct device_node { bool enabled; };
struct driver { int id; };
struct device {
	struct device_node *of_node;
	struct driver *driver;
	struct device *parent;
	void *data;
	int usage, gets, puts, off;
	bool active;
};
struct platform_device { struct device dev; };
struct work_struct { void (*fn)(struct work_struct *); };
enum { IDLE, PENDING, RUNNING };
struct delayed_work { struct work_struct work; int state; };
struct msm_mdss {
	struct device *dev;
	struct delayed_work handoff_timeout;
	struct { void *domain; } irq_controller;
};
struct dpu_kms { struct platform_device *pdev; };
struct dpu_intf_cfg { int type; };
struct dpu_hw_intf { struct dpu_intf_cfg *cap; };
struct dpu_encoder_phys {
	struct dpu_kms *dpu_kms;
	struct dpu_hw_intf *hw_intf;
	void *hw_pp, *parent;
	int split_role, pending_kickoff_cnt, pending_ctlstart_cnt;
	int irq[1];
};
static struct { struct driver driver; } mdss_platform_driver;
static struct driver foreign_driver;
static struct device_node mdss_node, chosen;
static struct device_node *of_chosen = &chosen;
static struct platform_device firmware;
static bool msm_handoff_preserve, board, target, fbnode, registered;
static int node_refs, dev_refs, armed, frame, expired, frame_callbacks;
static bool race_kickoff, race_expiry;
enum { ENC_ROLE_SOLO, ENC_ROLE_MASTER };
enum { INTR_IDX_CTL_START, INTF_DSI, INTF_DP, DPU_ENCODER_FRAME_EVENT_DONE };
typedef unsigned int u32;

#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define to_delayed_work(p) container_of(p, struct delayed_work, work)
#define INIT_DELAYED_WORK(w, f) ((w)->work.fn = (f))
#define msecs_to_jiffies(ms) (ms)
#define dev_get_drvdata(d) ((d)->data)
#define to_platform_device(d) container_of(d, struct platform_device, dev)
#define dev_info(dev, msg) do { (void)(dev); log_marker(msg); } while (0)
#define platform_get_irq(p, i) ((void)(p), (i))
#define irq_domain_remove(d) ((void)(d))
#define irq_set_chained_handler_and_data(i, h, d) ((void)(i), (void)(h), (void)(d))
#define DPU_ATRACE_BEGIN(s) ((void)0)
#define DPU_ATRACE_END(s) ((void)0)
#define wake_up_all(wq) ((void)0)
#define trace_dpu_enc_phys_cmd_pp_tx_done(...) ((void)0)
#define atomic_read(n) (*(n))
#define atomic_read_acquire(n) (*(n))
#define spin_lock_irqsave(l, f) ((f) = 0)
#define spin_unlock_irqrestore(l, f) ((void)(f))

static void log_marker(const char *s)
{
	if (!strcmp(s, "handoff: holding MDSS until first DSI frame\n")) armed++;
	else if (!strcmp(s, "handoff: released MDSS on first DSI frame\n")) frame++;
	else if (!strcmp(s, "handoff: released MDSS on timeout\n")) expired++;
	else assert(0);
}
static bool of_machine_is_compatible(const char *name)
{ return board && !strcmp(name, "oneplus,instantnoodle"); }
static bool of_device_is_compatible(struct device_node *n, const char *name)
{ return target && n == &mdss_node && !strcmp(name, "qcom,sm8250-mdss"); }
static struct device_node *of_get_compatible_child(struct device_node *n, const char *name)
{
	assert(n == of_chosen && !strcmp(name, "simple-framebuffer"));
	if (!fbnode) return NULL;
	node_refs++;
	return n;
}
static bool of_device_is_available(struct device_node *n) { return n && n->enabled; }
static void of_node_put(struct device_node *n) { if (n) node_refs--; }
static struct platform_device *of_find_device_by_node(struct device_node *n)
{
	assert(n == &chosen);
	if (!registered) return NULL;
	dev_refs++;
	return &firmware;
}
static void put_device(struct device *d) { assert(d == &firmware.dev); dev_refs--; }
static void pm_runtime_get_noresume(struct device *d) { d->gets++; d->usage++; }
static void pm_runtime_put_noidle(struct device *d) { assert(d->usage > 0); d->puts++; d->usage--; }
static void pm_runtime_put(struct device *d)
{
	pm_runtime_put_noidle(d);
	if (!d->usage && d->active) { d->active = false; d->off++; }
}
static void pm_runtime_suspend(struct device *d)
{ assert(!d->usage); if (d->active) { d->active = false; d->off++; } }
static void pm_runtime_disable(struct device *d) { assert(!d->active && !d->usage); }
static void schedule_delayed_work(struct delayed_work *w, int delay)
{ assert(w->state == IDLE && delay == 60000); w->state = PENDING; }
static bool delayed_work_pending(struct delayed_work *w) { return w->state == PENDING; }
static void fire(struct delayed_work *w)
{ assert(w->state != IDLE); w->state = IDLE; w->work.fn(&w->work); }
static bool cancel_delayed_work(struct delayed_work *w)
{
	if (race_expiry) { race_expiry = false; fire(w); }
	if (w->state != PENDING) return false;
	w->state = IDLE;
	return true;
}
static bool cancel_delayed_work_sync(struct delayed_work *w)
{
	if (w->state == RUNNING) { fire(w); return false; }
	return cancel_delayed_work(w);
}
static bool atomic_add_unless(int *counter, int delta, int limit)
{
	if (*counter == limit) return false;
	*counter += delta;
	return true;
}
static void dpu_encoder_frame_done_callback(void *parent, struct dpu_encoder_phys *p, u32 e)
{
	(void)parent;
	assert(e == DPU_ENCODER_FRAME_EVENT_DONE);
	frame_callbacks++;
	if (race_kickoff) {
		/* A stale IRQ was delivered just before a different CPU armed and started KMS. */
		race_kickoff = false;
		p->pending_kickoff_cnt = 1;
		p->pending_ctlstart_cnt = 0;
	}
}

/* INSERT DRIVER FUNCTIONS */

int main(void)
{
	for (int i = 0; i < 14; i++) {
		struct platform_device parent = { .dev = { .driver = &mdss_platform_driver.driver,
							    .of_node = &mdss_node } };
		struct device *d = &parent.dev;
		struct platform_device child = { .dev.parent = d };
		struct msm_mdss m = { .dev = d };
		struct dpu_kms kms = { .pdev = &child };
		struct dpu_intf_cfg cap = { .type = INTF_DSI };
		struct dpu_hw_intf intf = { .cap = &cap };
		struct dpu_encoder_phys enc = { .dpu_kms = &kms, .hw_intf = &intf,
						.hw_pp = &enc, .irq = { 1 }, .split_role = ENC_ROLE_SOLO };
		d->data = &m;
		armed = frame = expired = frame_callbacks = 0;
		msm_handoff_preserve = i != 0;
		board = i != 1;
		target = i != 2;
		fbnode = i != 3;
		chosen.enabled = i != 4;
		registered = i != 5;
		msm_mdss_start_handoff_vote(&m);
		assert(!node_refs && !dev_refs && !d->active);
		if (i < 6) {
			assert(!d->gets && !armed);
			enc.pending_kickoff_cnt = 1;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
			msm_mdss_destroy(&m);
			assert(!frame && !expired && !d->puts);
			continue;
		}
		assert(armed == 1 && d->gets == 1 && d->usage == 1);
		for (int j = 0; j < 5; j++) {
			d->usage++; d->active = true;
			pm_runtime_put(d);
			assert(d->active && !d->off);
		}
		/* Firmware PP without any Linux kickoff, then PP before acknowledged START. */
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		enc.pending_kickoff_cnt = enc.pending_ctlstart_cnt = 1;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		assert(!enc.pending_kickoff_cnt && !frame);
		race_kickoff = true;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		assert(!race_kickoff && !frame);
		enc.split_role = ENC_ROLE_MASTER;
		enc.pending_kickoff_cnt = 1;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		enc.split_role = ENC_ROLE_SOLO;
		cap.type = INTF_DP;
		enc.pending_kickoff_cnt = 1;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		cap.type = INTF_DSI;
		enc.irq[0] = 0;
		enc.pending_kickoff_cnt = 1;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		enc.irq[0] = 1;
		assert(!frame && !expired && d->usage == 1);
		/* Foreign parent can have completely unrelated driver-private data. */
		child.dev.parent = NULL;
		enc.pending_kickoff_cnt = 1;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		struct device foreign = { .driver = &foreign_driver, .data = (void *)1 };
		child.dev.parent = &foreign;
		enc.pending_kickoff_cnt = 1;
		dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		child.dev.parent = d;
		if (i == 6) { /* native owner keeps the output active when ownership changes */
			d->usage++;
			enc.pending_kickoff_cnt = 1;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
			assert(frame == 1 && !expired && d->active && d->usage == 1);
			pm_runtime_put(d);
		} else if (i == 7) { /* watchdog already won */
			fire(&m.handoff_timeout);
		} else if (i == 8) { /* after lookup, before IRQ can cancel */
			race_expiry = true;
			enc.pending_kickoff_cnt = 1;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		} else if (i == 9) { /* parent removal joins an executing timeout */
			m.handoff_timeout.state = RUNNING;
		} else if (i == 10) { /* pending watchdog on removal or parent probe failure */
			assert(m.handoff_timeout.state == PENDING);
		} else if (i == 11) { /* late display with an absent CTL_START acknowledgement */
			enc.pending_kickoff_cnt = enc.pending_ctlstart_cnt = 1;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
			fire(&m.handoff_timeout);
		} else if (i == 12) { /* qualifying completion after two unrelated IRQs */
			enc.pending_kickoff_cnt = 2;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		} else { /* IRQ while watchdog already executing */
			m.handoff_timeout.state = RUNNING;
			enc.pending_kickoff_cnt = 1;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
			assert(!frame); fire(&m.handoff_timeout);
		}
		if (i != 9 && i != 10) {
			enc.pending_kickoff_cnt = 1;
			dpu_encoder_phys_cmd_pp_tx_done_irq(&enc);
		}
		msm_mdss_destroy(&m);
		assert(d->usage == 0 && !d->active && d->off == 1);
		assert(d->puts == (6 + (i == 6)));
		assert(frame == (i == 6 || i == 12));
		assert(expired == (i == 7 || i == 8 || i == 9 || i == 11 || i == 13));
		assert(frame_callbacks >= 8 && m.handoff_timeout.state == IDLE);
	}
	puts("PASS: firmware ownership, qualified command-mode TX, timeout races, native PM, removal and rebind");
}
