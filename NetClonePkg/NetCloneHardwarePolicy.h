/** @file
 * Safety policy for native UEFI disk restore on real computers.
 *
 * The optional direct PCI/MMIO NVMe engine resets the controller, which may
 * still be owned by firmware BlockIo drivers. It has NOT been validated on
 * physical hardware and must not be enabled in release builds.
 *
 * Always use the existing UEFI BlockIo/BlockIo2 protocols instead.
 * A future direct-controller implementation must negotiate exclusive
 * ownership and pass hardware-specific qualification before activation.
 */
#ifndef NETCLONE_HARDWARE_POLICY_H
#define NETCLONE_HARDWARE_POLICY_H

#define NETCLONE_ALLOW_DIRECT_NVME_MMIO 0u
/* Gated at compile-time AND explicitly selected by the UEFI operator.
 * The pipeline has one in-flight DMA-owned buffer and two independent receive
 * buffers. It cannot silently activate on a physical disk. */
#define NETCLONE_ALLOW_BLOCKIO2_PIPELINE 1u

#endif /* NETCLONE_HARDWARE_POLICY_H */
