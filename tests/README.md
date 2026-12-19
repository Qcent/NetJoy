# NetJoy high-rate pacing tests

Two small standalone benchmarks cover the polling-rate fix:

| File | What it checks |
| --- | --- |
| `pacing_bench.cpp` | `FramePacer` (used by JoySender) holds a requested rate such as 1000 Hz using absolute deadlines + high-resolution timer, and reports interval jitter and CPU cost. Exit code 0 when the achieved rate is within 1.5% of the target. |
| `loopback_bench.cpp` | Performs the real UDP handshake against a running `JoyReceiver++.exe`, streams changing `XUSB_REPORT` packets at a requested rate, drains feedback packets, and counts `XInputGetState` state changes on the virtual pad. |

`*.ps1` is ignored by this repository, so build commands are listed below.

## Build (x64 Native Tools / VS Developer prompt)

```bat
cl /nologo /O2 /EHsc /std:c++17 /I..\Dependencies\include pacing_bench.cpp /Fe:pacing_bench.exe
cl /nologo /O2 /EHsc /std:c++17 /I..\Dependencies\include loopback_bench.cpp /Fe:loopback_bench.exe
```

The applications themselves need the usual `PlatformToolset` and `ViGEmClient.lib` options (this repo's `.vcxproj` files target v143; on a newer VS pass `/p:PlatformToolset=v145` and, for the receiver, `/p:WholeProgramOptimization=false /p:LinkTimeCodeGeneration=false` to link against the prebuilt `ViGEmClient.lib`).

## Run

```bat
:: 1. pacer only
pacing_bench.exe 1000 5

:: 2. full pipeline (terminal A)
JoyReceiver++.exe --port 5055 --latency

:: 3. full pipeline (terminal B), XBOX mode
loopback_bench.exe 5055 1000 5
```

## Measured results (Windows 11, VS 18 v145, ViGEmBus 1.21.442, loopback)

```
pacing_bench 1000 Hz, 5 s:
  achieved 999.96 Hz, p50 1.053 ms, p99 1.512 ms, max 2.381 ms, CPU 1.9% of one core

pacing_bench 2000 Hz, 3 s:
  achieved 1999.63 Hz, p99 1.087 ms, CPU 13% of one core
pacing_bench 4000 Hz / 8000 Hz:
  achieved exactly 4000 / 8000 Hz, but CPU ~98% (spin-dominated)

loopback_bench 1000 Hz -> JoyReceiver++ -> ViGEmBus 1.21.442 -> XInput:
  sent 4955 frames, achieved 990.9 Hz, 0 send failures
  feedback 4.80/s (receiver targets ~5/s)
  XInput state changes 987.9/s (virtual pad follows the stream at ~1 kHz)
  JoyReceiver++ reported FPS: 975.72, 998.76, 995.56, 969.19 (1 s windows)
```

The receiver FPS windows land around ~970-1000 Hz depending on scheduling and console redraws, versus 80 Hz (default) before this change. Setting `-f 250` etc. is still supported for slow links.
