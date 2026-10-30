# Operational retained-controller recovery

Author: Jean Lucas <jean@4ray.co>.

Work in progress toward same-boot embedded SDX55 recovery. The recovery.patch
applies after the accepted retained-controller diagnostic patch. The original
diagnostic remains separate and is never promoted to normal transport.

The source currently provides a generation/retirement policy contract and
checked QCOM ownership admission/return. It does not enable runtime recovery,
produce the complete MHI retirement witness, or change a running modem.
TRANSPORT_READY does not assert DATA, IMS, SMS, voice or location readiness.
Those consumers must qualify the same generation separately.

The hardware owner must produce every quiescence and retirement fact from its
actual operations. A phase assignment, caller-supplied flag, model result or
GPIO value alone cannot authorize DMA-buffer release. Submitted coherent,
streaming and zero-copy buffers and their owners survive ambiguous operations.
The complete controller/client integration and its proof are still required.

Device-facing MMIO/IRQ quiescence precedes reset. After the physical DMA fence,
an old serialized buffer owner may finish its synchronous cleanup. Global
process draining is still required before shared context destruction. Waiting
for a cleanup worker before establishing the fence it needs would deadlock.
The QCOM path retains the original group/domain/device/task users, invokes
effect consumption at the reset boundary, and returns configuration ownership
only with MASTER still clear. Legacy diagnostic ownership cannot use that return.

Run python3 -B test.py SOURCE --workdir OUTPUT on reconstructed source.
Use --sanitize for fatal ASan/UBSan. This compiles the actual kernel policy
with host type/export compatibility headers. Synthetic proof inputs test policy
rejection; they do not qualify physical reset, DMA retirement or modem recovery.
Select --suite buffer for the distinct buffer/context gates. The separate
test-controller.py compiles actual QCOM admission/return bodies with a synthetic
controller-cycle peer; that peer is not physical qualification.
