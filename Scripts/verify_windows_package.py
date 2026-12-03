"""Check Windows release PE types, CPU architecture and optional native host."""

import argparse
import ctypes
import hashlib
import json
from pathlib import Path
import struct
import sys


MACHINES = {"x64": 0x8664, "arm64": 0xAA64}
VST_DIRECTORIES = {"x64": "x86_64-win", "arm64": "arm64-win"}
MODULES = {
    "Alloy Saturator", "Beacon Limiter", "Contour EQ", "Crest Transient", "Drift Pad",
    "Echo Delay", "Ember Synth", "Grain Crusher", "Halo Reverb", "Meridian",
    "Orbit Chorus", "Parallax", "Pendulum Pan", "Press Compressor", "Prism Multiband",
    "Pulse Duck", "Spectral EQ", "Sweep Flanger", "Tide Rider", "Vector Poly",
}


def pe_header(path):
    with path.open("rb") as image:
        dos = image.read(64)
        if len(dos) < 64 or dos[:2] != b"MZ":
            raise ValueError(f"{path} has no DOS header")
        offset = struct.unpack_from("<I", dos, 60)[0]
        if offset < 64:
            raise ValueError(f"{path} has an invalid PE header offset")
        image.seek(offset)
        header = image.read(26)
        if len(header) < 26 or header[:4] != b"PE\0\0":
            raise ValueError(f"{path} has no complete PE header")
        machine, sections = struct.unpack_from("<HH", header, 4)
        optional_size, flags, magic = struct.unpack_from("<HHH", header, 20)
        image.seek(0, 2)
        if not sections or optional_size < 112 or offset + 24 + optional_size + 40 * sections > image.tell():
            raise ValueError(f"{path} has truncated PE image headers")
        if magic != 0x20B or not flags & 0x0002:
            raise ValueError(f"{path} is not an executable PE32+ image")
        return machine, bool(flags & 0x2000)


def check_image(path, architecture, dll=None):
    machine, is_dll = pe_header(path)
    if machine != MACHINES[architecture]:
        raise ValueError(f"{path} has machine 0x{machine:04X}. Expected {architecture}.")
    if dll is not None and is_dll != dll:
        expected = "a VST3 DLL" if dll else "a standalone executable"
        raise ValueError(f"{path} must be {expected}")
    with path.open("rb") as image:
        digest = hashlib.sha256()
        for block in iter(lambda: image.read(1024 * 1024), b""):
            digest.update(block)
    return {"machine": f"0x{machine:04X}", "type": "dll" if is_dll else "exe", "sha256": digest.hexdigest()}


def check_native_host(architecture):
    if sys.platform != "win32":
        raise ValueError("Native execution checks require a Windows host")
    if getattr(ctypes.WinDLL("ntdll"), "wine_get_version", None) is not None:
        raise ValueError("Wine cannot provide a native Windows host result")
    system = ctypes.WinDLL("kernel32", use_last_error=True)
    current = system.GetCurrentProcess
    current.argtypes = []
    current.restype = ctypes.c_void_p
    machine_type = ctypes.POINTER(ctypes.c_ushort)
    identify = system.IsWow64Process2
    identify.argtypes = [ctypes.c_void_p, machine_type, machine_type]
    identify.restype = ctypes.c_int
    emulated_machine, native_machine = ctypes.c_ushort(), ctypes.c_ushort()
    if not identify(current(), ctypes.byref(emulated_machine), ctypes.byref(native_machine)):
        raise ctypes.WinError(ctypes.get_last_error())
    if native_machine.value != MACHINES[architecture]:
        raise ValueError(f"Windows host machine is 0x{native_machine.value:04X}. Expected {architecture}.")
    return {"machine": f"0x{native_machine.value:04X}", "os": "Windows"}


def check_stage(stage, architecture):
    vst = stage / "VST3"
    modules = {bundle.stem: bundle for bundle in vst.glob("*.vst3")}
    if modules.keys() != MODULES:
        missing = ", ".join(sorted(MODULES - modules.keys())) or "none"
        extra = ", ".join(sorted(modules.keys() - MODULES)) or "none"
        raise ValueError(f"Unexpected VST3 suite. Missing modules are {missing}. Extra modules are {extra}.")
    records = {}
    for path in ("Undercut.exe", "Tools/Tide Render.exe", "Tools/Undercut Unpack.exe", "Tools/Undercut Project Files.exe"):
        records[path] = check_image(stage / path, architecture, dll=False)
    for bundle in sorted(modules.values()):
        contents = bundle / "Contents"
        payload = contents / VST_DIRECTORIES[architecture] / bundle.name
        binaries = set(contents.glob("*-win/*.vst3"))
        if binaries != {payload}:
            raise ValueError(f"{bundle} must contain exactly its {architecture} VST3 payload")
        records[payload.relative_to(stage).as_posix()] = check_image(payload, architecture, dll=True)
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("architecture", type=str.lower, choices=MACHINES)
    targets = parser.add_mutually_exclusive_group(required=True)
    targets.add_argument("--stage", type=Path, help="check the entire staged Undercut release")
    targets.add_argument("--images", type=Path, nargs="+", help="inspect individual Windows images")
    parser.add_argument("--validator", type=Path, help="also check the Steinberg validator executable")
    parser.add_argument("--native-host", action="store_true", help="require Windows on the target CPU")
    parser.add_argument("--report", type=Path, help="write a new JSON report")
    args = parser.parse_args()
    try:
        host = check_native_host(args.architecture) if args.native_host else None
        records = (check_stage(args.stage, args.architecture) if args.stage else
                   {str(path): check_image(path, args.architecture) for path in args.images})
        report = {"architecture": args.architecture, "native_host": host, "images": records}
        if args.validator:
            report["validator"] = check_image(args.validator, args.architecture, dll=False)
        encoded = json.dumps(report, indent=2, sort_keys=True) + "\n"
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            with args.report.open("x", encoding="utf-8") as output:
                output.write(encoded)
        elif not args.stage:
            print(encoded, end="")
        print(f"Verified {len(records)} {args.architecture} PE images.")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
