"""Compile the patched driver's ownership and IRQ paths against a small host PM fixture."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    start = next(i for i, line in enumerate(source.splitlines(True))
                 if line.startswith(("static ", "void ", "struct ")) and name + "(" in line)
    lines = source.splitlines(True)[start:]
    return "".join(lines[:lines.index("}\n") + 1])


root = Path(sys.argv[1])
prefix = Path("drivers/gpu/drm/msm")
files = [prefix / name for name in
         ("msm_mdss.c", "msm_drv.h", "disp/dpu1/dpu_encoder_phys_cmd.c")]
mdss, header, command = [(root / name).read_text() for name in files]
assert "void msm_mdss_dsi_frame_done(struct device *dev);" in header
probe = function(mdss, "mdss_probe")
assert (probe.index("platform_set_drvdata(pdev, mdss)") <
        probe.index("msm_mdss_start_handoff_vote(mdss)") < probe.index("of_platform_populate("))
assert "msm_mdss_destroy(mdss)" in probe[probe.index("of_platform_populate("):]
remove = function(mdss, "mdss_remove")
assert remove.index("of_platform_depopulate(") < remove.index("msm_mdss_destroy(")
destroy = function(mdss, "msm_mdss_destroy")
assert destroy.index("cancel_delayed_work_sync(") < destroy.index("pm_runtime_suspend(")
assert destroy.index("pm_runtime_suspend(") < destroy.index("pm_runtime_disable(")
assert mdss.count("pm_runtime_get_noresume(") == 1
assert command.count("msm_mdss_dsi_frame_done(") == 1
done = function(command, "dpu_encoder_phys_cmd_pp_tx_done_irq")
assert (done.index("atomic_read_acquire(&phys_enc->pending_kickoff_cnt)") <
        done.index("atomic_read(&phys_enc->pending_ctlstart_cnt)") <
        done.index("dpu_encoder_frame_done_callback(") < done.index("spin_lock_irqsave"))
assert "if (!phys_enc->hw_intf)" in function(command, "dpu_encoder_phys_cmd_init")

# Check the producers of the real counters/IRQ that the callback consumes.
drivers = root / prefix / "disp/dpu1"
enc = (drivers / "dpu_encoder.c").read_text()
phys = (drivers / "dpu_encoder_phys.h").read_text()
irq = (drivers / "dpu_hw_interrupts.c").read_text()
flush = function(enc, "_dpu_encoder_trigger_flush")
assert flush.index("dpu_encoder_phys_inc_pending(phys)") < flush.index("ctl->ops.trigger_flush(ctl)")
kick = function(enc, "_dpu_encoder_kickoff_phys")
assert (kick.index("spin_lock_irqsave") < kick.index("_dpu_encoder_trigger_flush(") <
        kick.index("_dpu_encoder_trigger_start(") < kick.index("spin_unlock_irqrestore"))
count = function(phys, "dpu_encoder_phys_inc_pending")
assert count.index("pending_ctlstart_cnt") < count.index("pending_kickoff_cnt")
assert "atomic_add_unless(&phys_enc->pending_ctlstart_cnt, -1, 0)" in function(
    command, "dpu_encoder_phys_cmd_ctl_start_irq")
register = function(irq, "dpu_hw_intr_enable_irq_locked")
assert register.index("reg->clr_off") < register.index("reg->en_off, cache_irq_mask")
assert "phys_enc->irq[INTR_IDX_PINGPONG]," in function(command, "dpu_encoder_phys_cmd_irq_enable")
assert "msm_mdss_" not in function(command, "_dpu_encoder_phys_cmd_handle_ppdone_timeout")

actual = "\n".join(function(mdss, name) for name in
                   ("msm_mdss_handoff_timeout", "msm_mdss_start_handoff_vote",
                    "msm_mdss_destroy", "msm_mdss_dsi_frame_done"))
actual += function(command, "dpu_encoder_phys_cmd_pp_tx_done_irq")
harness = (Path(__file__).parent / "test.c").read_text()
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "test"
    subprocess.run([os.environ.get("HOST_CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-xc", "-", "-o", str(exe)],
                   input=harness.replace("/* INSERT DRIVER FUNCTIONS */", actual),
                   text=True, check=True)
    subprocess.run([exe], check=True)
for path in files:
    print(f"{hashlib.sha256((root / path).read_bytes()).hexdigest()}  {path}")
