# Releasing pxs-core

pxs-core is consumed as a Git submodule (pxs-qt, then the applications through pxs-qt) and as an installed CMake
package. A consumer pins a **tag**, never a branch and never a commit that is not on `main`.

## Cut a release

1. Everything for the release is merged on `main` and CI is green. Squash-merge is fine: the tag is made on `main`. The PR that brings a
   change writes its `CHANGELOG.md` entry under the version it will be released in.
2. Tag that commit on `main`, as pxs-qt does. There is no release PR and no version file: the version of pxs-core is its tag (the Dart
   package has no version either; pxs-flutter pins it by the same tag):
   ```sh
   git tag -a v0.9.1 -m "pxs-core 0.9.1" && git push origin v0.9.1
   ```
3. In pxs-qt: `git -C third_party/pxs-core fetch --tags && git -C third_party/pxs-core checkout v0.9.1`, commit the new
   pointer. pxs-qt's CI refuses a pointer that is not a tag of pxs-core (a tag is made on `main`, so it can never become
   unreachable after a squash-merge or a force-push).

## What a version number promises

- **patch**: bug fixes, tests, docs. Nothing a conforming peer can observe changes.
- **minor**: new modules or functions; a decoder may become stricter only for packets no conforming peer sends.
- **major**: anything else (what goes on the wire, a limit lowered, a function removed or changed). The golden vectors are
  the arbiter: if `test/golden/vectors.tsv` has to change, the release is major.

`find_package(pxs-core 0.9)` accepts any 0.9.x (`SameMinorVersion`), as 0.x may change between minors.
