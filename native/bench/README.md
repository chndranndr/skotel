# Voice-slot callback benchmark

Measures wall time spent in the production `AudioRenderer::render` for one second
of synthetic 48 kHz stereo output (250 × 192-frame callbacks). `0` means
**playing with no active notes**, not paused. `256` starts 256 notes together,
so 128 start retiring for the first quarter-second. This is an x86 host
microbenchmark, not Android latency, DSP quality, or an app-wide speed metric.

From the repo root on Linux (C++17/GCC), using a disposable output directory:

```sh
d=$(mktemp -d)
c++ -std=c++17 -O1 -Inative/include -Inative/src -Inative/third_party/miniaudio \
  -c native/src/sample_assets.cpp -o "$d/assets.o"
c++ -std=c++17 -O3 -DNDEBUG -Inative/include -Inative/src \
  native/bench/render_voice_slots.cpp native/src/audio_renderer.cpp "$d/assets.o" \
  -pthread -o "$d/render"
"$d/render" lifecycle
for n in 0 1 8 64 128 160 256 257; do
  "$d/render" "$n" fingerprint
  "$d/render" "$n"
done
```

Timing mode reports the median of seven trials after a warm-up, excluding fixture
setup. Fingerprint mode instead hashes every float's bit pattern (same-machine,
same-compiler comparison only); it staggers start/end frames to cover holes,
release and stealing. `lifecycle` independently checks asymmetric stereo output
from the last slot after all lower slots expire, sample pin ownership,
pause/resume, generation replacement and callback reset. No prerecorded material,
QuickJS, SDK, device, network or external asset lookup is used.

For A/B, build the exact same driver, flags and sample-assets object twice,
substituting the base revision's **matching header and source** from a separate
checkout for the baseline renderer. Alternate order; compare fingerprints before
comparing timings. See the PR for the measured workload-specific results.
