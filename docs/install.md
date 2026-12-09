# Installing Plan2001: AMD64 and ARM64

## AMD64 UEFI disk image

    tools/native-amd64/build --out O
    tools/native-amd64/mkimage --in O --out O.img
    tools/clients/drawterm/build.sh 9pterm
    tools/native-amd64/boottest --image O.img

`boottest` works on a sparse disposable copy; the image itself is not
modified. It boots the copy three times: offline (NIC only on an empty
QEMU hub; loader, BootInfo, kernel, devices, init and rc observed on the
serial console), networked, and offline again. The networked boot is a
throwaway CPU/auth guest (`tools/native-amd64/cpuvieras.py`): QEMU user
networking with `restrict=on`, only the rcpu and auth ports forwarded to
random `127.0.0.1` ports, random one-off credentials, and a second NIC on
an empty hub for IPv4/IPv6/ARP checks. One short serial line runs a
provisioning script from a separate raw disk; every later command runs
through native 9pterm (`-c` with `-W`/`-T`, stdout, stderr and remote
status kept apart, text stdin ending in EOF, binary files with `put`).
The last boot verifies, without network or serial input, a marker written
during the networked boot. `--offline` runs only the first boot. Results
are `OK`, `FAIL` (wrong guest result), `SIIRTO` (9pterm or serial could
not reach the guest) or `AIKA` (remote command timed out); nothing is
retried. The serial log is written next to the image
(`O.boottest.log`) and contains no credentials.

### Updating an installed system

Update the whole system from one build: the kernel and loader together
with the userland of the same `tools/native-amd64/build`, as 9front
itself does (`mk install` in `/sys/src`, then the kernel). Copying only
`9pc64` and `bootx64.efi` leaves a kernel of one 9front revision running
the userland of another; do not do that across a lock change.

On the build host, from the build's output directory `O`:

    gzip -9 -k O/root.tar
    (cd O && sha256sum root.tar.gz 9pc64 bootx64.efi >SHA256SUMS)

Send the four files with Plan2001's own tools, for example
`9pterm ... put FILE /usr/glenda/update/FILE` (9pterm checks MD5), to a
directory on the target. Then, on the target as the host owner:

    u=/usr/glenda/update
    cd $u
    for(f in root.tar.gz 9pc64 bootx64.efi){
        h=`{sha1sum -2 256 $f}
        grep -s '^'^$h(1)^'  '^$f^'$' SHA256SUMS || echo BAD $f
    }
    echo dump >>/srv/cwfs.cmd           # a snapshot to return to
    mkdir $u/root && cd $u/root
    gunzip <$u/root.tar.gz | tar x      # Plan 9 tar reads stdin itself
    rm -rf adm usr cfg mail cron tmp dist arm64
    rm -f lib/ndb/local

`adm`, `usr`, `cfg`, `mail`, `cron` and `/lib/ndb/local` belong to the
machine (users, keys, homes, configuration) and are never copied. Then
compare `rc/bin/service` and `rc/bin/service.auth` with the target's.
A service the target removed on purpose must also be removed from the
staging copy. For example, a server that serves auth (567), rcpu (17019)
and 9P (17020) only through WireGuard (README.md, "Network access and administration") has no
`tcp567`, `tcp17019` or `tcp17020` there: copying them back would make
cpurc's listener serve them on every address.

    rm -f rc/bin/service/tcp17019 rc/bin/service/tcp17020 rc/bin/service.auth/tcp567
    for(d in acme amd64 lib rc sys) dircp $u/root/$d /$d

`dircp` writes each overwritten file with the archive's mode but without
the group write bit, and drops the append bit. Restore both, or a log a
service opens as `none` (`rc-httpd` and `/sys/log/www`, for example)
can no longer be written, and the service fails at its first redirection:

    cd $u/root
    for(t in acme amd64 lib rc sys) du -a $t | awk '{print "/" $2}' >$u/files
    awk '{printf "chmod g+w %s\n", $0}' $u/files | rc
    for(f in /sys/log/*) if(test -f $f){ chmod 662 $f; chmod +a $f }

Compare the result with the snapshot if in doubt (`9fs dump`, then
`ls -l` of the same names under `/n/dump/YYYY/MMDD*`).

The loader and kernel go to the ESP (`#S/DISK/esp`), keeping the
previous ones. plan9.ini's `bootfile=` names the kernel. On an image made
by `mkimage`, the loader is `/efi/boot/bootx64.efi` and the kernel is
`/9pc64`. A multiboot installation (`tools/native-amd64/mkpayload`) keeps both in its own
directory, `/efi/plan2001`, for example:

    dossrv -f '#S/sd00/esp' esp
    mount -c /srv/esp /n/esp
    grep bootfile /n/esp/efi/plan2001/plan9.ini
    e=/n/esp/efi/plan2001
    cp $e/9pc64 $e/9pc64.old; cp $e/bootx64.efi $e/bootx64.efi.old
    cp $u/9pc64 $u/bootx64.efi $e/
    unmount /n/esp; rm /srv/esp
    fshalt -r

To go back, put the `.old` files back on the ESP, and copy what you need
back from the snapshot in `/n/dump`.

### Rescue shell

When the root file server hangs, the serial console's shell hangs with
it: even `date` never returns, because every exec needs the file server.
Typing ctl-T ctl-T `r` on the serial line starts a rescue `rc` in
kbdfs's own name space. That is the boot name space, with the boot file
system in memory, `#c`, `#p` and `#s`, and it has `ps`, `ns` and `acid`
(kbdfs(8)). Examine the hung or broken process there **before** a reset:

    ps | grep cwfs
    cat /proc/PID/status
    acid PID                            # lstk(), then ctl-D
    exit                                # back to the console

cwfs prints a corrupt fid chain to the console before it stops
(`cwfs: filep: corrupt fid chain ...`, with the memory around it), and
the process stays Broken for acid. On Oracle Cloud, the console history
is 1 MiB: read it with `oci compute console-history get-content
--offset 1000000` as well, or the newest lines are missed.

### Stopping with the power button

A graceful stop presses the ACPI power button: Oracle Cloud's `SOFTSTOP`
(console or `oci compute instance action --action SOFTSTOP`), QEMU's
`system_powerdown`. The kernel reports each press as a line, `power
button`, on `#P/acpievent` (readable only by the host owner; `#P` is
not bound on `/dev` at boot, so readers name it directly); a read blocks
until a press. cpurc starts a reader that runs
`fshalt`: the file servers flush and halt, then `scram` powers the machine
off, and the next boot finds cwfs clean. termrc does the same only with
`acpipwrbtn=halt` in plan9.ini; `acpipwrbtn=ignore` turns it off on a cpu
server.

The first read arms the button: the kernel switches the firmware to ACPI
mode if it is not already in it (`SMI_CMD`), enables only the button's
event, disables the GPEs and handles the SCI. Until then, and on a machine
without the file, nothing changes. The file exists only when the FADT
describes a fixed-feature power button with an SCI on an ISA interrupt
(not with `PWR_BUTTON` or `HW_REDUCED_ACPI` set, and not with `*acpi=0`
or `*nomp`).

`fshalt` needs a working userland. A hung system does not halt; stop it
with `STOP` (force) instead, since an instance in `STOPPING` after a
`SOFTSTOP` refuses every other action, force stop included, until Oracle
Cloud's graceful-shutdown timeout cuts the power.

## ARM64 QEMU virt live image

The serial live image uses upstream's `sys/src/9/arm64` QEMU
board and native `7c`, `7a`, `7l`, `mk`, and `aux/aout2efi`. Linux needs
QEMU for AMD64 (the cross-build VM) and AArch64 (the target), OVMF,
AAVMF/EDK2 and mtools. The sources are this repository's tree (`tools/tree`) and
the cross-compilers are those `tools/native-amd64/build` built from it
(`root.tar`); `PLAN2001_BUILDVM` selects the same native build VM used
by `tools/native-amd64/build` (default `~/.cache/plan2001/base.qcow2`).

    tools/native-arm64/build
    tools/native-arm64/mkimage
    tools/native-arm64/boottest

Artifacts and serial captures stay under `build/native-arm64`. `mkimage`
creates a new 128 MiB FAT image containing `EFI/BOOT/BOOTAA64.EFI`,
`9qemu` and `plan9.ini` (`efiplatform=qemu-virt`); it refuses to overwrite an existing path. Use
`--build` and `--image` to select another artifact directory or image.
`boottest --rpi4-refusal` boots the same loader with `efiplatform=rpi4`
and checks its refusals and its device-tree validation in the real
relocated EFI image (docs/rpi4.md).
For SMP, pass the same `--cpus N` (1–16) to `mkimage` and `boottest`;
the test checks the guest CPU count before exercising storage and networking.
`build` accepts `--out`, `--iso` and `--buildvm`; `--loader-only` rebuilds
just `bootaa64.efi` for loader development. Native builds consume a
copy of this repository's tree (`tools/tree`) and build libc with the
architecture-aware syscall selector.

The target command uses `virt,gic-version=3,highmem=off`, a Cortex-A72,
one CPU and 1024 MiB RAM. These settings match the board's GICv3,
PCI ECAM and MMIO addresses. The virtio PCI devices use
`disable-legacy=on`, matching the board's virtio 1.0 drivers. `AAVMF_CODE` and `AAVMF_VARS` override the
firmware paths. The firmware variables and test disk are disposable; the
boot image is attached read-only. The firmware loads the existing EFI
loader, which passes the shared BootInfo v1 physical pointer in X0.

The embedded paqfs live root contains 9front init, rc and basic commands;
`ramfs` supplies writable temporary files and `hjfs` can use a disposable
virtio disk. The boot volume is not an installed writable root. The
initial direct map covers QEMU RAM below physical `0x80000000`; memory
allocation uses its largest conventional UEFI RAM bank, retaining all
firmware and loader allocations. Other boards, additional CPUs, larger
RAM configurations and graphical consoles require separate validation.
