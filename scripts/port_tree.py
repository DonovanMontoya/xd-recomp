#!/usr/bin/env python3
"""Materialize the patched decomp tree used by native-port builds.

Copies the pinned lib/xd-decomp checkout (including extern/musyx) to
build/port/decomp, then applies port/patches/xd-decomp/*.patch in name order.
The submodule itself is never modified. Patches keep the original build
intact: host-only changes are guarded by TARGET_PC, which MWCC never defines.

Each applied patch is committed in the tree's private Git history. After
editing build/port/decomp, run with --refresh-patch NNNN-name.patch to save the
uncommitted changes as the next patch.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DECOMP = ROOT / "lib/xd-decomp"
PATCHES = ROOT / "port/patches/xd-decomp"
TREE = ROOT / "build/port/decomp"


def git(*args, cwd: Path, **kw):
    return subprocess.run(["git", *args], cwd=cwd, check=True, text=True, **kw)


def pinned_commit() -> str:
    return git("rev-parse", "HEAD", cwd=DECOMP, capture_output=True).stdout.strip()


def export(repo: Path, dest: Path) -> None:
    archive = subprocess.run(["git", "archive", "--format=tar", "HEAD"], cwd=repo,
                             check=True, capture_output=True).stdout
    dest.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(dest, filter="data")


def materialize(tree: Path) -> Path:
    if not (DECOMP / "configure.py").exists():
        sys.exit("lib/xd-decomp is not checked out: git submodule update --init --checkout lib/xd-decomp "
                 "&& git -C lib/xd-decomp submodule update --init extern/musyx")
    if not (DECOMP / "extern/musyx/include").exists():
        sys.exit("extern/musyx is missing: git -C lib/xd-decomp submodule update --init extern/musyx")
    patches = sorted(PATCHES.glob("*.patch"))
    stamp_value = pinned_commit() + "\n" + "\n".join(
        f"{p.name}:{hashlib.sha1(p.read_bytes()).hexdigest()}" for p in patches)
    stamp = tree.with_name(tree.name + ".stamp")
    if stamp.exists() and stamp.read_text() == stamp_value:
        return tree

    shutil.rmtree(tree, ignore_errors=True)
    stamp.unlink(missing_ok=True)
    tree.mkdir(parents=True)
    # Export committed content, not the working copy: a Windows checkout may
    # have CRLF line endings, and patches must apply to LF trees everywhere.
    export(DECOMP, tree)
    export(DECOMP / "extern/musyx", tree / "extern/musyx")
    # A private baseline commit lets port edits be diffed into patches.
    git("init", "-q", cwd=tree)
    git("config", "core.autocrlf", "false", cwd=tree)
    git("add", "-A", cwd=tree)
    git("-c", "user.name=port-tree", "-c", "user.email=port-tree@localhost",
        "-c", "commit.gpgsign=false", "commit", "-qm", f"xd-decomp {pinned_commit()}", cwd=tree)
    for patch in patches:
        git("apply", "--whitespace=nowarn", str(patch), cwd=tree)
        git("add", "-A", cwd=tree)
        git("-c", "user.name=port-tree", "-c", "user.email=port-tree@localhost",
            "-c", "commit.gpgsign=false", "commit", "-qm", patch.name, cwd=tree)
        print(f"applied {patch.name}")
    stamp.write_text(stamp_value)
    return tree


def refresh_patch(tree: Path, name: str) -> None:
    git("add", "-A", cwd=tree)
    diff = git("diff", "--cached", "--binary", "HEAD", cwd=tree, capture_output=True).stdout
    if not diff:
        sys.exit("no changes in the port tree")
    PATCHES.mkdir(parents=True, exist_ok=True)
    (PATCHES / name).write_text(diff)
    print(f"wrote {PATCHES / name}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tree", type=Path, default=TREE)
    parser.add_argument("--refresh-patch", metavar="NAME")
    args = parser.parse_args()
    if args.refresh_patch:
        refresh_patch(args.tree, args.refresh_patch)
    else:
        print(materialize(args.tree))
    return 0


if __name__ == "__main__":
    sys.exit(main())
