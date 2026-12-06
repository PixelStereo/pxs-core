# Releasing pxs-core

pxs-qt and pxs-flutter lock a pxs-core commit from `main` through their Git submodule.
Renovate proposes the new SHA in a consumer PR. Check that the exact upstream SHA
passed the push CI on `main` and that the consumer CI passes before merging. Protect
`main` against force-pushes to keep previously pinned commits reachable.

## Cut a package release

Tag a commit on `main` after its CI passes when you want to publish a named package
version. Keep the corresponding changes in `CHANGELOG.md`. A consumer bump can
use any validated commit on `main`.

## What a version number promises

- **patch**: bug fixes, tests, docs. Nothing a conforming peer can observe changes.
- **minor**: new modules or functions; a decoder may become stricter only for packets no conforming peer sends.
- **major**: anything else (what goes on the wire, a limit lowered, a function removed or changed). The golden vectors are
  the arbiter: if `test/golden/vectors.tsv` has to change, the release is major.

`find_package(pxs-core 0.9)` accepts any 0.9.x (`SameMinorVersion`), as 0.x may change between minors.
