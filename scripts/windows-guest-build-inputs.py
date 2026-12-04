"""Fingerprint the tested Linux binaries independently of release display strings.

Replay the small part of the native Ninja build that consumes the two release
stamps. All remaining objects, libraries, compiler/linker options and resource
files come directly from the actual tested build. No build-tree file is modified.
"""

import argparse
import json
from pathlib import Path
import shlex
import subprocess
import tempfile

from windows_guest_identity import PROGRAMS, file_digest, package_inputs


# These translation units display the application version or source revision.
# A new unlisted use can only cause a conservative rebuild on version changes.
OBJECTS = (
    "core/CMakeFiles/drc_host.dir/drh/version.cpp.o",
    "app/CMakeFiles/barista_cli.dir/cli/cli.cpp.o",
    "app/CMakeFiles/barista-service.dir/service/main.cpp.o",
    "app/CMakeFiles/barista-service.dir/service/service.cpp.o",
)
ARCHIVES = ("core/libdrc_host.a", "app/libbarista_cli.a")


def segments(command):
    parts = [[]]
    for word in shlex.split(command):
        if word == "&&":
            parts.append([])
        else:
            parts[-1].append(word)
    return parts


def replay(build, commands, work, version, revision):
    redirected = {output: str(work / output) for output in (*OBJECTS, *ARCHIVES, *PROGRAMS.values())}
    stamps = {
        "-DBARISTA_VERSION_STRING": f'-DBARISTA_VERSION_STRING="{version}"',
        "-DBARISTA_SOURCE_REVISION": f'-DBARISTA_SOURCE_REVISION="{revision}"',
    }
    for path in redirected.values():
        Path(path).parent.mkdir(parents=True, exist_ok=True)
    for output in OBJECTS:
        (args,) = segments(commands[output])
        args = [stamps.get(arg.partition("=")[0], arg) for arg in args]
        args[args.index("-o") + 1] = redirected[output]
        if "-MF" in args:
            args[args.index("-MF") + 1] = redirected[output] + ".d"
        subprocess.run(args, cwd=build, check=True)
    for output in ARCHIVES:
        # ar qc appends; each replay must link only this run's objects.
        Path(redirected[output]).unlink(missing_ok=True)
        steps = segments(commands[output])
        (create,) = [args for args in steps if "qc" in args and output in args]
        (index,) = [args for args in steps if len(args) == 2 and args[1] == output]
        for args in (create, index):
            subprocess.run([redirected.get(arg, arg) for arg in args], cwd=build, check=True)
    for output in PROGRAMS.values():
        (link,) = [args for args in segments(commands[output]) if "-o" in args and output in args]
        subprocess.run([redirected.get(arg, arg) for arg in link], cwd=build, check=True)
    return {path: file_digest(redirected[target]) for path, target in PROGRAMS.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path, help="tested native CMake/Ninja build directory")
    parser.add_argument("--package", required=True, type=Path, help="tested Barista DEB from this build")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--legacy-package", type=Path, action="append", default=[],
                        help="older tested DEB to prove compatible when its guest programs match")
    args = parser.parse_args()
    build = args.build.resolve(strict=True)
    commands = {entry["output"]: entry["command"] for entry in json.loads(subprocess.check_output(
        ["ninja", "-t", "compdb"], cwd=build))}
    proof = {"schema": 1, "packages": {}}
    stamps = {}
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        for package in (args.package, *args.legacy_package):
            digest = file_digest(package)
            if digest in proof["packages"]:
                continue
            metadata, _, runtime = package_inputs(package)
            key = (metadata["version"], metadata["revision"])
            native = {name: runtime["payload"][name]["sha256"] for name in PROGRAMS}
            if package == args.package and any(file_digest(build / target) != native[name]
                                               for name, target in PROGRAMS.items()):
                parser.error("tested build tree and DEB contain different Linux guest programs")
            if key not in stamps:
                stamps[key] = replay(build, commands, work, *key)
            if native != stamps[key]:
                if package == args.package:
                    parser.error("replaying the tested compilation did not reproduce its guest executables")
                print(f"Skipping {package}: its guest programs differ beyond release stamps.", flush=True)
                continue
            if not proof["packages"]:
                normalized = replay(build, commands, work, "0.0.0", "0" * 40)
            proof["packages"][digest] = normalized
    args.output.write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
