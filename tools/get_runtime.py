"""Fetches ONNX Runtime and its parts for graphics cards, for this computer's system.

    python tools/get_runtime.py --to ../PicAnnotate-deps            every system
    python tools/get_runtime.py --to ../PicAnnotate-deps --cuda     also NVIDIA's part (150 to 240 MB)

Afterwards the folder holds

    onnxruntime/     include/ and lib/, to build with (ONNXRUNTIME_DIR)
    gpu/webgpu/      the part for every maker's cards (ONNXRUNTIME_WEBGPU_DIR)
    gpu/cuda/        the part for NVIDIA cards (ONNXRUNTIME_CUDA_DIR)

Every file is compared with the checksum below. A new version means new names and new
checksums here, and nowhere else.
"""
import argparse
import hashlib
import platform
import shutil
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

CORE = "https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/"
CUDA = "https://github.com/microsoft/onnxruntime/releases/download/plugin-ep-cuda%2Fv0.4.0/"
PYPI = "https://files.pythonhosted.org/packages/"

FILES = {
    "windows": {
        "onnxruntime": (CORE + "onnxruntime-win-x64-1.32.0.zip",
                        "aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127"),
        "webgpu": (PYPI + "0e/12/25312b2220bdf969a6cdc937e0faad9d6456cadbd602e88bced36f1011af/"
                          "onnxruntime_ep_webgpu-0.6.0-py3-none-win_amd64.whl",
                   "00853e242f74f4b9072e1620bce9222547c2f988265eb674b5749680c8d62fb9"),
        "cuda": (CUDA + "cuda_ep_cuda13_0.4.0_win-x64.zip",
                 "d49409c04f271cbc3a5171edea8da2344794c16e17b31731d7eac222c4a5646a"),
    },
    "linux": {
        "onnxruntime": (CORE + "onnxruntime-linux-x64-1.32.0.tgz",
                        "bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503"),
        "webgpu": (PYPI + "98/57/656e7b4071d754674fc9f749bcd9dc0229efc685b084ca71932a34d7cad4/"
                          "onnxruntime_ep_webgpu-0.6.0-py3-none-manylinux_2_28_x86_64.whl",
                   "791d991f2779ae23cdd273d4689413e798080cfa4b736012ec53da8cd14a7c79"),
        "cuda": (CUDA + "cuda_ep_cuda13_0.4.0_linux-x64.tar.gz",
                 "ca577e239b2070b189d40d649587e92c9e2420e3d3378e8ba1dcd5eb71b32c43"),
    },
    "mac": {
        "onnxruntime": (CORE + "onnxruntime-osx-arm64-1.32.0.tgz",
                        "8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043"),
        "webgpu": (PYPI + "b7/36/87398c782af00f7f49efbff0b2e17f650b22788939e9b440a3e576ff73db/"
                          "onnxruntime_ep_webgpu-0.6.0-py3-none-macosx_14_0_universal2.whl",
                   "a4cb7f57f74dcebf6b420413dbc6c7624fa8153ff546dbff2a21109935274cc5"),
    },
}
# What is taken out of each package: the libraries and the licences.
LIBRARIES = (".dll", ".so", ".dylib")
LICENCES = ("license", "thirdpartynotices.txt")


def this_system():
    system, machine = platform.system(), platform.machine().lower()
    name = {"Windows": "windows", "Linux": "linux", "Darwin": "mac"}.get(system)
    wanted = "arm64" if name == "mac" else "x86_64"
    if name is None or {"amd64": "x86_64", "aarch64": "arm64"}.get(machine, machine) != wanted:
        sys.exit(f"There is no ready ONNX Runtime here for {system} on {machine}.")
    return name


def checksum(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            digest.update(block)
    return digest.hexdigest()


def fetch(url, wanted, downloads):
    target = downloads / url.rsplit("/", 1)[1]
    if target.exists() and checksum(target) == wanted:
        print(f"  {target.name}: already here")
        return target
    print(f"  {target.name}: downloading from {url.split('/')[2]}", flush=True)
    part = target.with_name(target.name + ".part")
    with urllib.request.urlopen(url, timeout=120) as answer, open(part, "wb") as out:
        shutil.copyfileobj(answer, out, 1 << 20)
    found = checksum(part)
    if found != wanted:
        part.unlink()
        sys.exit(f"{target.name} is not the file it should be: its SHA-256 is {found}.")
    part.replace(target)
    return target


def unpack(archive, folder):
    if archive.suffix in (".zip", ".whl"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(folder)
    else:
        with tarfile.open(archive) as t:
            # Older versions of Python do not know the filter.
            safe = {"filter": "data"} if hasattr(tarfile, "data_filter") else {}
            t.extractall(folder, **safe)


def replace(new, target):
    """Puts the folder `new` where `target` is, which this script made before."""
    if target.exists():
        shutil.rmtree(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(str(new), str(target))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--to", required=True, type=Path)
    parser.add_argument("--downloads", type=Path, help="where to keep the packages (default: downloads/ in --to)")
    parser.add_argument("--system", choices=sorted(FILES), help="for another system than this one")
    parser.add_argument("--cuda", action="store_true", help="also the part for NVIDIA cards")
    parser.add_argument("--only-cuda", action="store_true", help="nothing but the part for NVIDIA cards")
    args = parser.parse_args()

    system = args.system or this_system()
    args.to.mkdir(parents=True, exist_ok=True)
    downloads = args.downloads or args.to / "downloads"
    downloads.mkdir(parents=True, exist_ok=True)
    parts = ["cuda"] if args.only_cuda else ["onnxruntime", "webgpu"] + (["cuda"] if args.cuda else [])
    if "cuda" in parts and "cuda" not in FILES[system]:
        sys.exit("There is no CUDA for this system.")

    for part in parts:
        print(f"{part} for {system}")
        archive = fetch(*FILES[system][part], downloads)
        with tempfile.TemporaryDirectory(dir=args.to) as scratch:
            inside = Path(scratch) / "inside"
            unpack(archive, inside)
            if part == "onnxruntime":
                # Its archive holds one folder, which is the kit.
                replace(next(p for p in inside.iterdir() if (p / "include").is_dir()), args.to / "onnxruntime")
                continue
            taken = Path(scratch) / part
            taken.mkdir()
            for file in inside.rglob("*"):
                # D3D12/ is for computers in developer mode only.
                if file.is_file() and file.parent.name != "D3D12" \
                        and (file.name.endswith(LIBRARIES) or file.name.lower() in LICENCES):
                    shutil.copy2(file, taken / file.name)
            if not any(f"onnxruntime_providers_{part}" in p.name for p in taken.iterdir()):
                sys.exit(f"{archive.name} holds no library for {part}.")
            replace(taken, args.to / "gpu" / part)
    print(f"Done: {args.to.resolve()}")


if __name__ == "__main__":
    main()
