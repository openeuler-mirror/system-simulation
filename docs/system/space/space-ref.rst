Heterogeneous Digital Satellite Reference Platform (``space-ref``)
==================================================================

The ``space-ref`` machine is a heterogeneous reference platform built into the
combined ``qemu-system`` binary when both ``aarch64-softmmu`` and
``riscv64-softmmu`` targets are enabled. It emulates an ARM64 flight-computer
domain and a RISC-V 64 payload domain running concurrently on a shared system
bus. Only the ``tcg`` accelerator is supported; hardware virtualization
accelerators such as KVM and HVF are disabled.

Supported devices
-----------------

The ``space-ref`` machine provides the following hardware blocks:

Architecture-private devices:

* 8 ARM64 CPUs in cluster 0 (``cpu-index`` 0..7, default ``cortex-a53-arm-cpu``,
  EL2 virtualization and EL3 Security Extensions enabled by default for
  TF-A / Xen + Linux + Zephyr stacks)
* ARM GICv3 interrupt controller (Distributor and 8 Redistributors, Security
  Extensions and virtualization maintenance interrupts enabled)
* 16 MiB ARM64 Secure-only RAM at ``0x0e000000`` (present when ``secure=on``)
* 4 RISC-V 64 harts in cluster 1 (``cpu-index`` 8..11, ``mhartid`` 0..3,
  default ``rv64-riscv-cpu``, suitable for Linux SMP or Zephyr SMP)
* RISC-V ACLINT (MSWI and MTIMER at 10 MHz for harts 0..3)
* SiFive PLIC (31 external interrupt sources, M/S contexts for harts 0..3)

Shared 1:1 system-bus devices (visible to both ARM64 and RISC-V 64):

* Shared 64 KiB BootROM (``0x00000000``: ARM64 reset entry; ``0x00001000``:
  RISC-V 64 default reset entry)
* Unified shared DRAM (controlled by ``-m``, default 1 GiB)
* 2 CFI parallel NOR flash devices (``pflash0`` 64 MiB at ``0x20000000``,
  ``pflash1`` 32 MiB at ``0x24000000``)
* 4 ARM PL011 UARTs (``serial0``..``serial3``, 4 KiB page-aligned each)
* 4 NS16550A UARTs (``serial4``..``serial7``, 4 KiB page-aligned each)
* 1 SBSA Generic Watchdog (62.5 MHz)
* 4 ``virtio-mmio`` transports (DMA targets shared DRAM)
* 1 Google Goldfish RTC
* 1 ARM SSE Message Handling Unit (MHU) bidirectional doorbell

Memory map
----------

Shared devices and DRAM are placed directly on the shared system bus. Each CPU
domain overlays only its architecture-private blocks onto that shared view,
with no overlapping addresses across the map:

.. list-table::
   :header-rows: 1
   :widths: 28 16 14 18 24

   * - Region
     - Base address
     - Size
     - Visibility
     - Description
   * - ``SPACE_REF_BOOTROM``
     - ``0x00000000``
     - 64 KiB
     - Shared
     - Shared BootROM (``+0x0`` ARM64 entry, ``+0x1000`` RISC-V entry)
   * - ``SPACE_REF_RISCV_CLINT``
     - ``0x02000000``
     - 64 KiB
     - RISC-V private
     - ACLINT SWI (``+0x0``) and MTIMER (``+0x4000``)
   * - ``SPACE_REF_ARM_GIC_DIST``
     - ``0x08000000``
     - 64 KiB
     - ARM64 private
     - GICv3 Distributor
   * - ``SPACE_REF_ARM_GIC_REDIST``
     - ``0x080a0000``
     - 1 MiB
     - ARM64 private
     - GICv3 Redistributors (8 x 128 KiB)
   * - ``SPACE_REF_PL011``
     - ``0x09000000``
     - 4 x 4 KiB
     - Shared
     - 4 PL011 UARTs (``serial0``..``serial3``)
   * - ``SPACE_REF_WDT_REFRESH``
     - ``0x09010000``
     - 4 KiB
     - Shared
     - SBSA GWDT refresh frame
   * - ``SPACE_REF_WDT_CONTROL``
     - ``0x09011000``
     - 4 KiB
     - Shared
     - SBSA GWDT control frame
   * - ``SPACE_REF_VIRTIO``
     - ``0x0a000000``
     - 4 x 512 B
     - Shared
     - 4 ``virtio-mmio`` transports
   * - ``SPACE_REF_RTC``
     - ``0x0b000000``
     - 4 KiB
     - Shared
     - Goldfish RTC
   * - ``SPACE_REF_MHU``
     - ``0x0b010000``
     - 4 KiB
     - Shared
     - ARM SSE MHU doorbell
   * - ``SPACE_REF_RISCV_PLIC``
     - ``0x0c000000``
     - 6 MiB
     - RISC-V private
     - SiFive PLIC
   * - ``SPACE_REF_ARM_SECURE_MEM``
     - ``0x0e000000``
     - 16 MiB
     - ARM64 Secure
     - Secure-only RAM (when ``secure=on``)
   * - ``SPACE_REF_NS16550``
     - ``0x10000000``
     - 4 x 4 KiB
     - Shared
     - 4 NS16550A UARTs (``serial4``..``serial7``)
   * - ``SPACE_REF_FLASH0``
     - ``0x20000000``
     - 64 MiB
     - Shared
     - ``pflash0``
   * - ``SPACE_REF_FLASH1``
     - ``0x24000000``
     - 32 MiB
     - Shared
     - ``pflash1``
   * - ``SPACE_REF_DRAM``
     - ``0x40000000``
     - ``-m`` (1 GiB default)
     - Shared + DMA
     - Unified DRAM partitioned by guest software / DTBs

Interrupt assignment
--------------------

Shared peripheral interrupts are split to both the ARM64 GICv3 (as 0-based SPI
numbers, ``INTID = irq + 32``) and the RISC-V 64 PLIC (as 1-based source IDs)
using identical interrupt numbers:

.. list-table::
   :header-rows: 1
   :widths: 12 28 60

   * - IRQ
     - Device
     - Routing
   * - 1..4
     - PL011 UART 0..3
     - Split to GIC SPI 1..4 and PLIC source 1..4
   * - 5..8
     - NS16550A UART 0..3
     - Split to GIC SPI 5..8 and PLIC source 5..8
   * - 9
     - Goldfish RTC
     - Split to GIC SPI 9 and PLIC source 9
   * - 10
     - SBSA GWDT (WS0)
     - Split to GIC SPI 10 and PLIC source 10
   * - 11
     - ARM SSE MHU
     - ``cpu0irq`` to GIC SPI 11, ``cpu1irq`` to PLIC source 11
   * - 16..19
     - ``virtio-mmio`` 0..3
     - Each transport split to GIC SPI 16..19 and PLIC source 16..19

Inter-domain AMP communication
------------------------------

The ARM64 domain and the RISC-V 64 domain operate as a heterogeneous AMP
system: each domain runs its own operating system and communicates across
domains using a **shared-memory data plane** paired with a **bidirectional
hardware doorbell** (ARM SSE-200 MHU).

Shared memory data plane
^^^^^^^^^^^^^^^^^^^^^^^^

Both domains share the unified DRAM at ``0x40000000`` at identical 1:1
physical addresses. Reserve a common non-overlapping ``reserved-memory`` window
in both device trees (for example, ``0x7f000000`` -- ``0x7fffffff``, 16 MiB)
to host OpenAMP / RPMsg vrings, message buffers, or shared telemetry tables.
Both sides should map the IPC window as non-cacheable (or apply explicit cache
maintenance and memory barriers) before raising a doorbell interrupt.

Hardware doorbell (ARM SSE MHU)
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The ``SPACE_REF_MHU`` device at ``0x0b010000`` (4 KiB) is a pure MMIO
bidirectional doorbell with no architecture-specific instructions, so both
ARM64 and RISC-V 64 access it directly via 32-bit loads and stores. Each
direction exposes a 4-bit channel mask (``bit 0`` .. ``bit 3``); setting any
non-zero bit asserts the target domain's interrupt line until cleared:

.. list-table::
   :header-rows: 1
   :widths: 14 22 10 54

   * - Offset
     - Register
     - Access
     - Description
   * - ``+0x00``
     - ``CPU0INTR_STAT``
     - RO
     - Pending channel mask for ARM64 (``bit 0..3``)
   * - ``+0x04``
     - ``CPU0INTR_SET``
     - WO
     - Write ``BIT(ch)`` to raise ``cpu0irq`` (ARM64 GICv3 SPI 11 / INTID 43)
   * - ``+0x08``
     - ``CPU0INTR_CLR``
     - WO
     - Write ``BIT(ch)`` to acknowledge and clear ARM64 channels
   * - ``+0x10``
     - ``CPU1INTR_STAT``
     - RO
     - Pending channel mask for RISC-V 64 (``bit 0..3``)
   * - ``+0x14``
     - ``CPU1INTR_SET``
     - WO
     - Write ``BIT(ch)`` to raise ``cpu1irq`` (RISC-V 64 PLIC source 11)
   * - ``+0x18``
     - ``CPU1INTR_CLR``
     - WO
     - Write ``BIT(ch)`` to acknowledge and clear RISC-V 64 channels

The four bits in each direction can be assigned to independent logical
channels, for example: ``bit 0`` for RPMsg TX vring notifications, ``bit 1``
for RX buffer return, ``bit 2`` for control / time-sync requests, and ``bit 3``
for high-priority fault or heartbeat alerts.

Message exchange sequence
^^^^^^^^^^^^^^^^^^^^^^^^^

1. **ARM64 -> RISC-V 64**: ARM64 writes the message payload and vring index
   into shared memory, executes a data synchronization barrier (``dsb sy``),
   and writes ``BIT(ch)`` to ``0x0b010014`` (``CPU1INTR_SET``). RISC-V 64
   receives PLIC source 11, reads ``0x0b010010`` (``CPU1INTR_STAT``), writes
   the mask back to ``0x0b010018`` (``CPU1INTR_CLR``), executes
   ``fence rw, rw``, and consumes the shared-memory buffer.
2. **RISC-V 64 -> ARM64**: RISC-V 64 writes the response into shared memory,
   executes ``fence rw, rw``, and writes ``BIT(ch)`` to ``0x0b010004``
   (``CPU0INTR_SET``). ARM64 receives GICv3 SPI 11, reads ``0x0b010000``
   (``CPU0INTR_STAT``), writes the mask back to ``0x0b010008``
   (``CPU0INTR_CLR``), and reads the response from shared memory.

Guest software integration
^^^^^^^^^^^^^^^^^^^^^^^^^^

* **RISC-V 64 (Zephyr SMP)**: Declare the MHU node at ``0x0b010000`` with
  ``interrupt-parent = <&plic>`` and ``interrupts = <11 1>``. Implement a
  lightweight Zephyr ``mbox`` driver over the six SSE-200 registers above and
  bind it to ``zephyr,ipc-openamp-static-vrings`` (``CONFIG_MBOX=y``,
  ``CONFIG_IPC_SERVICE=y``) for standard OpenAMP / RPMsg communication, or
  handle PLIC source 11 directly via MMIO for lightweight event signaling.
* **ARM64 (Xen + Linux Dom0 + Zephyr DomU)**: Under Xen, assign the MHU
  (``0x0b010000``, GIC SPI 11) and shared IPC region to a single owner—by
  default Linux Dom0—which exposes a mailbox driver matching the SSE-200
  register layout (``+0x00/+0x04/+0x08`` and ``+0x10/+0x14/+0x18``, distinct
  from Linux's Juno MHU v1 offsets ``+0x00/+0x08/+0x10``) to OpenAMP / RPMsg.
  When Zephyr DomU needs to exchange messages with RISC-V 64, either proxy
  traffic through Dom0 via Xen Event Channels and Grant Tables, or pass the
  MHU and a dedicated shared-memory slice directly through to DomU while
  removing them from Dom0's device tree.

Machine options
---------------

``virtualization=on|off``
  Enable or disable ARM64 EL2 virtualization extensions (default ``on``).

``secure=on|off``
  Enable or disable ARM64 EL3 Security Extensions / TrustZone (default ``on``).

  * With ``secure=on`` (default), ARM64 CPUs reset into EL3, GICv3 enables
    Security Extensions, 16 MiB Secure RAM is mapped at ``0x0e000000``, and
    QEMU's internal PSCI emulation is disabled so EL3 firmware (e.g. TF-A)
    handles SMC traps and secondary core bring-up.
  * With ``secure=off,virtualization=on``, ARM64 CPUs reset into EL2 and QEMU
    provides SMC-based PSCI so EL2 hypervisors (e.g. Xen) can boot without EL3
    firmware while HVC traps to EL2.
  * With ``secure=off,virtualization=off``, ARM64 CPUs reset into EL1 with
    HVC-based PSCI.

``arm-cpu=<qom-type>``
  Select the ARM64 CPU QOM type (default ``cortex-a53-arm-cpu``).

``riscv-cpu=<qom-type>``
  Select the RISC-V 64 CPU QOM type (default ``rv64-riscv-cpu``).

``riscv-resetvec=<addr>``
  Override the RISC-V 64 reset vector address. When left at ``0`` (default),
  the reset vector is selected automatically:

  * ``0x24000000`` if ``pflash1`` is attached;
  * ``0x22000000`` (+32 MiB offset inside ``pflash0``) if only ``pflash0`` is
    attached;
  * ``0x00001000`` (shared BootROM offset ``+0x1000``) if neither flash is
    attached.

``pflash0=<id>`` / ``pflash1=<id>``
  Attach block backends to the shared 64 MiB ``pflash0`` or 32 MiB ``pflash1``
  devices (also configurable via ``-drive if=pflash,unit=0|1,...``).

Booting guests
--------------

Global direct Linux boot options (``-kernel``, ``-initrd``, ``-append``,
``-dtb``, and ``-bios``) are explicitly rejected on ``space-ref`` because they
assume a single guest operating system. Guests must be booted using either the
generic loader (``-device loader``) or flash / block boot media.

Serial channels ``-serial`` 0..3 attach to PL011 UART 0..3
(``0x09000000``..``0x09003000``) and ``-serial`` 4..7 attach to NS16550A
UART 0..3 (``0x10000000``..``0x10003000``). Pass ``-serial null`` for unused
channels when wiring higher-indexed UARTs.

Shared DRAM at ``0x40000000`` is partitioned by guest firmware and device
trees. For example, with ``-m 1G``:

* ARM64 guest memory: ``0x40000000`` -- ``0x5fffffff`` (512 MiB)
* RISC-V 64 guest memory: ``0x60000000`` -- ``0x7effffff`` (496 MiB)
* Shared IPC buffer (``reserved-memory``): ``0x7f000000`` -- ``0x7fffffff``
  (16 MiB)

Booting with a single shared ``pflash0``
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Place the ARM64 boot image at flash offset ``0x0`` (``0x20000000``, entered
from the BootROM trampoline at ``0x00000000``) and the RISC-V 64 boot image at
flash offset ``0x02000000`` (``0x22000000``, or any custom offset passed via
``riscv-resetvec``):

.. code-block:: bash

  $ qemu-system \
      -machine space-ref -m 1G \
      -drive if=pflash,unit=0,format=raw,readonly=on,file=combined-pflash0.img \
      -drive file=arm64-rootfs.ext4,format=raw,if=none,id=hd0 \
      -device virtio-blk-device,drive=hd0 \
      -display none -monitor none \
      -serial unix:arm0.sock,server=on,wait=off \
      -serial unix:arm1.sock,server=on,wait=off \
      -serial unix:arm2.sock,server=on,wait=off \
      -serial unix:arm3.sock,server=on,wait=off \
      -serial unix:rv0.sock,server=on,wait=off \
      -serial unix:rv1.sock,server=on,wait=off

Booting with two shared flashes (``pflash0`` + ``pflash1``)
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

When both ``pflash0`` and ``pflash1`` are attached, ARM64 branches from
BootROM ``0x00000000`` into ``0x20000000`` (``pflash0``) and RISC-V 64 resets
at ``0x24000000`` (``pflash1``):

.. code-block:: bash

  $ qemu-system \
      -machine space-ref -m 1G \
      -drive if=pflash,unit=0,format=raw,readonly=on,file=arm64-pflash0.img \
      -drive if=pflash,unit=1,format=raw,readonly=on,file=riscv64-pflash1.img \
      -drive file=arm64-rootfs.ext4,format=raw,if=none,id=hd0 \
      -device virtio-blk-device,drive=hd0 \
      -display none -monitor none \
      -serial unix:arm0.sock,server=on,wait=off \
      -serial null -serial null -serial null \
      -serial unix:rv0.sock,server=on,wait=off \
      -serial unix:rv1.sock,server=on,wait=off

Booting with the generic loader (``-device loader``)
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Use ``cpu-num=0`` for ARM64 and ``cpu-num=8`` for RISC-V 64. Pass
``set-pc=off`` when loading data images (kernels, DTBs, initrds, OpenSBI) so
that only each domain's boot stub sets its reset program counter:

.. code-block:: bash

  $ qemu-system \
      -machine space-ref -m 1G \
      -drive file=arm64-rootfs.ext4,format=raw,if=none,id=hd0 \
      -device virtio-blk-device,drive=hd0 \
      -device loader,file=arm64-Image,addr=0x40200000,force-raw=on,cpu-num=0,set-pc=off \
      -device loader,file=space-ref-arm64.dtb,addr=0x48000000,force-raw=on,cpu-num=0,set-pc=off \
      -device loader,file=arm64-loader-stub.bin,addr=0x0,force-raw=on,cpu-num=0,set-pc=on \
      -device loader,file=opensbi-riscv64-generic-fw_dynamic.bin,addr=0x60000000,force-raw=on,cpu-num=8,set-pc=off \
      -device loader,file=riscv64-Image,addr=0x60200000,force-raw=on,cpu-num=8,set-pc=off \
      -device loader,file=riscv64-rootfs.cpio.gz,addr=0x68000000,force-raw=on,cpu-num=8,set-pc=off \
      -device loader,file=space-ref-riscv64.dtb,addr=0x6fe00000,force-raw=on,cpu-num=8,set-pc=off \
      -device loader,file=riscv64-loader-stub.bin,addr=0x1000,force-raw=on,cpu-num=8,set-pc=on \
      -display none -monitor none \
      -serial unix:arm0.sock,server=on,wait=off \
      -serial null -serial null -serial null \
      -serial unix:rv0.sock,server=on,wait=off
