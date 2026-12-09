# Booting: BootInfo v1

How the firmware hands the machine to the kernel.  The contract has two
parts: the data, a BootInfo blob, the same for every ISA
(`sys/include/bootinfo.h`, which loader and kernel both use), and the
entry, the ISA's own: the UEFI loader (`sys/src/boot/efi`) passes the
blob's address in a register (AMD64: `RDI` at `_efi64`,
`pc64-uefi-bootinfo.diff`; ARM64: `X0`).  BootInfo v1 is the same for
every ISA; a port outside this repository (plan2001-wasm32) builds the
same blob in its own firmware.

The rule: **the loader says where things are; the kernel does not
guess.**  Neither part has a fixed physical address.

## The blob

One contiguous, page-aligned region; its address is given at the entry.

```
entry ──> +----------------------+  offset 0
          | BootInfo header      |  headersize
          +----------------------+  configoff
          | config (plan9.ini)   |  configlen, NUL-terminated
          +----------------------+  logoff
          | loader log           |  loglen
          +----------------------+  fdtoff
          | device tree (FDT)    |  fdtlen, 0 if none
          +----------------------+  mmapoff
          | memory map           |  mmapcount × mmapentsize (BootMem)
          +----------------------+  totalsize
```

- Offsets (`…off`) are from the blob's start: it moves as a whole.  What
  points outside it (`acpi`, `fbbase`, `rdbase`) is a physical address.
- Header: `magic` `"P2BI"`, `version` 1, `headersize`, `totalsize`,
  `flags`, the sections, and fixed fields: the ACPI RSDP, the
  framebuffer, the UTC time (`epoch`), a random seed.
- `arch`: the ISA the blob is for (`BootArchAmd64` 1, `BootArchArm64` 2,
  `BootArchRiscv64` 3, `BootArchWasm32` 4).  A kernel stops on one not
  its own, as on a wrong magic.
- The memory map: UEFI's types (`BootMem*`), adjacent regions of one
  type merged.
- `rdbase`/`rdlen`: the root's image the loader put beside the blob, in
  the kernel's form, in LoaderData memory that
  the kernel keeps.  0: none.
- Sections overlap neither each other nor the header. Optional absent log,
  FDT and legacy manifest sections may have zero offset and length.
- Memory-map entries are 8-byte aligned with at least a 24-byte stride,
  have known UEFI types and non-overlapping, non-wrapping ranges.
- The entropy length cannot exceed the 64-byte seed. The seed is wiped
  from both the copied header and the original blob after consumption.
- Optional `manifestoff`/`manifestlen` follow `rdlen` at offsets 224/228.
  They describe legacy newline- and NUL-terminated text, accepted only
  for ABI compatibility. The kernel does not execute a process graph.
- Framebuffer dimensions, pitch, byte depth, size and channel termination
  must be consistent; its allocation cannot overlap RAM, the blob or root.

`tools/test/bootinfo` runs the shared C parser with host mapping stubs and
address/undefined-behavior sanitizers.

The blob is the kernel's from its entry; the kernel reserves it before
it hands out free memory, and keeps it (`confval[]` points into the
config).

## Compatibility

A kernel takes a blob whose `magic` and `version` are its own and whose
`headersize` reaches at least `arch`.  A shorter header than the
kernel's `sizeof(BootInfo)` is an older v1 loader's: the kernel copies
the header, the missing fields 0 (`port/bootinfo.c`), so a field added
at the end means "none" when 0, and **new fields go at the end without a
new version** (`fdtoff`, `fdtlen`, `rdbase`, `rdlen` came so).  Regions
outside the blob are checked against the memory map before the kernel
touches them: the root's image wholly in one LoaderData region and not
on the blob, the framebuffer not in memory the kernel hands out.  A
change that breaks this (a field removed from the middle, a meaning
changed) needs a new `BootInfoVersion`.
