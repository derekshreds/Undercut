"""Check the installed Linux executables and VST3s on their native architecture."""

import argparse
from hashlib import file_digest
import os
from pathlib import Path
import subprocess


ARCHITECTURES = {
    "x64": ("x86_64", 62),
    "arm64": ("aarch64", 183),
}


def verify(stage, arch):
    machine, elf_machine = ARCHITECTURES[arch]
    host = os.uname()
    if (host.sysname, host.machine) != ("Linux", machine):
        raise RuntimeError(f"Expected a native Linux {machine} host, found {host.sysname} {host.machine}.")

    bundles = sorted((stage / "VST3").glob("*.vst3"))
    if len(bundles) != 20:
        raise RuntimeError(f"Expected 20 installed VST3 bundles, found {len(bundles)}.")
    payloads = []
    for bundle in bundles:
        modules = list(bundle.glob(f"Contents/{machine}-linux/*.so"))
        if len(modules) != 1:
            raise RuntimeError(f"{bundle.name} must contain one {machine}-linux VST3 module.")
        payloads.append(modules[0])

    executables = [stage / name for name in ("Undercut", "Tools/Undercut Unpack", "Tools/Tide Render")]
    for path in (*executables, *payloads):
        if not path.is_file() or path.is_symlink() or path.resolve() != path:
            raise RuntimeError(f"Missing or unusable installed binary: {path}")
        if path in executables and not os.access(path, os.X_OK):
            raise RuntimeError(f"Installed command is not executable: {path}")
        with path.open("rb") as stream:
            header = stream.read(20)
            if header[:6] != b"\x7fELF\x02\x01" or int.from_bytes(header[18:20], "little") != elf_machine:
                raise RuntimeError(f"Wrong ELF architecture: {path}")
            stream.seek(0)
            checksum = file_digest(stream, "sha256").hexdigest()
        linked = subprocess.run(["ldd", path], capture_output=True, text=True, timeout=15)
        if linked.returncode or "not found" in linked.stdout + linked.stderr:
            raise RuntimeError(f"Unresolved Linux dependencies for {path}\n{linked.stdout}{linked.stderr}")
        print(f"{checksum}  {path.relative_to(stage)}")
    print(f"PASS 23 native Linux {machine} ELF payloads and their shared-library dependencies")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path)
    parser.add_argument("--arch", required=True, choices=ARCHITECTURES)
    args = parser.parse_args()
    verify(args.stage.resolve(strict=True), args.arch)
