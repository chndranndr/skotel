"""Verify the Dirt num path/source crosswalk against all notice-listed previews.

Requires Python 3 with NumPy, ffmpeg on PATH, and network access. Audio bytes
are decoded in memory and are not written to disk.
"""
from __future__ import annotations

import concurrent.futures
import hashlib
import re
import shutil
import subprocess
import urllib.request
import numpy as np


PIN = "c74fc80f8db8038f6a33648ffef5ac00a07ad402"
BASE = f"https://raw.githubusercontent.com/tidalcycles/Dirt-Samples/{PIN}/num"
NOTICE_URL = f"{BASE}/_readme_and_license.txt"
FREESOUND_PAGE = "https://freesound.org/people/tim.kahn/sounds/{sound_id}/"
OUTPUT = "build/m2/execution/num-crosswalk-results.tsv"


def get(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": "Skotel-M2-asset-audit/1"})
    with urllib.request.urlopen(request, timeout=30) as response:
        return response.read()


def source_preview(record: tuple[str, str]) -> tuple[str, str, bytes]:
    name, sound_id = record
    html = get(FREESOUND_PAGE.format(sound_id=sound_id)).decode("utf-8", "ignore")
    match = re.search(r'data-mp3="([^"]+)"', html)
    if not match:
        raise RuntimeError(f"Freesound page has no public preview URL: {sound_id}")
    return name, sound_id, get(match.group(1))


def decode_mono_22050(blob: bytes, ffmpeg: str) -> np.ndarray:
    result = subprocess.run(
        [
            ffmpeg, "-v", "error", "-i", "pipe:0",
            "-f", "f32le", "-ar", "22050", "-ac", "1", "pipe:1",
        ],
        input=blob,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    return np.frombuffer(result.stdout, dtype="<f4").astype(np.float64)


def best_normalized_sliding_correlation(source: np.ndarray, target: np.ndarray) -> float:
    source = source - source.mean()
    target = target - target.mean()
    source_count = len(source)
    target_count = len(target)
    if source_count < target_count:
        return 0.0
    fft_size = 1 << (source_count + target_count - 2).bit_length()
    correlation = np.fft.irfft(
        np.fft.rfft(source, fft_size) * np.conj(np.fft.rfft(target, fft_size)),
        fft_size,
    )[: source_count - target_count + 1]
    prefix_energy = np.concatenate(([0.0], np.cumsum(source * source)))
    window_energy = prefix_energy[target_count:] - prefix_energy[:-target_count]
    denominator = np.sqrt(np.maximum(window_energy * np.dot(target, target), 1e-30))
    return float(np.max(np.abs(correlation) / denominator))


def main() -> None:
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise RuntimeError("ffmpeg must be available on PATH")
    notice = get(NOTICE_URL).decode("utf-8")
    records = [
        (match.group(1), match.group(2))
        for match in re.finditer(
            r"\* ([^\r\n]+)\r?\n\s+\* url: https://freesound.org/s/(\d+)/",
            notice,
        )
    ]
    if len(records) != 26:
        raise RuntimeError(f"expected 26 notice records; found {len(records)}")

    with concurrent.futures.ThreadPoolExecutor(max_workers=20) as pool:
        previews = list(pool.map(source_preview, records))
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        decoded_previews = list(
            pool.map(lambda item: (item[0], item[1], decode_mono_22050(item[2], ffmpeg)), previews)
        )

    results = []
    for index in range(21):
        name = f"{index:02}.wav"
        target_bytes = get(f"{BASE}/{name}")
        target = decode_mono_22050(target_bytes, ffmpeg)
        matches = sorted(
            [
                (
                best_normalized_sliding_correlation(audio, target),
                source_name,
                sound_id,
                )
                for source_name, sound_id, audio in decoded_previews
            ],
            reverse=True,
        )
        expected_suffix = f"__{index}.wav.wav"
        if not matches[0][1].endswith(expected_suffix):
            raise RuntimeError(f"{name} best match is unexpected: {matches[0][1]}")
        if matches[0][0] < 0.95 or matches[0][0] - matches[1][0] < 0.15:
            raise RuntimeError(f"{name} match is ambiguous: {matches[0]} versus {matches[1]}")
        results.append(
            (
                name,
                hashlib.sha256(target_bytes).hexdigest(),
                len(target_bytes),
                matches[0][1],
                matches[0][2],
                f"{matches[0][0]:.6f}",
                matches[1][1],
                matches[1][2],
                f"{matches[1][0]:.6f}",
            )
        )

    with open(OUTPUT, "w", encoding="utf-8", newline="") as output:
        output.write(
            "dirt_path\ttarget_sha256\ttarget_bytes\tmatched_notice_filename\t"
            "freesound_id\tbest_abs_ncc\tsecond_notice_filename\t"
            "second_freesound_id\tsecond_abs_ncc\n"
        )
        for result in results:
            output.write("\t".join(map(str, result)) + "\n")
    print(f"verified {len(results)} Dirt num files against {len(records)} public previews")
    print(f"minimum best score: {min(float(row[5]) for row in results):.6f}")
    print(f"maximum second score: {max(float(row[8]) for row in results):.6f}")
    print(f"results: {OUTPUT}")


if __name__ == "__main__":
    main()
