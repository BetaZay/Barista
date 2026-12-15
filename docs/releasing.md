# Release and repository administration

## One-time owner setup

1. Enable GitHub Pages with **GitHub Actions** as the source. Protect the
   `github-pages` environment so only `main` can deploy; require approval if
   appropriate. Preserve the existing required CI check and PR protections.
2. Create a dedicated OpenPGP signing identity, retaining the primary secret
   key and revocation certificate offline. Export only an unattended,
   unencrypted **signing subkey**, not the primary secret key, into the protected
   environment secret `BARISTA_SIGNING_KEY`. A dedicated RSA signing subkey is
   suitable for the initial RPM/APT/pacman targets. Never commit private keys.
3. Set repository variable `BARISTA_SIGNING_FINGERPRINT` to the full primary
   fingerprint. Publish that fingerprint independently in the user
   setup documentation/release announcement before users subscribe. The public
   key exported by the workflow is served as `barista.asc`.
4. Set repository variable `BARISTA_REPOSITORIES_ENABLED=true` only after
   credentials and Pages are ready. Until then, CI builds/tests packages but
   intentionally skips publishing. The old `continuous` release remains a
   historical download, not an update feed.
5. Push a code change through normal review and CI, or manually dispatch the
   full Continuous workflow on `main`. Validate the Preview
   repositories on all three target systems, then manually run **Package
   repositories** on `main` with its version in `promote`. A blank value only
   refreshes metadata; the scheduled weekly run does the same.

   Stable promotion attaches the verified Preview DEB, RPM, Arch package,
   Arch signature, and signed build manifest to the matching GitHub release.
   Repeating the promotion fills in missing assets and checks existing files
   against the archive.

The signing key must remain available for weekly refreshes. APT metadata expires
after 30 days. Monitor failed scheduled deployments and key expiration. Rotating
keys requires a planned trust transition: keep old public keys available for
archive verification and distribute the new trust root before switching signers.
The initial workflow supports one signing identity; do not simply replace it
without implementing that transition.

## Windows CI and releases

The publisher signs `updates/windows-v1.json` with the existing Barista GPG
key. Each channel advertises its latest public release containing
`BaristaSetup.exe`, `build.json` and their detached signatures.
A completed Windows Stable promotion refreshes the feed in the same run.
Every new Preview publishes the tested Linux packages and Windows installer together.
Linux and Windows Stable promotions can still advance separately.
The Windows packages include the public key and a checksum-pinned GnuPG verifier.

Continuous selects Windows x64 and guest checks independently for known
narrow changes, and runs both for any new paired Preview. Manual Continuous
runs and the merge queue also run both. See [job selection](ci.md#checks).

After testing the Debian package, Continuous prepares and uploads one
first-launch seed. Native Windows packaging and Linux guest provisioning both
consume that same seed and can then run in parallel. The guest job installs it
into a pinned Ubuntu image and cold-boots a network-isolated smoke test. The
Windows job packages it with the native app and QEMU in `BaristaSetup.exe`.
The Windows runner checks the embedded MSI and verifies
that setup installs the service and preserves the GamePad profile on removal.
Where WHPX is available, the runner also provisions and starts a fresh guest.
Both jobs feed **CI required**. The `package-windows` Actions artifact contains
`BaristaSetup.exe` and the publisher's input metadata, `windows-build.json`.
Run the executable to test the installer before publication. A physical GamePad, wireless driver behavior
and sustained playback still require a hardware test.

The provisioning recipe carries three hashes. `seedSha256` verifies the exact
installer payload. `backendId` identifies the tested backend independently of
its display version and source revision. `environmentId` identifies the Ubuntu
image, APT snapshot, package dependency requirements, installation hooks and
guest bootstrap needed to run it. The installer tracks the base disk and the
backend layer as separate Windows Installer components.

A matching backend reuses both disks. When only the backend changes, first
launch creates a qcow2 layer backed by the matching environment, boots it with
the read-only seed and no network or pairing disk, and checks the installed
version and service before publishing the layer. A missing or changed
environment requires full provisioning. The guest CI job exercises the offline
update boot and calls the updated service over its control channel.
For reproducible local builds, set `QT_RCC_SOURCE_DATE_OVERRIDE=1` before
building in a fresh checkout, as CI does for Qt resources. In WSL, point
`cpack -B` at a Linux filesystem to keep Unix file permissions, then copy the
finished DEB to Windows.

For upgrades from a local installer that predates `backendId`, keep its tested
DEB, `seed.iso` and `recipe.json`. On the Linux packaging machine, pass the old
DEB to `windows-guest-build-inputs.py --legacy-package` and the directory
containing that ISO and recipe to `windows-guest-smoke.py seed --legacy-provision`.
The new installer can then migrate that exact disk if its Linux backend and
provisioning inputs match. Disks provisioned before the offline update bootstrap
require a fresh environment when moving to a layered release.

1. A successful full Continuous build on `main` publishes Windows Preview
   through the same enabled repository publisher and OpenPGP signing subkey
   as Linux. The Windows files in its `build-X.Y.N` release are
   `BaristaSetup.exe`, `BaristaSetup.exe.asc`, `build.json` and `build.json.asc`.
   The signed manifest records the installer and provisioning seed hashes,
   source commit and workflow run.
2. Test the downloaded Preview installer on Windows. To promote it, run
   **Package repositories** on `main` and enter the version in
   `promote_windows` (for example, `0.1.123`). The matching Linux Stable
   release must exist or be selected in `promote` in the same dispatch.
   Leaving `promote_windows` empty keeps an ordinary Linux promotion Linux-only.
3. The matching `vX.Y.N` release receives the tested Preview files. Promotion
   verifies the signed Preview, checks the Stable tag's source commit, and copies
   the manifest and signatures before uploading the installer. Interrupted promotions retain
   a `windows-intent-X.Y.N` tag for the next publisher run. Existing matching
   assets are reused. A conflicting asset stops promotion. The publisher needs
   permission to attach assets to that Stable release and clean up its intent.

Download the four Windows files from the same GitHub release. Import the published
Barista key and check its fingerprint, then run the following commands in the
download directory. Windows may display an unknown publisher because Barista
uses detached OpenPGP signatures. [Key and fingerprint](updates.md#manual-setup)

```powershell
gpg --verify .\BaristaSetup.exe.asc .\BaristaSetup.exe
gpg --verify .\build.json.asc .\build.json
(Get-FileHash -Algorithm SHA256 .\BaristaSetup.exe).Hash
```

Compare the final hash with `windows.setup.sha256` in the verified manifest. The executable
contains its own Windows package. Its Ubuntu image URL, SHA-256 and APT snapshot
are fixed when the first-launch seed is built. Promotion preserves these inputs.

## Version assignment

`VERSION` contains major.minor. Continuous assigns its `GITHUB_RUN_NUMBER` as the
third component once and passes it to each package build. PR/docs runs leave
harmless gaps. Reruns retain their number. See GitHub's [variable reference](https://docs.github.com/en/actions/reference/workflows-and-actions/variables).

Do not replace/reset the Continuous workflow counter. Publication rejects lower
or reused counters. If the workflow identity must change, migrate the allocation
scheme explicitly above the highest archived number first. Increase major/minor
in `VERSION` through a reviewed change; never reset the build component.

Local builds default to major.minor.0 and cannot be published. A developer can
pass `-DBARISTA_VERSION=0.1.123` for package tests; that alone does not authorize
publication. Package-manager release revisions remain `1`. Packaging changes
receive a new build number rather than replacing an existing package.

## Archive, promotion, and deployment

A push to `main` that selects a paired Preview, or a manually dispatched full
Continuous run on `main`, supplies packages to the protected publisher after
**CI required** succeeds. A partial set of jobs never publishes a new Preview.
The publisher validates package versions, source and provisioning metadata,
signs the packages and indexes, and archives the packages plus a signed
`build.json` at `build-major.minor.build`. The manifest contains unsigned input
hashes, final package hashes, the source commit, and originating workflow run.

Published archives are immutable while retained: never overwrite assets or move
their tags. Rerunning an unchanged publisher reuses the archive; if rebuilt
inputs differ it fails rather than replacing the version. An interrupted draft
upload may be recreated because it has never been published. Enable suitable
GitHub tag protections for `build-*` and `v*` without blocking the publisher's
release creation and retention cleanup.

Pages artifacts use separate names for each run attempt and each deployment
payload. After an archive has been signed and published, a fresh **Package
repositories** run on `main` with both promotion fields blank can refresh Pages
without rebuilding. Check for existing promotion intents first: a refresh can
complete a previously approved promotion. A successful archive upload alone
does not mean the live package indexes and update feeds have refreshed.

Stable promotion selects an existing signed archive and deploys its exact bytes.
Before deployment an immutable `stable-intent-major.minor.build` release records
the approved promotion. Only after Pages reports success is `vmajor.minor.build`
created. If deployment or final tagging fails, the next publication completes
that intent instead of reverting Stable. After the matching `v*` release exists,
the publisher removes the temporary intent release and tag. If protecting
`stable-intent-*` tags, allow the publisher to create and delete them. No rebuild
or version allocation occurs during promotion.

The publisher creates promotion tag refs explicitly and verifies that they
resolve to the archived source commit before creating their GitHub releases.
If GitHub tag policy prevents the workflow from creating a historical ref,
an authorized maintainer can create the exact tag at the full signed source SHA
printed in the error, then start a fresh run on `main` with the same promotion
inputs. Do not move an existing tag, change protections, or create a GitHub
release by hand. A tag alone does not authorize promotion.

Both channels share a publication lock. The site is assembled from authenticated
archives, with APT signatures, RPM package/repomd signatures, and Arch package/
database signatures. Pacman database aliases are real files because [Pages
artifacts prohibit symbolic links](https://docs.github.com/en/pages/getting-started-with-github-pages/using-custom-workflows-with-github-pages).

RPM packages explicitly use the supported v4 format so Fedora's RPM 6 builder
and Ubuntu 24.04's publication/signing tools share a format. [RPM 6 otherwise
defaults to v6 packages](https://rpm.org/releases/6.0.0).

Pages and GitHub Releases retain the latest ten Preview and three Stable builds,
plus builds less than seven days old. Once Pages deployment succeeds, the
publisher deletes older `build-*` pre-releases and their tags. If the site exceeds
900 MiB, publication fails before deployment instead of removing the grace period
or breaking the existing site. Review capacity and move hosting if needed. The
manifest for GUI notices deploys with its corresponding packages.

## Acceptance checks before enabling public updates

- In disposable Ubuntu 24.04, Fedora 44, and Arch systems, install through the
  signed repository, upgrade from one build to the next, and verify the GUI,
  service, and package manager report the same version.
- Confirm bad keys, modified metadata, and modified packages are rejected.
- Promote a Preview and compare package SHA-256 hashes across both channels.
- In booted systemd VMs, test idle and active upgrades, pre-existing masks,
  interrupted transactions, and failure to stop the service. Arch's installed
  [PreTransaction hook](https://man.archlinux.org/man/alpm-hooks.5) uses
  `AbortOnFail`; older installations need the migration precaution.
- On real hardware, confirm graceful disconnect restores the dedicated adapter
  and that saved credentials and settings survive. Containers do not establish
  hardware cleanup or service lifecycle correctness.
