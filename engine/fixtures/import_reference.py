import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import zipfile


def safe_relative(name):
    path = PurePosixPath(name)
    if path.is_absolute() or ".." in path.parts or "\\" in name or ":" in name:
        raise ValueError("Unsafe corpus member: " + name)
    return Path(*path.parts)


def verify_bytes(data, expected):
    if len(data) != expected["size_bytes"] or hashlib.sha256(data).hexdigest() != expected["sha256"]:
        raise ValueError("Corpus member does not match its pinned size/hash: " + expected["path"])


def main():
    parser = argparse.ArgumentParser(description="Offline, hash-verified reference import; never runs G-code.")
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    arguments = parser.parse_args()
    manifest = json.loads(Path(__file__).with_name("reference-corpora.json").read_text())
    digest = hashlib.sha256()
    if arguments.archive.stat().st_size != manifest["archive_size_bytes"]:
        raise ValueError("Reference archive size differs from the pinned release.")
    with arguments.archive.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    if digest.hexdigest() != manifest["archive_sha256"]:
        raise ValueError("Reference archive SHA-256 differs from the pinned release.")
    pair = manifest["selected_pair"]
    prefix = manifest["archive_prefix"]
    payloads = {}
    with zipfile.ZipFile(arguments.archive) as archive:
        for expected in [pair["input"], *pair["outputs"]]:
            name = expected["path"]
            safe_relative(name)
            if archive.getinfo(prefix + name).file_size != expected["size_bytes"]:
                raise ValueError("Unexpected uncompressed member size: " + name)
            data = archive.read(prefix + name)
            verify_bytes(data, expected)
            payloads[name] = data
        names = list(pair["metadata"])
        names += [
            item.filename.removeprefix(prefix) for item in archive.infolist()
            if item.filename.startswith(prefix + pair["profile_directory"]) and not item.is_dir()]
        for name in names:
            safe_relative(name)
            if archive.getinfo(prefix + name).file_size > 4 * 1024 * 1024:
                raise ValueError("Oversized reference metadata: " + name)
            payloads[name] = archive.read(prefix + name)
    provenance = {
        "repository": manifest["repository"],
        "revision": manifest["revision"],
        "archive_sha256": digest.hexdigest(),
        "verified_files": {name: hashlib.sha256(data).hexdigest()
                           for name, data in sorted(payloads.items())},
        "semantic_equivalence_verified": False,
        "printer_safety_verified": False,
    }
    payloads["contour-provenance.json"] = (json.dumps(provenance, indent=2) + "\n").encode("utf-8")
    output = arguments.output.resolve()
    for name, data in payloads.items():
        target = output / safe_relative(name)
        if target.is_symlink() or not target.resolve().is_relative_to(output):
            raise ValueError("Reference output escapes through a symlink: " + str(target))
        if target.exists() and target.read_bytes() != data:
            raise ValueError("Refusing to overwrite differing reference: " + str(target))
    for name, data in payloads.items():
        target = output / safe_relative(name)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    print(f"Verified one STL and three G-code artifacts plus metadata in {output}.")
    print("Identity/provenance only: semantic equivalence and printer safety are NOT established.")


if __name__ == "__main__":
    main()
