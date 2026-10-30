# Operational retained-controller recovery

Author: Jean Lucas <jean@4ray.co>.

Work in progress toward same-boot embedded SDX55 recovery. The recovery.patch
applies after the accepted retained-controller diagnostic patch. The original
diagnostic remains separate and is never promoted to normal transport.

The first source slice provides a generation/retirement policy contract. It
does not enable recovery, produce a hardware fence, or change a running modem.
TRANSPORT_READY does not assert DATA, IMS, SMS, voice or location readiness.
Those consumers must qualify the same generation separately.

The hardware owner must produce every quiescence and retirement fact from its
actual operations. A phase assignment, caller-supplied flag, model result or
GPIO value alone cannot authorize DMA-buffer release. Submitted coherent,
streaming and zero-copy buffers and their owners survive ambiguous operations.
The complete controller/client integration and its proof are still required.

Run python3 -B test.py SOURCE --workdir OUTPUT on reconstructed source.
Use --sanitize for fatal ASan/UBSan. This compiles the actual kernel policy
with host type/export compatibility headers. Synthetic proof inputs test policy
rejection; they do not qualify physical reset, DMA retirement or modem recovery.
