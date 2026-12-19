#!/usr/bin/env python3
"""Reconstruct the v1 QMF and hybrid tables from public reference windows.

    python tools/generate_rosella_kernels.py --public --fetch --check -o public.npz
    python tools/generate_rosella_kernels.py --sbr-header aacsbrdata.h -o rank4.npz

The public model uses FFmpeg n7.1 and FDK AAC v2.0.3. Only --check and
--from-analysis read the bundled archive. The generated QMF coefficients
are numerical approximations and have different hashes from the runtime
resource.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re
from urllib.request import Request, urlopen

import numpy as np


REFERENCE = Path(__file__).resolve().parents[1] / "data" / "rosella_kernels.npz"
SBR_URL = "https://raw.githubusercontent.com/FFmpeg/FFmpeg/n7.1/libavcodec/aacsbrdata.h"
SBR_SHA256 = "EEA9C19D1DFD7ADEA5A95FF37E5B1ACCFD7BD00AE2FCAA4BDE63308E37BEECB8"
HYBRID_URL = "https://raw.githubusercontent.com/mstorsjo/fdk-aac/v2.0.3/libFDK/src/FDK_hybrid.cpp"
HYBRID_SHA256 = "37A00228D21693E71C9519BAFF582AA61609E9746FD6BBD955F1CF8B8A34D23B"
SOURCE_DIR = REFERENCE.parents[1] / "output/qmf-inverse-evidence"


def source_file(directory: Path, url: str, digest: str, fetch: bool) -> Path:
    path = directory / url.rsplit("/", 1)[-1]
    if not path.exists() and fetch:
        request = Request(url, headers={
            "User-Agent": "JustOneCacophony/1.0 (QMF reproducibility check)"})
        with urlopen(request, timeout=30) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest().upper() != digest:
            raise ValueError(f"unexpected SHA-256 for {url}")
        directory.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as output:
            output.write(data)
    elif not path.exists():
        raise FileNotFoundError(f"missing {path}, use --fetch to cache the public inputs")
    elif hashlib.sha256(path.read_bytes()).hexdigest().upper() != digest:
        raise ValueError(f"unexpected SHA-256 for {path}")
    return path


def load_kernel(path: Path) -> np.ndarray:
    """Read [band, real/imag, lag, output phase] in little-endian float32."""
    spec = None
    if path.suffix.lower() == ".json":
        spec = json.loads(path.read_text(encoding="utf-8"))["kernel"]
        raw = path.parent / spec["file"]
        if not raw.is_file():
            # A relocated manifest can still contain an absolute Windows path.
            raw = path.parent / PureWindowsPath(spec["file"]).name
        path = raw

    data = path.read_bytes()
    if len(data) % (64 * 2 * 64 * 4):
        raise ValueError("incomplete float32 synthesis kernel")
    kernel = np.frombuffer(data, dtype="<f4").reshape(64, 2, -1, 64)
    if spec is not None:
        if tuple(spec["shape"]) != kernel.shape:
            raise ValueError(f"kernel shape disagrees with manifest: {kernel.shape}")
        if ("sha256" in spec
                and hashlib.sha256(data).hexdigest() != spec["sha256"].lower()):
            raise ValueError("kernel SHA-256 disagrees with manifest")
    return kernel


def analysis_from_sbr_header(path: Path) -> np.ndarray:
    """Build the v1 analysis model from the public 640-sample SBR window."""
    source = path.read_bytes()
    if hashlib.sha256(source).hexdigest().upper() != SBR_SHA256:
        raise ValueError(f"expected the unmodified header from {SBR_URL}")
    table = source.decode("utf-8").split("sbr_qmf_window_us)[640] = {", 1)[1]
    values = re.findall(r"Q31\(\s*([-0-9.]+)f\)", table.split("};", 1)[0])
    window = np.array(values, dtype=np.float32)
    # Undo the two sign exceptions documented above FFmpeg's window.
    window[[384, 512]] *= -1
    signs = np.where(np.arange(10) % 2, -1, 1).astype(np.float32)
    return window.reshape(10, 64).T[::-1] * signs / np.float32(128)


def kernel_from_analysis(coefficients: np.ndarray) -> np.ndarray:
    """Modulate the matched synthesis window in the v1 phase convention.

    For the symmetric public window this implements 256 * M.T @ P,
    where M stacks analysis lags and P selects the 577-sample delay.
    """
    a = np.asarray(coefficients, dtype=np.float64)
    if a.shape != (64, 10):
        raise ValueError(f"expected analysis coefficients [64,10], got {a.shape}")

    # A[63-p,l] = (-1)**l * c[p+64*l] / 128. Reverse the phase order
    # and use -2 * (-1)**l * c[p+64*l] for the synthesis window.
    window = -256.0 * a[::-1].T
    theta = (np.arange(64) + 0.5) * np.pi / 128.0
    phase = np.arange(64)
    lag = np.arange(10)[:, None]
    # On odd lags, exp(j * 128 * theta[k]) supplies j * (-1)**k.
    slope = 128 * (lag % 2) - 2 * phase - 1
    response = window * np.exp(1j * theta[:, None, None] * slope)
    return np.stack((response.real, response.imag), axis=1).astype("<f4")


def factorize(kernel: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Apply a rank-4 SVD per phase to the first ten slot lags."""
    if (kernel.ndim != 4 or kernel.shape[:2] != (64, 2)
            or kernel.shape[2] < 10 or kernel.shape[3] != 64):
        raise ValueError(f"expected [64,2,at least 10,64], got {kernel.shape}")
    kernel = kernel[:, :, :10, :]
    if not np.isfinite(kernel).all():
        raise ValueError("non-finite synthesis coefficients")

    rank = 4
    basis = np.empty((64, rank, 128), dtype="<f8")
    taps = np.empty((64, 10, rank), dtype="<f8")
    for phase in range(64):
        matrix = kernel[:, :, :, phase].transpose(2, 0, 1).reshape(10, 128)
        u, singular, vh = np.linalg.svd(matrix.astype(np.float64), full_matrices=False)
        basis[phase] = vh[:rank]
        taps[phase] = u[:, :rank] * singular[:rank]
    return basis, taps


def hybrid_tables(path: Path) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Build the 8+4+4 analysis and signed recombination in v1 band order."""
    source = path.read_bytes()
    if hashlib.sha256(source).hexdigest().upper() != HYBRID_SHA256:
        raise ValueError(f"expected the unmodified source from {HYBRID_URL}")
    text = source.decode("utf-8")
    half = np.array(re.findall(r"#define HYB_COEF8_[0-6] \(([-0-9.]+)f\)", text),
                    dtype=np.float32)
    block = text.split("HybFilterCoef4[13] = {", 1)[1].split("};", 1)[0]
    four = np.array(re.findall(r"FL2FXCONST_HTB\(([-0-9.]+)f\)", block), dtype=np.float32)
    eight = np.concatenate((half, half[-2::-1]))
    if eight.size != 13 or four.size != 13:
        raise ValueError("expected two 13-tap prototypes")

    # Work in cycles per QMF hop. Take one period of child bins centred
    # on (p + 1/2) / 2. Ties prefer positive frequency, then lower parent.
    children = []
    for p, count in enumerate((8, 4, 4)):
        first = (2 * p - 1) * count // 4
        for n in range(first, first + count):
            freq = (n + 0.5) / count
            children.append((abs(freq), freq < 0, p, n % count))
    children.sort()

    def rotation(units, count):
        # exp(j*pi*units/count) with exact zeros on the axes.
        angle = np.pi * units / count
        c, s = np.cos(angle).astype(np.float32), np.sin(angle).astype(np.float32)
        c[units % count == count // 2] = 0
        s[units % count == 0] = 0
        return c, s

    d = np.arange(-6, 7)
    low = np.zeros((3, 2, 13, 16, 2), dtype="<f4")
    parents = []
    conjugated = []
    for band, (_, negative, p, q) in enumerate(children):
        parents.append(p)
        if negative:
            conjugated.append(band)
        # Round the half-bin pre-rotation before applying the integer bin.
        count, g = (8, eight) if p == 0 else (4, four)
        c, s = rotation(d, count)
        x, y = g * c, g * s
        c, s = rotation(2 * q * d, count)
        real, imag = x * c - y * s, x * s + y * c
        low[p, 0, :, band, 0] = low[p, 1, :, band, 1] = real
        low[p, 0, :, band, 1] = imag
        low[p, 1, :, band, 0] = -imag
    low[low == 0] = 0  # Normalize zeros before conjugating the whole output.
    low[:, :, :, conjugated, 1] *= -1

    parents.extend(range(3, 64))
    indices = np.asfortranarray(
        [(b, i, p, i) for b, p in enumerate(parents) for i in (0, 1)], dtype="<i2")
    values = np.ones((77, 2), dtype="<f4")
    values[conjugated, 1] = -1
    return low, indices, values.ravel()


def public_tables(directory: Path, fetch: bool = False) -> dict[str, np.ndarray]:
    """Construct all seven v1 members without opening the runtime NPZ."""
    sbr = source_file(directory, SBR_URL, SBR_SHA256, fetch)
    hybrid = source_file(directory, HYBRID_URL, HYBRID_SHA256, fetch)
    analysis = analysis_from_sbr_header(sbr)
    low, indices, values = hybrid_tables(hybrid)
    basis, taps = factorize(kernel_from_analysis(analysis))
    return {
        "format_version": np.array([1], dtype="<i4"),
        "qmf_analysis_coefficients": np.ascontiguousarray(analysis),
        "hybrid_analysis_low_kernel": low,
        "hybrid_synthesis_indices": indices,
        "hybrid_synthesis_values": values,
        "qmf_synthesis_basis": basis,
        "qmf_synthesis_taps": taps,
    }


def check_reference(tables: dict[str, np.ndarray], *, exact: bool) -> dict:
    """Compare all requested members, treating the QMF factors as one operator."""
    with np.load(REFERENCE, allow_pickle=False) as archive:
        ref = {name: archive[name] for name in tables}
    identical = []
    for name, value in tables.items():
        if value.shape != ref[name].shape or value.dtype != ref[name].dtype:
            raise ValueError(f"unexpected shape or dtype for {name}")
        if value.tobytes() == ref[name].tobytes():
            identical.append(name)
        elif exact or name == "format_version" or name.startswith("hybrid_"):
            raise ValueError(f"byte mismatch for {name}")

    # Singular vectors can rotate or change signs between LAPACK builds.
    def matrix(bank):
        return bank["qmf_synthesis_taps"] @ bank["qmf_synthesis_basis"]

    delta = np.abs(matrix(tables) - matrix(ref))
    error = float(np.max(delta))
    if not np.isfinite(error) or error > 3e-7:
        raise ValueError(f"QMF synthesis error {error} exceeds 3e-7")
    report = {"byte_identical": identical, "max_synthesis_error": error}
    name = "qmf_analysis_coefficients"
    if name in tables:
        error = float(np.max(np.abs(tables[name] - ref[name])))
        if not np.isfinite(error) or error > 5e-10:
            raise ValueError(f"QMF analysis error {error} exceeds 5e-10")
        report["max_analysis_error"] = error
    return report


def main() -> None:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--public", action="store_true", help="build all seven archive members")
    source.add_argument("--kernel", type=Path, help="factorize a float32 kernel or its JSON manifest")
    source.add_argument("--from-analysis", action="store_true",
                        help="generate two factors from the bundled analysis coefficients")
    source.add_argument("--sbr-header", type=Path,
                        help="generate two factors from FFmpeg n7.1 aacsbrdata.h alone")
    parser.add_argument("--sources", type=Path, default=SOURCE_DIR, help="public source directory")
    parser.add_argument("--fetch", action="store_true", help="download missing pinned public inputs")
    parser.add_argument("-o", "--output", type=Path, help="new NPZ file")
    parser.add_argument("--check", action="store_true",
                        help="compare with the bundled tables, requiring exact bytes for --kernel")
    args = parser.parse_args()
    if not args.output and not args.check:
        parser.error("specify --output or --check")
    if args.fetch and not args.public:
        parser.error("--fetch requires --public")

    try:
        if args.public:
            tables = public_tables(args.sources, args.fetch)
        else:
            if args.sbr_header:
                kernel = kernel_from_analysis(analysis_from_sbr_header(args.sbr_header))
            elif args.from_analysis:
                with np.load(REFERENCE, allow_pickle=False) as archive:
                    kernel = kernel_from_analysis(archive["qmf_analysis_coefficients"])
            else:
                kernel = load_kernel(args.kernel)
            basis, taps = factorize(kernel)
            tables = {"qmf_synthesis_basis": basis, "qmf_synthesis_taps": taps}
        if args.check:
            print(json.dumps(check_reference(tables, exact=args.kernel is not None), indent=2))
        if args.output:
            with args.output.open("xb") as stream:
                np.savez_compressed(stream, **tables)
            print(f"Wrote {args.output}")
    except (OSError, KeyError, ValueError, np.linalg.LinAlgError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
