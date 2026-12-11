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
  secondary cores 1..7 powered off on reset for PSCI bring-up)
* ARM GICv3 interrupt controller (Distributor and 8 Redistributors)
* 4 RISC-V 64 harts in cluster 1 (``cpu-index`` 8..11, ``mhartid`` 8..11,
  default ``rv64-riscv-cpu``)
* RISC-V ACLINT (MSWI and MTIMER at 10 MHz for harts 8..11)
* SiFive PLIC (31 external interrupt sources, M/S contexts for harts 8..11)

Shared 1:1 system-bus devices (visible to both ARM64 and RISC-V 64):

* Shared 64 KiB BootROM (``0x00000000``: ARM64 reset entry; ``0x00001000``:
  RISC-V 64 default reset entry)
* Unified shared DRAM (controlled by ``-m``, default 1 GiB)
* 2 CFI parallel NOR flash devices (``pflash0`` 64 MiB at ``0x20000000``,
  ``pflash1`` 32 MiB at ``0x24000000``)
* 1 ARM PL011 UART (``serial0``)
* 1 NS16550A UART (``serial1``)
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
   * - ``SPACE_REF_UART0``
     - ``0x09000000``
     - 4 KiB
     - Shared
     - PL011 UART (``serial0``)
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
   * - ``SPACE_REF_UART1``
     - ``0x10000000``
     - 256 B
     - Shared
     - NS16550A UART (``serial1``)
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
   * - 1
     - PL011 UART0
     - Split to GIC SPI 1 and PLIC source 1
   * - 2
     - NS16550A UART1
     - Split to GIC SPI 2 and PLIC source 2
   * - 3
     - Goldfish RTC
     - Split to GIC SPI 3 and PLIC source 3
   * - 4
     - SBSA GWDT (WS0)
     - Split to GIC SPI 4 and PLIC source 4
   * - 5
     - ARM SSE MHU
     - ``cpu0irq`` to GIC SPI 5, ``cpu1irq`` to PLIC source 5
   * - 16..19
     - ``virtio-mmio`` 0..3
     - Each transport split to GIC SPI 16..19 and PLIC source 16..19

Machine options
---------------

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
      -serial unix:arm.sock,server=on,wait=off \
      -serial unix:rv.sock,server=on,wait=off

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
      -serial unix:arm.sock,server=on,wait=off \
      -serial unix:rv.sock,server=on,wait=off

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
      -serial unix:arm.sock,server=on,wait=off \
      -serial unix:rv.sock,server=on,wait=off
