# Source-publication audit

An independent review on 2026-10-20 inspected all 27 locally reachable
superproject refs, 61 commits, 83 unique historical blobs, and advertised origin
refs. Gitleaks 8.30.1 scanned history and independently exported blobs/messages;
targeted inspection covered credentials, private endpoints, binary payloads,
game inputs, saves, generated code, Git LFS, and submodule links. No credentials
or prohibited game payloads were identified in that scope. No history rewrite
was indicated. This is bounded evidence, not proof of absence or approval of a
game binary release. Later changes require their own review.

The detailed sanitized report and scanner output remain under ignored
`build/publication-audit` in the audit worktree. Public Git author identities,
retail hashes, addresses, and authored hooks were distinguished from secrets and
game payloads. Older README history mentions a private transfer without giving
an endpoint or credential.

## Dependency boundary

Submodules are separate upstream repositories. The superproject stores their
commit links, not their contents or histories. The pinned DolRecomp repository
contains `assets/mansion.png`, a game screenshot. Do not describe a recursive
dependency checkout as free of game artwork, or mirror/bundle that dependency
content under this project's source-only publication policy. Keep dependencies
pinned upstream; do not silently delete files from their working trees.

Public distribution for this prototype is the superproject source and submodule
links. A normal GitHub-generated source archive excludes submodule contents.
Do not upload recursively assembled source archives, private setup archives,
the locally generated Mac app, game modules, extracted files, or test saves.
A recursive dependency bundle requires a separate artifact/content review and
an explicit exclusion/provenance policy first.

## Nested checkout verification

The apparent dirty Dolphin state was an empty working tree/index at a different
HEAD, not local source edits. Its diagnostic state was saved under ignored build
output, then normal `git submodule update --init vendor/dolphin` inside
ModernGekko restored the recorded RecompCore pin
`10f7ac4fe48f74485fbc161ebf4d67242e11e671`. Both nested and parent submodule
working trees are clean. No pin or upstream source was changed. Further nested
dependencies still need normal recursive initialization for a complete build.

A supplementary Gitleaks scan of that pinned working tree produced ten alerts
in mbedTLS test certificate keys, PEM parser/serialization markers, and one
ASN.1 expression. The affected blobs match the independently reviewed dependency
files; these are not owner credentials. This snapshot check does not establish
a complete audit of upstream history or every vendored binary's provenance.

## Launcher release bundle

The Galeforce launcher (`./xd release`, [details](galeforce-app.md)) is a binary
distribution, which the source-only policy above did not cover. Its packager
refuses disc images, DOLs, translated tables, game modules, saves and
`GXXE01`/`generated`/`chunks` directories. The bundle holds built project and
dependency binaries, Dolphin's `Sys` data, pinned LLVM/dtk binaries and license
texts; it does not include DolRecomp repository assets. That automated check is
not a full content review. Review the staged bundle before publishing the first
release; the release workflow only creates drafts.

Before publishing, run the disc-free checks and review any changes after the
audit. GitHub-hosted CI has not been established by local test success alone.

## Review before going public (2026-12-23)

Gitleaks 8.30.1 scanned all 71 commits reachable from the pushed branches, tag and
pull requests and found no leaks. None of their 392 file versions is binary, and no
disc, save, module or image file name occurs. The native-port downloads are checked by
`scripts/package_launcher.py`, which uses the same refusal list as the older packager.
The five files inherited from ModernGekko-Template (`Makefile`, `scripts/check-build.sh`,
`scripts/compiler-check/`) come from a repository without a license file; its
owners' related projects are GPL-3.0.
