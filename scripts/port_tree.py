#!/usr/bin/env python3
"""Materialize the patched decomp tree used by native-port builds.

Copies the pinned lib/xd-decomp checkout (including extern/musyx) to a
disposable tree, then applies one patch series in name order:

  guest  port/patches/xd-decomp-guest -> build/port/decomp-guest (guest model;
         MWCC dialect fixes guarded by XD_GUEST_MODEL)
  host   port/patches/xd-decomp       -> build/port/decomp (superseded host
         model; changes guarded by TARGET_PC)

The submodule itself is never modified. MWCC never defines either guard, so the
original build stays byte-identical.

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
SERIES = {
    "guest": (ROOT / "port/patches/xd-decomp-guest", ROOT / "build/port/decomp-guest"),
    "host": (ROOT / "port/patches/xd-decomp", ROOT / "build/port/decomp"),
}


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


def materialize(tree: Path, patches_dir: Path) -> Path:
    if not (DECOMP / "configure.py").exists():
        sys.exit("lib/xd-decomp is not checked out: git submodule update --init --checkout lib/xd-decomp "
                 "&& git -C lib/xd-decomp submodule update --init extern/musyx")
    if not (DECOMP / "extern/musyx/include").exists():
        sys.exit("extern/musyx is missing: git -C lib/xd-decomp submodule update --init extern/musyx")
    patches = sorted(patches_dir.glob("*.patch"))
    stamp = tree.with_name(tree.name + ".stamp")
    if stamp.exists() and stamp.read_text() == stamp_value(patches):
        return tree
    if (tree / ".git").exists():
        dirty = git("status", "--porcelain", cwd=tree, capture_output=True).stdout.strip()
        if dirty:
            sys.exit(f"{tree} has unsaved edits; save them with --refresh-patch NNNN-name.patch "
                     "or discard them before rebuilding the tree")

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
    stamp.write_text(stamp_value(patches))
    return tree


def stamp_value(patches: list[Path]) -> str:
    return pinned_commit() + "\n" + "\n".join(
        f"{p.name}:{hashlib.sha1(p.read_bytes()).hexdigest()}" for p in patches)


def refresh_patch(tree: Path, patches_dir: Path, name: str) -> None:
    # Refreshing the newest patch again folds the new edits into it: reopen
    # its commit so the diff covers the earlier and the new edits.
    head = git("log", "-1", "--format=%s", cwd=tree, capture_output=True).stdout.strip()
    if head == name:
        git("reset", "-q", "--soft", "HEAD~1", cwd=tree)
    git("add", "-A", cwd=tree)
    diff = git("diff", "--cached", "--binary", "HEAD", cwd=tree, capture_output=True).stdout
    if not diff:
        sys.exit("no changes in the port tree")
    patches_dir.mkdir(parents=True, exist_ok=True)
    (patches_dir / name).write_bytes(diff.encode())
    # Commit it so the next --refresh-patch only captures later edits.
    git("-c", "user.name=port-tree", "-c", "user.email=port-tree@localhost",
        "-c", "commit.gpgsign=false", "commit", "-qm", name, cwd=tree)
    # The tree now matches the series, so keep it instead of rebuilding it.
    tree.with_name(tree.name + ".stamp").write_text(stamp_value(sorted(patches_dir.glob("*.patch"))))
    print(f"wrote {patches_dir / name}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--series", choices=sorted(SERIES), default="guest")
    parser.add_argument("--tree", type=Path, help="override the series' default tree")
    parser.add_argument("--refresh-patch", metavar="NAME")
    args = parser.parse_args()
    patches_dir, tree = SERIES[args.series]
    tree = args.tree or tree
    if args.refresh_patch:
        refresh_patch(tree, patches_dir, args.refresh_patch)
    else:
        print(materialize(tree, patches_dir))
    return 0


if __name__ == "__main__":
    sys.exit(main())
