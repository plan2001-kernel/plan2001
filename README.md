# Plan2001

**Plan2001 is 9front, ported to AMD64 and ARM64 (including bcm64/Pi4) while preserving the original 9front operating system, source tree and interfaces as far as practical.** It is a server system: its kernel, base tools, compilers, file servers, accounts and server operation are the product. RISC-V64 is an optional future target (future opt), outside the current release and development scope, without an implementation in the current source tree.

This README is the project's authoritative software specification and list of goals. It describes intended behavior, not a claim that every target is already implemented.

## Foundation and source of truth

- **Base system:** current upstream 9front, built from **one locked Git revision**: `upstream/9front.lock` names the canonical source (`git://git.9front.org/plan9front/9front`, branch `front`, with a mirror), the full commit and tree SHA, and that commit's build.9front.org build number and result. Plan2001 is a thin derivative: upstream 9front plus UEFI boot, WireGuard and the existing required integrations. Updates are **regular and explicit**: `tools/upstream check` reports a candidate (preferably the newest revision build.9front.org built successfully), `tools/upstream update` rebases the patch stack onto it for review, and only a reviewed lock change is accepted. Ordinary builds never follow a moving branch. Every accepted lock is reproducible from its Git revision of this repository; the former 9front-11952 base is the revision whose lock names 9front commit `602faae9a52f342a40b086d10b23c71c82dd52d7` (and, before the lock, the SHA256-pinned `9front-11952.amd64.iso`). The version running on plan2001.com is frozen for now; development continues in branches and CI. Upstream improvements enter with the baseline, and local changes to upstream files stay minimal.
- **Authoritative native boot:** this repository's `main` branch contains the modern UEFI boot implementation and shared BootInfo ABI. Its implemented EFI/ESP boot path, including boot via GRUB and booting an installed system from its own disk, **must be preserved**, not redesigned or reverted to legacy boot.
- **Repository authority:** `plan2001-kernel/plan2001` on `main`, including its locked upstream revision, patch stack and overlays, is the sole authoritative operating-system implementation. `plan2001-kernel/room` on `main` owns the separate Room application. The archived `plan2001-kernel/kernel` repository is retained only as a historical object-system (GE/O) reference, never as a boot, kernel or build dependency. The former `userland`, `plan9-wasm32` and `monolith` repositories are obsolete and may be deleted. Do not fetch, build from, import from, or rely on them for current development; use this repository's source and history instead. Current repositories that build on this one are listed under *Related repositories*.
- **Selected software:** retain explicitly approved improvements and applications from previous work, including **9pterm** (the host-native, nongraphical drawterm variant), corrected host-native drawterm, and WireGuard. **Host applications are not 9front user programs**: keep their complete source and host build under a separate auxiliary application area outside the assembled 9front OS tree. The host-native 9pterm build uses host `cc`, `GUI=none` and `-DNINEPTERM`; maintain the implementation in this repository. Host GCC/cc is permitted for these host tools and existing build helpers; this does not change 9front's native compiler model. Do not import unrelated experiments or duplicate one application under multiple names.

The old separate `userland` repository, the experimental GCC integration, and the separate custom Plan2001 source-tree architecture are **obsolete** and must not be reintroduced. Preserve the 9front compiler/toolchain model. The host tools used to produce an existing EFI binary do not justify adding a GCC-based Plan2001 userland.

## Related repositories

- **`plan2001-kernel/plan2001-wasm32`** is the WASM32 browser port: its kernel and browser runtime, WebAssembly toolchain and host compiler build, live image, OPFS/PWA/ISO, mobile Rio touch, the application mode with its JavaScript file interface, and Ethernet over WebSocket (`aux/ethernetd`, `tools/gateway`). It is current but a separate, rarely updated project; its own README is its specification. It names a commit of this repository in its lock, assembles its tree by running this repository's `tools/tree`, then applies its own patch layer with this repository's `tools/upstream`. The dependency is one-way: this repository never builds, tests or refers to WASM32 code, and a change here, a 9front lock update included, need not keep WASM32 working. WASM32 is repaired when it moves its own lock. It is not the obsolete `plan9-wasm32`.
- **`plan2001-kernel/room`** owns Room. Its current production version runs a browser machine built from the `plan2001-wasm32` commit that its deployment names. Room is moving to a PWA that speaks a 9P-type interface to the server directly; the server side of that interface belongs to this repository.
- `aux/etherws` stays in this repository while the accounts page uses its `/account` WebSocket (`-C`), until that page is replaced (#107).

## Architecture

### One 9front source tree

Keep 9front's original directory layout and its native abstractions. Architecture-specific files and approved enhancements belong in their natural 9front locations. Do not reorganize the system into parallel `kernel/`, `userland/` and `web/` operating-system trees.

**Source assembly:** `tools/tree` takes the locked commit's files from the upstream cache (`$PLAN2001_CACHE/9front.git`, default `$HOME/.cache/plan2001`; fetched on first use, the tree SHA verified), applies `patches/9front/series` and overlays this repository's new files, then applies the approved source reduction (`tools/prune-tree`). Every change to an upstream file is a patch, the single source of truth for that file: each names the exact blobs it applies to and produces, so a changed upstream file, fuzz, offset or failed hunk stops the assembly. A tracked file at an upstream path, a pruning edit whose expected text is missing, or pruning that removes a patched or Plan2001 file also stops it. `patches/9front/series` orders patches deterministically (several may change one file) and classifies each (general fix, upstream backport, UEFI, integration) with its upstream status; `patches/9front/README` says what each does. Updates are three-way (old upstream, Plan2001's change, new upstream); a conflict is resolved by editing the merged file, never by replacing the new upstream file with an old copy. A patch is dropped only when upstream already makes the identical change. Local fixes that are general 9front bugs are candidates to offer upstream, only with the owner's consent. The assembled tree is the source used for every target (native VM builds, the tree branch and distributions). `tools/upstream` takes its series directory, the repository's own roots and the source tree from the environment, defaulting to this repository's, so that a dependent repository can apply its own patch layer to the assembled tree with the same code instead of a copy. A failed fetch or mismatched cache is a build-environment blocker, never bypassed with an unverified or different 9front. One repository: no second fork or separate upstream repository to maintain.

**Bootstrap:** native targets are built in a 9front QEMU VM (`~/.cache/plan2001/base.qcow2`) whose first compilers come from the lock's SHA256-verified bootstrap release (`BOOT_ISO`, currently 9front-11952). `tools/native-amd64/build` compiles the whole locked `/sys/src` with them, then rebuilds everything (9front's own release recipe) with the compilers it built; the shipped kernels, libraries and programs, the ARM64 and Pi4 builds' toolchain and the image tools all come from that build. The bootstrap release also supplies the Raspberry Pi firmware blobs that upstream fetches from a moving branch; nothing else of it is shipped.

**Port boundaries:** share the `sys/include/bootinfo.h` ABI and `sys/src/9/port/bootinfo.c` validation/runtime logic. Keep CPU entry, early physical mappings, framebuffer mapping and device access in architecture-specific code. Maintain the native EFI loader, necessary AMD64 early-boot routines, BootInfo integration, boot-argument handling and framebuffer progress markings in this repository. Do not import GE/O-modified kernels, separate userlands or unrelated experiments. For AMD64, retain upstream's `pc64` driver configuration as the baseline (plus narrowly necessary BootInfo and UEFI integration), preserving 9front's device model and its `#l`, `#I`, `#W`, IPv4/IPv6, ARP, networking, storage and userland services. The archived GE/O O-only configuration is not an approved driver-pruning source: it removes the 9front network stack. Defer any 9front-compatible driver pruning to a separate owner-approved change. Do not indiscriminately delete drivers.

Current targets are AMD64 and ARM64 (including bcm64/Pi4). The target list must not be confused with an assertion of present feature parity.

**Approved source reduction:** the assembled OS source tree, target builds and installed distribution exclude Ghostscript (`sys/src/cmd/gs` and its exclusive resources), APE (its headers, libraries, wrappers and tests), and CPU targets other than AMD64 and ARM64 (including bcm64/Pi4). RISC-V64 remains an optional future target only; no implementation or release work is required. Keep the locked upstream source intact in the cache and the bootstrap VM; apply this reduction deterministically when assembling Plan2001. Keep required shared compiler/linker code, native libc and C preprocessor, architecture transition assembly, supported-target drivers and host-native auxiliary tools. Ghostscript-dependent PDF/PostScript viewing, conversion and printing may be removed; keep image viewing and other independent functions. Programs that require APE may also be removed; retain APE-independent programs from the same source directories and preserve their build paths. Preserve all other software and functionality. Do not restore removed components as an incidental compatibility fix.

### One boot contract, minimal platform-specific loaders

The shared contract between loader and kernel is **BootInfo v1**, retaining the ABI maintained in this repository. This repository owns it; a dependent port (*Related repositories*) uses the same header and `port/bootinfo.c` through its locked commit of this repository. One common header and one common C implementation own BootInfo layout, parsing, validation and version compatibility across targets. Preserve the shared validator and its strict compatible checks (section bounds/overlap, architecture, memory types, root image, framebuffer, optional FDT and entropy). No architecture may maintain a divergent private copy of shared validation. Preserve the already existing `port`↔architecture function interfaces and signatures: `bootearlymap(uvlong, uvlong)`, `bootinfoinit()`, `bootinforandinit()`, `bootinfoclock()`, `bootmem(int)`, `bootmemclass(u32int)`, `bootconfig()`, `bootfdt(ulong*)`, `bootargsinit()`, `getconf(char*)`, `setconfenv()`, and the ISA-specific `BootInfoArch` constant. Architecture-specific functions remain architecture-specific; do not move them into the shared parser.

BootInfo v1 is append-only: missing optional trailing fields mean zero/absent, and incompatible layout or semantics require a new ABI version. The legacy GE/O boot-process manifest is **not** part of the 9front boot model. Its optional trailing fields may remain accepted for binary compatibility, but the 9front kernel must neither require nor execute the GE/O process graph. `plan9.ini` remains ordinary 9front configuration data.

**Native machines:** keep the modern UEFI-only loader and boot behavior maintained in this repository. Keep local EFI/ESP boot of installed systems, including current GRUB-assisted boot where needed. Do not restore legacy BIOS/9boot as active native boot routes. Integrate and adapt the existing native EFI loader instead of designing another loader. It already handles 9front a.out kernels and a restricted ELF64 path; **retain both initially**, with 9front a.out the primary native kernel format. An ELF implementation useful to the existing loader is not grounds to restore the abandoned GCC-based OS/userland. The native target build uses 9front's `mk`, appropriate compiler/assembler/linker (`6c/6a/6l` for AMD64) and `aux/aout2efi`. Native AMD64 compilation runs in the bootstrap 9front QEMU VM with those tools, rebuilt from the locked source, while Linux hosts prepare and boot the resulting artifacts. A dedicated, isolated native host-toolchain solution may be introduced later. The existing optional host-GCC EFI path may be kept separately for compatibility but must not make GCC the target OS toolchain. The imported EFI source may retain shared and ARM64-specific files unchanged, while AMD64 alone is built and validated in the first milestone.

Existing legacy boot source files may remain as unused upstream source, but must not be selected by new native build, boot or installer configurations. Provide a separate AMD64 ESP/raw-image generator as a first delivery, with installation using that bootable image.

Extend the loader for network boot rather than replacing it. The proposed UEFI HTTP Boot flow is: firmware obtains a small Plan2001 EFI program; that program loads the kernel and required boot materials over the network and enters the kernel using BootInfo. Firmware compatibility and transports must be handled explicitly; do not assume every firmware can perform HTTPS or HTTP Boot reliably.

**Native implementation order:** complete AMD64 on UEFI first. ARM64 starts with QEMU `virt` under UEFI and its BootInfo pointer in `X0`; later hardware platforms (including Raspberry Pi) are distinct follow-up work. RISC-V64 is an optional future port, not an existing upstream port or a scheduled milestone. If separately approved later, its proposed first platform is QEMU `virt` with UEFI and a BootInfo pointer in `a0`. The ABI and intended targets do not imply these ports are already bootable.

**ARM64 loader platform contract:** select `efiplatform=qemu-virt` or `efiplatform=rpi4` explicitly. QEMU retains upstream's headed 9front a.out path for the board. Pi4 requires a linked AArch64 ELF64 ET_EXEC image with explicit physical load addresses and matching virtual addresses, plus `efibootmap=base,length` and `efiscratch=base,length` describing the kernel's actual early mapping and writes outside its load segments. Raw `-H6` images, relocation guesses and arbitrary firmware DTBs are not part of this contract. Validate the complete image and BootInfo placement against UEFI memory descriptors before writing image bytes; retain resident firmware and reserved memory. This loader contract does not implement Pi4 kernel relocation, PSCI or hardware support. BootInfo v1 and its X0 handoff remain unchanged.

The purpose of this unification is a common kernel hand-off and maintained source code, **not** binary-identical firmware on fundamentally different execution platforms.

## Distribution, installation and offline use

- **Native network boot:** prefer UEFI HTTP Boot when supported and reliable. The EFI first stage may retrieve the kernel and boot resources from `plan2001.com`. Prefer HTTPS, but do not treat HTTPS alone as a substitute for authenticating boot artifacts. Before enabling public network boot, require a trusted signature on an authenticated boot manifest that identifies and hashes the exact kernel and boot resources, with verification anchored in a key provisioned independently of the downloaded manifest. Plain HTTP may only carry payloads when this signature policy is enforced. Keep UEFI Secure Boot as a distinct, separately designed feature. On missing, invalid or untrusted boot artifacts, fail with a clear diagnostic, without silently booting a different source. Network boot must not break local UEFI boot.
- **Native installation:** initially, an architecture-specific UEFI-bootable raw disk/USB image is sufficient: ESP, EFI loader, kernel and required 9front system files. A live environment may load its installation payload directly from the server or from an explicitly downloaded package. Once installed, a native system must boot from its own disk without network access, using the existing UEFI/ESP mechanism. A new package manager is out of scope for boot consolidation.
- **Removable media:** if required, distribute the simplest practical UEFI-bootable raw USB disk image, architecture-specific when simpler. A single multi-architecture image is not mandatory.
- **ISO 9660/CD-ROM:** not a design requirement or preferred **new** native distribution format. Do not build new architecture around ISO, CD boot, PXE legacy paths or historical installer assumptions.

## Accounts and passkeys

Plan2001 accounts are genuine 9front users, created by invitation and used with WebAuthn passkeys instead of typed passwords.

- **Separate concerns.** Authentication (a passkey assertion), invitation authorisation (who may create which account and join which groups), session issuance, network permission (`aux/ethernetd` accepts a browser machine's link only for a live session) and file access (a genuine dp9ik login as the user) are separate decisions. Holding one never implies another.
- **Server-side verification** lives in one library, `libwebauthn` (`sys/include/webauthn.h`), used by `auth/accountd`. There is one account system: `aux/ethernetd` keeps no passkeys, invitations or accounts of its own. It accepts only ES256 (P-256) keys, requires user presence and user verification, and checks type, challenge, origin, cross-origin use, RP ID hash, backup flags and the signature counter. Attestation is `none`; attestation statements are not verified.
- **Explicit RP and origins.** `auth/accountd -r RPID -o ORIGIN...` names the relying party and its origins, and the page's `p2-rpid` meta must match. RP IDs are not interchangeable: `auth.plan2001.com` and `plan2001.com` passkeys are different credentials, and a deployment chooses one deliberately.
- **Provisioning.** An invitation (`auth/account invite NAME TTL [GROUP...]`, its code shown once and stored hashed) fixes the account name and its groups. Enrolment creates, under one lock: the account record, a random dp9ik key in keyfs (no one knows it as a password), the file server user and home (`newuser` on the file server console), group memberships from the allowlist (`-g`), and the passkey record, which is exclusive to one account. A failure undoes the keyfs entry, groups and passkey and leaves the invitation unused; a file server user that the console cannot remove is adopted by a retry. Names are `[a-z][a-z0-9]{1,26}`; reserved system names and existing users are refused, and groups never include users' own groups or names outside the allowlist.
- **Passwordless.** Enrolment and sign-in need only a passkey, with or without PRF. An account may have several passkeys (this device, a phone through the browser's hybrid/QR flow, a security key); a user cannot remove the account's last passkey. **Another device** joins an account without moving a passkey: the signed-in device shows a one-time HTTPS link (a QR code, its code in the URL's fragment, 5 minutes), the new device claims it once, both show the same 6-digit number, the signed-in device approves with one of the account's passkeys, and the new device makes its own passkey with whatever provider it uses and gets a session (`auth/accountd`'s `pair` requests). Sessions are random bearer tokens, kept only as hashes in `auth/accountd`'s memory with an absolute expiry. Adding a passkey needs a recent sign-in, and revocation, sign-out or disabling an account ends the affected sessions.
- **File access.** A passkey assertion never authenticates a 9P attach by itself. The host owner's broker `auth/asuser` turns a session into its user with a genuine dp9ik exchange: a private factotum holding the user's keyfs key authenticates to the host owner's factotum through the auth server, and the resulting capability makes the process the user (`auth_chuid`) in the user's own namespace, where the file server checks permissions as for any user. The host owner's privileges are never used for the user's I/O.
- **Page.** `sys/lib/accounts` is the reusable client. It connects only to its own origin's `/account` WebSocket (`aux/etherws -C`), takes the invitation from the URL fragment, and keeps the session in a `SameSite=Strict` cookie (`Secure` on HTTPS).
- **Session checks without keys.** A host-owner service that only needs to know whose a session is (`aux/ethernetd`, Room's control plane) asks `auth/accountd` `session TOKEN` and gets the active account's name, never its key.
- **Native logins** (drawterm, rcpu) still need a password. A passwordless account has only a random key, so it reaches the system through the broker unless an administrator also sets a password.

## Network access and administration

A public Plan2001 server exposes its web service and nothing else. Native administration (auth 567, rcpu 17019, 9P 17020) is reached only through Plan2001's own WireGuard tunnel, and dp9ik authorisation still applies inside it.

- **WireGuard is `#W`** (`sys/src/9/ip/devwg.c`), Plan2001's own implementation of the protocol (Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s, libsec's crypto) as the IP medium `wg`; not a port of Linux's driver. `ip/iproute.c` adds `v4lookupskip`/`v6lookupskip` so that the tunnel's own outer packets never route into a `wg` interface (`patches/9front/iproute-lookupskip.diff`). The device's ctl and status are described at the top of `devwg.c`.
- **Public IPv4:** only WireGuard (UDP 51820) and necessary ICMP. **Public IPv6:** HTTPS (TCP 443) for the site and Room, HTTP 80 only for certificate renewal, and ICMPv6. Native service listeners are bound to the tunnel address, never to a public one; the cloud firewall restricts the same ports independently.
- **Administrators:** one key and one /32 per client in 10.201.0.0/24 (server 10.201.0.1, silli .2, kuha .3), split tunnel to the server only. Clients are authenticated by key, not by source address, and may roam. Private keys are made on the machine that uses them and never leave it.
- **Server:** `wgsetup init 10.201.0.1 255.255.255.0` once (new private key, `/adm/wg/wg0`, host owner only), `wgsetup up` at boot (from `/cfg/$sysname/cpustart`), `wgsetup peer NAME ADDR KEY` and `wgsetup remove NAME` take effect at once and persist in `/adm/wg/wg0.peers`, `wgsetup show` for the public key and counters. Then `aux/listen -q -a 10.201.0.1 -t TRUSTDIR -d SERVICEDIR tcp` serves the native services on the tunnel only. Local auth clients (Room's broker, factotum) find the auth server through `ndb`: `auth=10.201.0.1` for the authdom. Never put the tunnel address as `ip=` on the machine's own `ether=` entry: `ipconfig` would configure it on the Ethernet interface at boot instead of DHCP, and `wg0` would not be bound.
- **Linux client:** `tools/wg-admin init NAME ADDR` (prints the `wgsetup peer` line), the server's public key in `~/.config/plan2001/wg/server.pub`, then `tools/wg-admin up` and `9pterm -h 10.201.0.1 -a 'tcp!10.201.0.1!567' ...`. `ip/wgkey` makes and derives keys on Plan2001.

## Preservation and scope

1. Do not replace a working component merely to make the architecture look cleaner.
2. Keep existing 9front behavior except where a change is explicitly specified here.
3. Preserve upstream's complete pc64 driver configuration and kernel network services. The former GE/O-only driver reduction is not approved for 9front; evaluate driver pruning only as a separate future task.
4. Migrate only approved programs and improvements; do not automatically import whole obsolete repositories.
5. Preserve 9front's existing network protocols and user-space behavior, including older authentication or remote-access mechanisms, unless a distinct approved change removes them; protocol retirement is not part of the boot migration.
6. Preserve working native EFI boot diagnostics: the loader's framebuffer stage marks before and after ExitBootServices and before kernel transfer, with kernel-side marks continuing the same row. These marks and `[P2 Lxx]` output are troubleshooting signals, not substitutes for successful boot.
7. This document defines architecture and scope. Implementation, CI additions and new test campaigns are separate subsequent work, not prerequisites for writing this specification.

### Integration acceptance

- The initial native AMD64 path is accepted only when UEFI firmware -> Plan2001 EFI loader -> valid BootInfo v1 -> **9front AMD64 kernel -> 9front init -> usable 9front userland** works, including an installed offline UEFI/ESP boot. Loader messages or coloured framebuffer marks alone do not meet acceptance.
- Use GitHub Actions for repeatable targeted builds and smoke/integration tests; run local or real-target checks only when needed. For QEMU KVM with TCG fallback use `-machine accel=kvm:tcg` (or `-accel kvm -accel tcg` where supported), **not** `-accel kvm:tcg`. Include OVMF for AMD64 UEFI tests. Do not commit diagnostic artifacts. GitHub Actions runs focused builds and functional checks.
- ARM64 is a current target: validate QEMU virt boot and bcm64/Pi4 builds locally. RISC-V64 is optional future work and is excluded from current build, release and acceptance requirements.

## Operating plan2001.com

The procedure that works today, run from the administrator's Linux host (Kuha). Secrets stay on that host and are never committed; only their paths are given.

**Host prerequisites:** OCI CLI at `~/.local/bin/oci` with `~/.oci/config` (API key `~/.oci/oci_api_key.pem`); 9pterm at `~/bin/9pterm` (build: `tools/clients/drawterm/build.sh 9pterm`); this repository and `plan2001-kernel/room` checked out side by side (`~/Src/plan2001`, `~/Src/room`); for Room's browser machine, `plan2001-kernel/plan2001-wasm32` and the tools its README names. Native builds put large temporary files in `TMPDIR`; `/tmp` is a small tmpfs, so use `export TMPDIR=~/.cache/plan2001/tmp`.

### Oracle Cloud

- Instance: `ocid1.instance.oc1.eu-stockholm-1.anqxeljrnngghuyc6g4t6urjauyjl3enxjrswd4thzrfpwzj6g2gaxem365q` (region eu-stockholm-1, VM.Standard.E2.1.Micro, 2 vCPUs). `I=` that OCID; `T=$(grep tenancy ~/.oci/config | head -1 | cut -d= -f2 | tr -d ' ')`.
- State: `oci compute instance get --instance-id $I --query 'data."lifecycle-state"'`.
- Serial console history (1 MiB buffer: read both halves, the newest output is at the end): `H=$(oci compute console-history capture --instance-id $I --wait-for-state SUCCEEDED --query data.id --raw-output)`, then `oci compute console-history get-content --instance-console-history-id $H --length 1000000 --file a.txt` and the same with `--offset 1000000`.
- Live serial console: ssh with key `~/.ssh/plan2001-ubuntu.key`; the inner user is the console connection OCID (`CONN@INSTANCE`), through ProxyCommand to `instance-console.eu-stockholm-1.oci.oraclecloud.com:443` (`oci compute instance-console-connection list --compartment-id $T --instance-id $I` gives the connection and its ssh command). On the serial console, `^T^T r` opens kbdfs's rescue shell (bootfs namespace, works without cwfs; has ps and acid).
- Liveness without login: `curl -sS -o /dev/null -w '%{http_code}' https://plan2001.com/`. A hang shows as TCP accepted but no reply; disk I/O drops to 0: `oci monitoring metric-data summarize-metrics-data --compartment-id $T --namespace oci_compute --query-text "VolumeReadOps[10m]{resourceId=\"$I\"}.sum()" --start-time … --end-time …`.
- Emergency restart (cwfs hung, #56): `oci compute instance action --instance-id $I --action RESET`; the site answers again after about a minute. A graceful stop is `fshalt -r` over 9pterm (below). Report a crash to the owner; #56 is not investigated further (CLAUDE.md).

### WireGuard administration tunnel

Native services (auth 567, rcpu 17019, 9P 17020) listen only on the tunnel address; publicly only WireGuard (UDP 51820) and HTTP/HTTPS are open.

- Kuha's keys: `~/.config/plan2001/wg/` (`admin.key`, `admin.addr` = 10.201.0.3, `server.pub`).
- The interface does not survive a reboot of Kuha: if `ping 10.201.0.1` fails and 9pterm says "no connection", run `tools/wg-admin up` first (needs sudo).
- Up: `tools/wg-admin up` (interface `wgp2001`, endpoint `wg.plan2001.com:51820`, server 10.201.0.1/32 only); down: `tools/wg-admin down`. Check: `ping -c2 10.201.0.1`, `sudo wg show wgp2001`.
- Server side: `/adm/wg/wg0` and `wg0.peers` (`wgsetup show|peer|remove`), brought up by `/cfg/plan2001/cpustart`; listeners from `/cfg/plan2001/service.wg` and `service.wg.auth`. Never copy those service files to the public service directories.

### Native administration (9pterm)

- Password file: `~/.config/plan2001/plan2001.com.pass` (user glenda, the host owner). `P="-h 10.201.0.1 -a tcp!10.201.0.1!567 -u glenda -P $HOME/.config/plan2001/plan2001.com.pass -W 30"`.
- Command: `~/bin/9pterm $P -T 60 -c 'ps | grep -c cwfs64x'`. Quoting through `-c` is fragile: for anything with `'`, `|` patterns or awk, write an rc script locally, `put` it and run `rc /tmp/script.rc`.
- Files: `~/bin/9pterm $P -T 300 put LOCAL /tmp/REMOTE` and `~/bin/9pterm $P get /REMOTE LOCAL`; check with `md5sum` on both ends.
- A background job started over rcpu (dossrv, aux/listen…) keeps the session open until `-T` ends it; that is expected.
- Namespace: `cpurc` starts one keyfs and publishes its connection as `/srv/keyfs`, owned by the host owner with mode 0600. The normal user namespace optionally mounts this service at `/mnt/keys`; only the host owner can open it. Do not start a second keyfs. accountd and ethernetd retain their boot namespace and restart with the server: `echo dump >>/srv/cwfs.cmd; sleep 60; fshalt -r` (about 3 minutes offline).
- Native passwords: in an interactive host-owner 9pterm session, run `auth/changeuser USER`, choose to assign a new Plan 9 password, enter and confirm it, and retain the existing expiration and account information as appropriate. This updates the running keyfs; an ordinary password change needs no service restart or reboot. The published service becomes available when the updated keyfs startup configuration is first started.
- An existing invited user can make their first native 9pterm login after the administrator sets their native password with `auth/changeuser USER`. On that user's client, save the password in a private file (mode 0600) and use `9pterm -h 10.201.0.1 -a 'tcp!10.201.0.1!567' -u USER -P /path/to/private-password-file` over the administration tunnel. The session uses that user's identity and `/usr/USER` home; ordinary users cannot open `/srv/keyfs` or mount its keys.
- Passkeys and native passwords coexist. Changing a native password does not replace or revoke a passkey. A subsequent passkey login and `auth/asuser` use the account's current key from keyfs; no raw key needs to be copied or transferred.
- Logs: `/adm/room/start.log`, `/adm/room/account.log`, `/adm/room/events.log`, `/adm/room/ether.log`, `/adm/room/push.log`, `/sys/log/{www,https,auth,listen,wg}`; `/dev/kmesg`.
- `/sys/log/*` must stay `a-rw-rw--w-` (`chmod 662; chmod +a`): rc-httpd runs as none.

### Releases and the production version

plan2001.com runs a frozen release; `main` is development and is normally ahead of it. Production changes only with the owner's explicit approval.

- **Production tag:** the newest annotated `prod-YYYY-MM-DD` tag (with a `.N` suffix for a hotfix) marks the commit running on plan2001.com. Room carries the same tag on its matching commit in `plan2001-kernel/room`. Tag a release when it is deployed, not before. `ci-*` tags are CI test images, not releases.
- **Scheduled update:** in an agreed update window, deploy a release candidate built from `main` and tagged `rc-YYYY-MM-DD` in both repositories. It is first deployed and accepted on a separate test server, including the rollback below, then deployed unchanged to plan2001.com and tagged `prod-…`. `git log prod-…..rc-…` is the change list for the window.
- **Hotfix:** only for a serious defect in production (security, data loss, service outage). Branch `hotfix/…` from the current `prod-…` tag, make the smallest fix there, also merge the fix into `main`, deploy from the hotfix branch and tag it `prod-….N`. Never deploy an urgent fix from `main` between windows: it would bring every untested change since the release with it.
- **Test server:** has its own name and TLS certificate, its own WebAuthn RP ID, accounts, keys and WireGuard keys, and never holds a copy of production data. It runs the same native AMD64 build on virtio-scsi as production, so that phones can check passkeys, the PWA, push notifications and Room's browser machine on ARM64.

### Deployment

Build from the release being deployed: the `rc-…` tag for a scheduled update, the `hotfix/…` branch for a hotfix (above). Keep the previous version of everything replaced.

Keep the installed 9pterm client available while building and testing its replacement.
The new client's interactive mode requires server-side `aux/kbdfs -t`.
Its command mode and file transfers can be checked before the server upgrade.
Install the updated `/amd64/bin/aux/kbdfs` before using the new interactive client.
Keep the previous client for rollback.

For a keyfs upgrade, stage and install `/amd64/bin/auth/keyfs`, `/rc/bin/cpurc`
and `/lib/namespace` together. Preserve site-specific startup configuration.
Verify that the installed `cpurc` runs `auth/keyfs -wp -s keyfs -m /mnt/keys /adm/keys`
before sourcing the site's `cpustart`, which runs Room's startup script.
After reboot, check that exactly one keyfs runs, that `/srv/keyfs` belongs
to the host owner with mode 0600, and that a fresh host-owner session can
access `/mnt/keys`. Check ordinary-user denial with a disposable account.

Before switching, verify the OCI serial rescue shell and a binary 9pterm
round trip over WireGuard. Back up each destination file in a private
directory and compare the backup against the original. Keep a verified copy
of the old kernel on the ESP as well. If the release fails, use 9pterm to
restore the backed-up binaries, scripts, kernel and matching Room web and
firmware files, restoring `version.txt` last. Use the same controlled flush
and reboot, then verify native login and Room again. If the replacement
kernel fails to boot, use the OCI console and the saved ESP kernel to
recover boot before restoring userland. Keep mutable user and application
data out of this file rollback.

1. **Native AMD64:** `tools/native-amd64/build --out ~/.cache/plan2001/NAME/deploy` (kernel `9pc64` with the boot file system's cwfs, `root.tar`). A build that stops on lost serial input can simply be run again. Optional check: `tools/native-amd64/mkimage --in …/deploy --out t.img --disk sd00 --console 0`, then `NINEPTERM=~/bin/9pterm tools/native-amd64/boottest --image t.img --disk sd00 --bus vscsi:s0:0:1` (Oracle-like virtio-scsi root).
2. **Native programs** (accountd, asuser, etherws …; Room's `aux/ethernetd` comes from the `plan2001-wasm32` build, step 4): extract them from `root.tar` (`tar xf root.tar amd64/bin/auth/accountd …`), `put` them to `/tmp/d`, copy the old ones to a backup directory (e.g. `/usr/glenda/bakDATE`), `cp` the new ones over `/amd64/bin/…` (cp keeps the target's mode). They take effect at the next restart (above).
3. **Kernel** (only when it changed): mount the ESP with `dossrv -f '#S/sd00/esp' espX; mount -c /srv/espX /n/esp`, then `cp /n/esp/efi/plan2001/9pc64 /n/esp/efi/plan2001/9pc64.preDATE; cp /tmp/d/9pc64 /n/esp/efi/plan2001/9pc64`, check with `md5sum`. plan9.ini is `/n/esp/efi/plan2001/plan9.ini`. Then restart.
4. **Room's browser machine** (only when it changed): build it and `aux/ethernetd` from the `plan2001-wasm32` commit that Room's `deploy/plan2001.com/start` names, and deploy them as that repository's README describes (web files under `/adm/room/web/wasm/` with a new `version.txt`). No restart is needed for the web files.
5. **Room** (`plan2001-kernel/room`, its README "Asennus plan2001.comiin"): back up the installed programs, web files, export and startup script first. Transfer `native/` to a staging directory; `mk all` builds without installing, then `mk install` installs roomctl, roomkeys, roompush, roomfront and roomevents. New binaries must be executable. Copy `web/*` → `/adm/room/web/`, `native/room.export` → `/adm/room/export` (0644), and `deploy/plan2001.com/start` → `/adm/room/start`. Keep the existing accounts, keys, rooms, invitations, push state and server configuration. roomctl/roomfront are started per connection by `tcp443`, so new copies apply to the next request. The startup script starts roomevents before ethernetd, which mounts its private `/srv/roomevents` service into authenticated users' namespaces; deploy these together with the matching browser machine (step 4) and Room UI, then use the documented graceful restart to activate them. This user-space update does not require replacing the native kernel, ESP or CWFS.
6. **Verify:** `curl` returns 200 for `https://plan2001.com/`, `/room/` and `/room/wasm/version.txt` (the new version); over 9pterm, `ps` shows cwfs64x, accountd, roomevents and ethernetd, `/srv/roomevents` is host-owner-only (0600), `md5sum` of the installed files matches the build, and `tail /adm/room/ether.log` shows a machine `up as 100.64.0.N` with bytes going both ways. Then open Room on a phone and check sign-in, existing history and live updates. A manual push test: `roomorigin=https://plan2001.com /bin/roompush send ROOM SENDER message >>/adm/room/push.log >[2=1]` (glenda is a member of room Klassikko, `8efa067e2feaa0b1`, for tests; a user's own messages never notify that user's devices).

## Continuous integration policy

The owner has enabled GitHub Actions for focused builds and functional tests.
Prefer CI for repeatable checks to reduce agent time and usage spent on testing.
Use one small centrally maintained workflow per repository. Room integration
checks compile the affected user-space sources and run focused transport and
storage tests; do not build unrelated targets or run broad regression campaigns.
CI does not authorize merging or deployment. Never commit test output, logs,
screenshots or work reports.

## Repository and agent policy

**This root README is the single authoritative statement of project goals. Update it when goals or architecture decisions change.**

**Do not create or retain documentation of work performed in this repository, including in feature branches.** No agent progress reports, migration diaries, implementation-status Markdown, per-branch plans, completion summaries, or files created merely to describe what a branch changed. Remove such work-documentation files from proposed branches before merging. Source code and its commit diff show what was implemented; the README states what should be implemented.

Keep only documentation necessary for the software itself (such as interface/boot ABI, installation and build instructions or source comments), not accounts of agent activity. Documentation describing completed development, dated plans and former agent progress must not be imported. Server deployment infrastructure should be imported only when required to preserve an existing function. The host drawterm and 9pterm build belongs under its own application directory (`tools/clients/drawterm`). See `AGENTS.md` for mandatory contributor instructions.
