"""Verify the approved examples in a staged Undercut release."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory


SOURCE_INDEX = Path(__file__).resolve().parents[1] / "Assets/Examples/Packaged/SHA256SUMS"
INDEX_ENTRY = re.compile(r"([0-9a-f]{64})  ([A-Za-z0-9][A-Za-z0-9 -]*[.]undercutpack)")


def checksum(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def approved_archives():
    approved = {}
    folded_names = set()
    for line in SOURCE_INDEX.read_text(encoding="utf-8").splitlines():
        entry = INDEX_ENTRY.fullmatch(line)
        if not entry:
            raise ValueError(f"Invalid packaged example entry: {line!r}")
        digest, name = entry.groups()
        if name.casefold() in folded_names:
            raise ValueError(f"Duplicate packaged example name: {name}")
        approved[name] = digest
        folded_names.add(name.casefold())
    if not approved:
        raise ValueError("The packaged example index is empty.")
    return approved


def run(*args):
    command = [str(arg) for arg in args]
    output = subprocess.run(command, capture_output=True, encoding="utf-8", errors="replace", timeout=180)
    if output.returncode:
        raise ValueError(f"{Path(args[0]).name} failed for {args[2]}\n{output.stdout}{output.stderr}")
    return output.stdout


def open_project(package, app, unpack, vst_folder):
    package_info = dict(line.split("\t", 1) for line in run(unpack, "verify", package).splitlines() if "\t" in line)
    profile = package_info.get("Profile")
    if profile not in {"working", "full"} or package_info.get("Missing or changed assets") != "no":
        raise ValueError(f"Incomplete or unrecognized portable archive: {package.name}")

    with TemporaryDirectory(prefix="Undercut packaged example ") as directory:
        work = Path(directory)
        destination = work / "Editable copy"
        run(unpack, "extract", package, destination)
        manifest = (destination / package_info["Manifest"]).resolve(strict=True)
        if manifest.parent != destination.resolve() or manifest.suffix.lower() != ".undercut":
            raise ValueError(f"Invalid restored project manifest: {package.name}")
        graph_path = work / "Channel graph.json"
        run(app, "--latency-report", manifest, "--output", graph_path, "--vst-folder", vst_folder)
        graph = json.loads(graph_path.read_text(encoding="utf-8"))
        channels = graph.get("channels")
        if not isinstance(channels, list) or len(channels) < 2 or graph.get("errors"):
            raise ValueError(f"The restored project did not build a valid channel graph: {package.name}")
        return {"profile": profile, "channels": len(channels)}


def verify(examples, app=None, unpack=None, vst_folder=None):
    rows = {}
    for name, digest in approved_archives().items():
        package = examples / name
        if package.is_symlink() or not package.is_file() or checksum(package) != digest:
            raise ValueError(f"The installed archive is missing or differs from the approved copy: {package}")
        info = open_project(package, app, unpack, vst_folder) if app else {}
        if info and checksum(package) != digest:
            raise ValueError(f"Opening the project modified the installed archive: {package}")
        rows[name] = {"sha256": digest, **info}
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("examples", type=Path, help="installed Example Projects directory")
    parser.add_argument("--app", type=Path, help="native Undercut executable")
    parser.add_argument("--unpack", type=Path, help="native Undercut Unpack executable")
    parser.add_argument("--vst-folder", type=Path, help="installed VST3 folder")
    parser.add_argument("--report", type=Path, help="write a new JSON report")
    args = parser.parse_args()
    native = (args.app, args.unpack, args.vst_folder)
    if any(native) and not all(native):
        parser.error("Provide --app, --unpack and --vst-folder together to open the examples.")
    try:
        app_sha = checksum(args.app) if args.app else None
        rows = verify(args.examples, *native)
        if args.app and checksum(args.app) != app_sha:
            raise ValueError("The Undercut executable changed during the example check.")
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            with args.report.open("x", encoding="utf-8") as stream:
                json.dump({"appSHA256": app_sha, "examples": rows}, stream, indent=2)
                stream.write("\n")
        action = "verified and opened" if args.app else "verified"
        print(f"PASS {len(rows)} approved packaged examples {action}.")
    except (KeyError, OSError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
