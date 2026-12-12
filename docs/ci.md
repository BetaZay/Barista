# Continuous integration

[Back to README](../README.md)

The **Continuous** workflow runs for pull requests, pushes to `main`, merge
queues, and manual dispatches. PR jobs have read-only repository permissions,
do not receive release credentials, and do not publish packages to a release.
A newer commit cancels the previous run for the same PR.

## Checks

- **Documentation and CI checks** validates local inline Markdown links/images,
  runs CI helper tests, and lints the workflow and shell syntax. It does not
  fetch external links or validate heading anchors.
- Markdown and supported images under `docs/screenshots` run the always-on
  documentation and CI helper checks. Known repository tooling changes add
  signed repository integration without building packages.
- Known Linux-only engine tests, reconstruction probes, and benchmark sources
  build in Linux Debug without starting Windows or distro packaging. Portable
  tests run on both toolchains; native Windows checks do not need an
  independently booted guest. The Windows installer and guest checks require
  the tested Debian package to build their first-launch seed.
- A mixed change runs the union of the applicable checks. An unknown path,
  unavailable history, an empty diff, manual dispatch, or merge-queue run
  selects the full pipeline. Changes on `main` that can affect shipped
  packages take the full paired Preview path.
- Full builds run Linux Debug tests, a separate UI/core-only build, and Debian,
  Fedora RPM, and Arch Release builds with CTest.
  Fedora builds a pinned, minimal upstream FFmpeg for tests only. Its packaged
  OpenH264 decoder crops frames to 854×480 even with cropping disabled, while
  reconstruction checks require all 864×480 coded pixels. The tests explicitly
  select FFmpeg's native `h264` decoder; neither checks nor padding comparisons
  are skipped. This reference decoder is not shipped in Barista packages.
- Each package is installed using its native package manager in a fresh runtime
  container. Checks cover dependency resolution, dynamic libraries, privileged
  binary ownership/permissions, D-Bus/systemd installation, desktop entries, and
  GUI smoke tests as a regular user. Containers do not boot the system service
  or test actual Wi-Fi pairing or adapter cleanup.
- Failed builds retain CTest/configuration logs for 14 days. Installation
  failures retain the container output. Jobs and tests have explicit timeouts.
- Signed repository integration uses disposable keys and fake GitHub storage
  with real APT/RPM/pacman repository tools. It checks signatures, archive
  immutability, byte-identical promotion, interrupted-promotion recovery, and
  signed APT installation/upgrades into an isolated package root. No production
  credentials or publication permissions are needed for this check.

## Required check on main

Configure the repository's branch protection or ruleset to require **CI required**
for `main`. It reports a result even on docs-only PRs and fails if any applicable
job fails, is cancelled, or is unexpectedly skipped. Do not require individual
conditional package jobs instead of this aggregate check.

After the workflow has run once, select **CI required** in GitHub's required
status checks. Keep any existing review/security protections. This repository
file does not itself configure GitHub branch protection.

## Releases and update repositories

Continuous assigns one `major.minor.build` version to the Linux packages and
Windows installer. Windows native packaging and guest smoke tests run in
parallel after the tested Debian package produces their shared provisioning
seed. Both jobs must pass on a Preview build.

Only a successful full pipeline selected for a releasable push to `main`
can supply new packages to the protected repository publisher, and only when
the repository publisher is enabled. PRs, merge queues, the experiment branch,
and narrow documentation, test, or tooling changes do not publish.
A manual Continuous run on `main` performs the full pipeline and publishes
only when repositories are
enabled; this provides an explicit bootstrap and recovery path.

The publisher signs and archives Preview packages, assembles signed APT/RPM/
pacman repositories, and deploys GitHub Pages. A separate manual operation
promotes an existing Preview to Stable without rebuilding. Weekly runs refresh
metadata. Publication and promotion share one concurrency lock.

The old `continuous` release remains untouched as a historical download. It is
no longer updated or used as an update feed. See [release administration](releasing.md)
for signing secrets, Pages setup, immutable archives, retention, and recovery.

## Local checks

```sh
python3 .github/scripts/check_docs.py
python3 -m unittest discover -s .github/scripts -p 'test_*.py'
actionlint
shellcheck install.sh .github/scripts/*.sh packaging/linux/package-hooks.sh
```

The release helper tests use a fake GitHub CLI; they never publish anything.
Package scripts are intended only for disposable CI containers, not your desktop.
