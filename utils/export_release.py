"""Build and export a McLightingIDF release from ESP8266 SDK 3.4."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
OTA = "McLighting-ESP8266-OTA.bin"
USB = "McLighting-ESP8266-USB.zip"
SECTOR = 4096


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def partitions(data):
    result = []
    for pos in range(0, len(data), 32):
        row = data[pos:pos + 32]
        if row == b"\xff" * 32:
            require(data[pos:] == b"\xff" * (len(data) - pos), "Invalid partition padding")
            break
        if row.startswith(b"\xeb\xeb"):
            require(row == b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(data[:pos]).digest(),
                    "Invalid partition digest")
            require(data[pos + 32:] == b"\xff" * (len(data) - pos - 32), "Invalid partition padding")
            break
        magic, kind, subtype, offset, size, name, flags = struct.unpack("<HBBII16sI", row)
        require(magic == 0x50AA and size > 0 and not (offset % SECTOR or size % SECTOR),
                "Invalid partition entry")
        result.append(dict(name=name.rstrip(b"\0").decode("ascii"), type=kind, subtype=subtype,
                           offset=offset, size=size, flags=flags))
    require(result and len({p["name"] for p in result}) == len(result), "Invalid partition names")
    return sorted(result, key=lambda p: p["offset"])


def package(plan, read, revision, dirty, channel):
    rows = dict(re.findall(r"^RELEASE_(\w+) (.+)$", plan, re.M))
    options = shlex.split(rows["FLASH"])
    require(len(options) == 6 and set(options[::2]) == {"--flash_mode", "--flash_freq", "--flash_size"},
            "Unsupported SDK flash arguments")
    opts = dict(zip(options[::2], options[1::2]))
    capacity = int(rows["SIZE"], 0)
    match = re.fullmatch(r"(\d+)MB", opts["--flash_size"])
    require(match and int(match[1]) * 1024**2 == capacity, "Inconsistent flash sizes")
    require(opts["--flash_mode"] in ("qio", "qout", "dio", "dout")
            and opts["--flash_freq"] in ("20m", "26m", "40m", "80m"), "Unsupported flash parameters")
    boot, table, app = shlex.split(rows["REQUIRED"])
    required = {boot: "bootloader", table: "partition_table", app: "application"}
    require(len(required) == 3, "Missing distinct required images")
    args = shlex.split(rows["IMAGES"])
    require(len(args) % 2 == 0 and set(required) <= set(args[1::2]), "Incomplete SDK flash plan")
    parts = partitions(read(table))
    end = 0
    for part in parts:
        require(end <= part["offset"] and part["offset"] + part["size"] <= capacity,
                "Overlapping or out-of-flash partitions")
        end = part["offset"] + part["size"]
    end = 0
    files, images = {}, []
    for address, path in sorted(zip(args[::2], args[1::2]), key=lambda item: int(item[0], 0)):
        offset = int(address, 0)
        data = read(path)
        erase_end = offset + ((len(data) + SECTOR - 1) // SECTOR) * SECTOR
        require(data and offset >= end and offset % SECTOR == 0 and erase_end <= capacity,
                f"Invalid or overlapping erase range: {path}")
        end = erase_end
        overlaps = [p for p in parts if offset < p["offset"] + p["size"] and erase_end > p["offset"]]
        role = required.get(path)
        if role in ("bootloader", "partition_table"):
            require(not overlaps, f"System image touches partition: {path}")
        else:
            require(len(overlaps) == 1 and offset == overlaps[0]["offset"]
                    and erase_end <= offset + overlaps[0]["size"], f"Image escapes partition: {path}")
            p = overlaps[0]
            if role == "application":
                require(p["type"] == 0 and all(len(data) <= slot["size"] for slot in parts
                        if slot["type"] == 0 and 16 <= slot["subtype"] <= 31), "Application does not fit OTA slots")
            else:
                role = {(1, 0): "ota_data_initial", (1, 1): "phy_init"}.get((p["type"], p["subtype"]))
                require(role, f"Unexpected supplemental image: {path}")
                if role == "ota_data_initial":
                    require(data == b"\xff" * len(data), "OTA metadata is not blank")
        name = path.replace("\\", "/").rsplit("/", 1)[-1]
        require(re.fullmatch(r"[A-Za-z0-9_.-]+\.bin", name) and name not in files, "Unsafe or duplicate ZIP name")
        files[name] = data
        images.append(dict(role=role, file=name, offset=offset, size=len(data),
                           erase_end=erase_end, sha256=sha(data)))
    roles = [image["role"] for image in images]
    require(len(roles) == len(set(roles)), "Duplicate image role")
    if any(p["type"] == 1 and p["subtype"] == 0 for p in parts):
        require("ota_data_initial" in roles, "Missing initial OTA metadata")
    require(rows["PHY"] in ("yes", "no") and ("phy_init" in roles) == (rows["PHY"] == "yes"),
            "PHY initialization image does not match SDK configuration")
    version = rows["VERSION"]
    require(re.fullmatch(r"\d+\.\d+\.\d+", version), "Invalid firmware version")
    manifest = dict(format_version=1, product="McLightingIDF", chip="esp8266", firmware_version=version,
                    git_revision=revision, dirty=dirty, channel=channel, flash_size_bytes=capacity,
                    sector_size=SECTOR, flash_mode=opts["--flash_mode"], flash_frequency=opts["--flash_freq"],
                    partitions=parts, images=images)
    return manifest, files, read(app)


def git(*args):
    return subprocess.check_output(["git", "-c", f"safe.directory={ROOT.as_posix()}", *args], cwd=ROOT)


def state():
    return (git("rev-parse", "HEAD").decode().strip(),
            git("status", "--porcelain", "--untracked-files=all"),
            git("diff", "--binary", "HEAD"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--channel", choices=("stable", "prerelease"), default="prerelease")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    require(args.jobs > 0, "Jobs must be positive")
    before = state()
    revision, status, _ = before
    dirty = bool(status)
    require(args.channel != "stable" or not dirty, "Stable requires a clean Git tree")
    parent = ROOT / ".scratch"
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="fw-build-", dir=parent) as tmp:
        build = Path(tmp)
        make_path = build.as_posix()
        if os.name == "nt":
            make_path = "/" + make_path[0].lower() + make_path[2:]
        command = ["make", f"-j{args.jobs}", "release-sdk-plan", f"BUILD_DIR_BASE:={make_path}"]
        log = parent / "fw-release-last-build.log"
        with log.open("wb") as stream:
            subprocess.run(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT, check=True)
        require(state() == before, "Git state changed during build")
        def read(path):
            if os.name == "nt" and re.match(r"^/[a-zA-Z]/", path):
                path = path[1] + ":" + path[2:]
            p = Path(path).resolve()
            require(p.parent == build.resolve() or p.parent == build.resolve() / "bootloader",
                    f"Image outside fresh build: {p}")
            return p.read_bytes()
        manifest, files, ota = package(log.read_text(encoding="utf-8", errors="replace"), read,
                                       revision, dirty, args.channel)
        output = ROOT / "releases" / f"v{manifest['firmware_version']}-{args.channel}-{revision[:12]}"
        output.parent.mkdir(exist_ok=True)
        require(not output.exists(), f"Release already exists: {output}")
        with tempfile.TemporaryDirectory(dir=output.parent) as staging:
            stage = Path(staging) / "bundle"
            stage.mkdir()
            (stage / OTA).write_bytes(ota)
            with zipfile.ZipFile(stage / USB, "w", zipfile.ZIP_DEFLATED) as archive:
                files["manifest.json"] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode()
                for name, data in sorted(files.items()):
                    archive.writestr(zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
            (stage / "SHA256SUMS.txt").write_text(
                "".join(f"{sha((stage / name).read_bytes())}  {name}\n" for name in (OTA, USB)), encoding="ascii")
            stage.rename(output)
        print(output)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError, OSError, struct.error, subprocess.CalledProcessError) as error:
        raise SystemExit(f"Export failed: {error}")
