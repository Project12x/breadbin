# Sample-exact optimization results, 2026-12-23

The reference is the processor at `pre-optimization-20261223`, commit
`561ab6d426fc3417e225e9c4a6b7b9f4a5eef0ed`. All three cumulative passes
and the final rebuild produced identical float32 bytes at matching buffer
sizes. Each matrix covers 119 seconds of 48 kHz stereo, 11,424,000 samples
including both channels. No tolerance, gain alignment, trimming or WAV
conversion. The software compares bytes directly and rejects non-finite
output. A one-bit synthetic change on the right channel failed the check.

## Processing cost

Windows x64, Ryzen 5 5600, VS 2026 Release. Values are median totals across
three complete runs per binary and buffer size, forward, reverse, forward.
Gcycles are billions of Windows QueryThreadCycleTime counts surrounding
processBlock. Seconds are accumulated wall time around the same calls.
Each delta compares with the preceding build. Negative means less work.

| Frames | Build | Gcycles | Change | Wall seconds |
|---:|---|---:|---:|---:|
| 128 | Tagged processor | 117.091 | — | 35.715 |
| 128 | 1. Poly tiles and delay setup | 107.591 | -8.11% | 32.836 |
| 128 | 2. Typed SID filters | 132.472 | +23.12% | 48.273 |
| 128 | 3. AVX2 sinc FIR | 103.489 | -21.88% | 30.667 |
| 128 | Overall | | -11.62% | |
| 512 | Tagged processor | 118.663 | — | 35.398 |
| 512 | 1. Poly tiles and delay setup | 110.127 | -7.19% | 34.016 |
| 512 | 2. Typed SID filters | 135.199 | +22.77% | 45.965 |
| 512 | 3. AVX2 sinc FIR | 103.656 | -23.33% | 30.672 |
| 512 | Overall | | -12.65% | |

Both block sizes ran concurrently on different logical processors (4 and 10).
The reverse pass 2 run spiked at both sizes. It remains in the data. The
third round ran after the build finished. This shared desktop varied in load.
Small changes may be noise. Setup, MIDI construction, sample comparison and
serialization are outside the timed interval. Editor repaint savings were
not measured. The two extra records at the end of each
[profile](performance-20261223.json) compare the rebuilt test target with
the tagged processor during compilation and are excluded from the medians.

Pass 3 used fewer cycles than pass 2 in all six comparisons. The full
chain beat the baseline in four of six. In the third round the final
build was slower at both sizes. The middle pass had higher median costs
but mixed individual results. Keep the typed filter independently
switchable for a quieter retest. These medians do not establish a repeatable
speedup for every workload. Worst-case polyphony exceeded both callback
budgets at p99 even after optimization. The 512-frame p99 got worse.

## Callback wall times

Microseconds per callback, median of three run means and median of each
run's 99th percentile. Includes the first and partial final callbacks.
These are offline measurements. Check live host scheduling separately.

### 128 frames, 2666.7 µs budget

| Scenario | Baseline | Pass 1 | Pass 2 | Pass 3 | Baseline p99 | Pass 3 p99 |
|---|---:|---:|---:|---:|---:|---:|
| s1-idle-default | 379.3 | 716.2 | 343.2 | 292.9 | 933.7 | 447.0 |
| s2-typical-playing | 894.8 | 990.3 | 1448.6 | 827.6 | 2484.2 | 2538.2 |
| s3-worst-case | 2064.8 | 2037.9 | 3468.9 | 1863.2 | 6081.8 | 4865.4 |
| s4-decay-to-silence | 391.5 | 310.3 | 496.8 | 318.1 | 925.3 | 660.5 |
| s5-input-sweep | 451.3 | 348.9 | 374.5 | 346.4 | 908.8 | 808.7 |
| s5-input-pink-burst | 377.8 | 350.0 | 445.6 | 338.4 | 861.7 | 786.4 |
| s6-digi-4bit | 313.5 | 365.9 | 295.2 | 336.8 | 731.0 | 1063.8 |
| s7-eco-hybrid-poly | 1017.3 | 835.7 | 901.5 | 881.1 | 5169.1 | 3036.8 |

### 512 frames, 10666.7 µs budget

| Scenario | Baseline | Pass 1 | Pass 2 | Pass 3 | Baseline p99 | Pass 3 p99 |
|---|---:|---:|---:|---:|---:|---:|
| s1-idle-default | 1249.6 | 1354.9 | 1242.3 | 1186.1 | 1804.1 | 2259.0 |
| s2-typical-playing | 3533.6 | 4530.8 | 4614.0 | 3157.4 | 9243.6 | 7503.9 |
| s3-worst-case | 7899.3 | 8364.2 | 11442.0 | 7494.3 | 16312.0 | 21379.9 |
| s4-decay-to-silence | 1577.8 | 1463.9 | 2697.6 | 1211.6 | 3966.2 | 1968.3 |
| s5-input-sweep | 1688.9 | 1293.9 | 1503.2 | 1195.7 | 3008.5 | 1568.7 |
| s5-input-pink-burst | 1386.5 | 1299.2 | 2021.6 | 1387.6 | 2213.2 | 3305.6 |
| s6-digi-4bit | 1339.5 | 1184.7 | 1618.5 | 1137.1 | 2139.7 | 2400.0 |
| s7-eco-hybrid-poly | 4482.6 | 3712.3 | 4059.6 | 3850.6 | 16315.6 | 14602.9 |

## Complete rounds in billions of thread cycles

| Frames | Round | Tagged | Pass 1 | Pass 2 | Pass 3 |
|---:|---:|---:|---:|---:|---:|
| 128 | 1 | 107.461 | 106.806 | 102.546 | 100.565 |
| 128 | 2 | 117.091 | 107.591 | 132.472 | 103.489 |
| 128 | 3 | 154.744 | 190.719 | 175.335 | 160.004 |
| 512 | 1 | 111.487 | 108.709 | 110.177 | 102.404 |
| 512 | 2 | 118.663 | 110.127 | 135.199 | 103.656 |
| 512 | 3 | 154.484 | 194.672 | 187.709 | 165.308 |
