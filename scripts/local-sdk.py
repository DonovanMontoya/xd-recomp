#!/usr/bin/env python3
"""Unpack Ubuntu development packages locally without installing system packages."""

from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PACKAGES = """
libxi-dev libxrandr-dev libasound2-dev libpulse-dev libudev-dev
libxkbcommon-dev libwayland-dev libx11-dev libxext-dev libxfixes-dev
libxrender-dev libxcursor-dev libxinerama-dev libxss-dev libxtst-dev
libegl-dev libgl-dev libglx-dev libopengl-dev libbluetooth-dev
libsystemd-dev libdecor-0-dev libdbus-1-dev wayland-protocols
libxau-dev libxdmcp-dev libxcb1-dev x11proto-dev libpthread-stubs0-dev
""".split()


def main():
    packages = ROOT / ".cache/sdk-packages"
    sdk = ROOT / ".cache/sdk"
    packages.mkdir(parents=True, exist_ok=True)
    sdk.mkdir(parents=True, exist_ok=True)
    subprocess.run(["apt-get", "download", *PACKAGES], cwd=packages, check=True)
    for package in sorted(packages.glob("*.deb")):
        subprocess.run(["dpkg-deb", "-x", str(package), str(sdk)], check=True)
    # Development packages contain linker symlinks whose runtime targets are
    # already installed on the host. Resolve those without copying system libs.
    arch = subprocess.check_output(["dpkg-architecture", "-qDEB_HOST_MULTIARCH"], text=True).strip()
    for link in list(sdk.rglob("*")):
        if link.is_symlink() and not link.exists():
            target = link.readlink()
            for directory in (Path("/usr/lib") / arch, Path("/lib") / arch):
                candidate = directory / target.name
                if candidate.is_file():
                    link.unlink()
                    link.symlink_to(candidate)
                    break
    print(f"Local SDK: {sdk}")
    print("./xd runtime detects this SDK automatically.")


if __name__ == "__main__":
    main()
