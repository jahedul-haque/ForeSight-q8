# Foresight Q8

Foresight Q8 is a software-defined vehicle cockpit for a Raspberry Pi 4 running QNX 8.0. Its HDMI view combines instruments, short-range obstacle warnings, a DTC guide, a maintenance check, and MP3 controls. The XIAO STM32C5 bridges CAN/OBD-II and IMU data over USB. The VL53L5CX connects directly to the Pi over I²C.

![Foresight Q8 cockpit in a scripted bench scene](docs/cockpit-preview.png)

The application rendered this image with scripted bench inputs. Foresight Q8 is a stationary bench prototype. Its distance warning uses fixed thresholds and has no vehicle actuation.

## Architecture

| Process | Initial policy | Role |
| --- | --- | --- |
| `lidar_service` | FIFO 55 | Reads the VL53L5CX or simulator and sends a QNX message for readings at or below 500 mm |
| `veh_resmgr` | FIFO 50 | Validates 48-byte, CRC-protected bridge packets and publishes telemetry |
| `cluster_ui` | FIFO 40 | Draws the 1920×1080 cockpit using QNX Screen. Its proximity receive thread requests FIFO 45 |
| `ai_copilot` | RR 9 | Explains supported codes offline or requests a suggestion from a local model relay |
| `mp3_service` | RR 8 | Decodes local MP3 and drives an SDL2 audio device when available |

QNX resource managers expose `/dev/veh_telemetry`, `/dev/lidar_proximity`, and `/dev/infotainment_audio`. Gauges read shared snapshots. Proximity warnings use named channels and native `MsgSend`/`MsgReceive`. `TimerTimeout` bounds the alert send/reply wait to 20 ms. Fixed priorities influence which ready threads run first. Each process has its own address space. [QNX scheduling](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/kernel_SchedulingAlgorithms.html) · [QNX 8.0 component changes](https://qnx.com/developers/docs/relnotes8.0/com.qnx.doc.discontinuation_notice/topic/general.html)

## Build and run on Raspberry Pi 4

Use **QNX SDP 8.0**, the QNX `qcc` AArch64 toolchain, CMake 3.18 or newer, and Ninja. The Pi needs a QNX 8.0 Raspberry Pi 4 image with QNX Screen running, an HDMI monitor, and a USB keyboard. Start from the repository root.

```bat
call H:\QNX\sdk\qnxsdp-env.bat
cmake -S qnx -B qnx/build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-aarch64le.cmake
cmake --build qnx/build
```

On Linux, source your installed SDK's `qnxsdp-env.sh` and run the same CMake commands. Replace the example SDK path on Windows as needed.

### Build natively on the Pi

From the project root on QNX Developer Desktop, use the native Clang toolchain. Start with an empty `qnx/build` directory on the Pi to give that toolchain its own CMake cache. [QNX native development environment](https://qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.qdd/topic/dev_env.html)

When updating an existing deployment, stop the running cockpit, reconfigure with the `FORESIGHT_*` options below, and rebuild all five services together. They use matching QNX channel names.

To build a separate copy on the same Pi, run `sh qnx/scripts/prepare_pi.sh /path/to/working/cockpit` from the new source folder. The script copies any staged SDK headers and local llama runtime, copies the GGUF, and builds all five services in the new folder. Supply a model path as the second argument if the working copy has multiple models and the default is absent. System packages such as SDL2 and QNX Screen are used from the Pi.

```sh
cmake -S qnx -B qnx/build -G Ninja \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_SUPPRESS_REGENERATION=ON
cmake --build qnx/build --parallel 4
```

The native build requires the `qnx-screen-dev` headers. If you staged the matching QNX SDK `screen/` headers under `sdk-include/`, add `-DCMAKE_C_FLAGS="-I$PWD/sdk-include"` at configure time. Reconfigure after editing a CMake file. Follow the local GGUF section below to add on-device diagnostics. [QNX Screen development package](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.qdd/topic/retro_terminal.html)

The default display build uses native QNX Screen. Audible MP3 output requires a QNX-compatible SDL2 build and a configured target audio device. If SDL2 is outside the SDP paths, pass `-DSDL2_INCLUDE_DIR=<path-containing-SDL2/SDL.h>` and `-DSDL2_LIB=<target-libSDL2.so>` to CMake. Include the matching shared library on the Pi. The media panel shows `SPEAKER` when an audio device is open and `SILENT` when it paces the decoded stream without one. The optional network diagnostics client links SDK `libcurl` when available. Include the matching runtime library and its dependencies on the target.

Copy the source tree and the five QNX executables to the Pi. Preserve the per-service layout under `qnx/build`, or place all five executables in `qnx/bin`. Restore execute permissions if the transfer dropped them. Run with the abilities required to register the application resource nodes.

```sh
chmod +x qnx/build/cluster_ui/cluster_ui qnx/build/lidar_service/lidar_service \
  qnx/build/veh_resmgr/veh_resmgr qnx/build/ai_copilot/ai_copilot qnx/build/mp3_service/mp3_service
sh qnx/scripts/start_cluster.sh --mock > /tmp/foresight-q8.log 2>&1
# When finished
sh qnx/scripts/stop_cluster.sh
```

`--mock` simulates ECU and depth without either board. `--lidar-mock` simulates only depth. Omit both flags for hardware. Set `FORESIGHT_SERIAL_DEV=/dev/serusb0` to select a CDC device and `FORESIGHT_I2C_DEV=/dev/i2c1` to select an I²C bus. Run one cockpit instance per target because the services share fixed resource names. HDMI is the default. The inherited `--spi` option enables the 2.8-inch Adafruit ILI9341 on a configured target.

## Hardware

- **XIAO STM32C5.** In `firmware/xiao_stm32c5`, run `pio run`. Enter the XIAO's UF2 bootloader and run `pio run -t upload`. Connect the XIAO to the Pi over USB. Use `SIM:OFF` on the bridge's CDC link before starting the QNX reader for a CAN bench ECU demo. The cluster reports `SIM` when the bridge supplies synthetic ECU packets. The included IMU driver expects an LSM6DS3-compatible device at `0x6a` on the XIAO I²C bus configured in the firmware. Confirm the IMU and mount orientation before using the hard-brake indicator.
- **VL53L5CX.** Use Pi header pin 3 for SDA, pin 5 for SCL, and a common ground. Power the breakout according to its documentation and use 3.3 V logic on the Pi. The expected sensor address is `0x29`. The Pi profile uses `/dev/i2c1`. The cockpit labels synthetic depth readings. [ST VL53L5CX](https://www.st.com/en/imaging-and-photonics-solutions/vl53l5cx.html)
- **Bench CAN.** Connect CAN-H, CAN-L, and reference ground to a stationary OBD-II simulator, with termination appropriate for the bench wiring. The firmware sends classic CAN OBD-II requests and displays the primary trouble code when available.

## Cockpit controls

| Key | Action |
| --- | --- |
| **A** | Explain the current DTC |
| **Z** | Show the maintenance check, voltage trend score, and observed braking |
| **M** | Cycle simulated misfire, coolant sensor code, hard brake, and normal |
| **D** | Toggle a close obstacle in depth simulation |
| **P**, **N**, **+ / −** | Play or pause, next track, volume |
| **S**, **K** | Trigger the diagnostics or audio synthetic CPU-load and worker watchdog cycle |
| **Q** | Close the cockpit display |

The hard-brake indicator uses valid IMU readings at or below −0.70 g longitudinal acceleration. The proximity banner appears at 500 mm and turns red at or below 250 mm. If depth updates stall for one second, the cockpit marks the input unavailable.

### Maintenance check

Start the bench cockpit, let telemetry run for at least 25 seconds, and press **Z**. The Diagnostics panel shows a simulated check in mock mode. A real check requires the updated XIAO firmware and fresh module voltage, RPM, and speed. For live scoring, collect the six readings while stationary at idle. Missing or interrupted live data leaves the score pending.

To demonstrate the warning, start the cockpit with a declining-voltage fixture and press **Z** about 30 seconds after launch.

```sh
sudo sh qnx/scripts/start_cluster.sh --voltage-demo
```

The check compares the first and last three of six voltage readings taken five seconds apart. The experimental score adds one point per 200 mV of decline up to three points. This shows the trend in one observation window. A battery life estimate would require battery current, a longer history, and validation against battery tests. Moving time and hard braking give driving context. **A** still invokes Qwen for fault-code explanations.

Press **Z** for the coolant trend and hard brakes observed in the last hour, or since the service started if it has run for less than an hour. Live coolant trends require the updated bridge firmware and about five minutes of fresh warm-engine readings. The rise advisory compares the average of the first and last three readings in that window. Intake temperature is shown separately. This bridge does not measure outside temperature or read EV battery-management data.

On the bench, this command runs a rising-coolant scenario with two simulated hard brakes. Press **Z** after about 35 seconds. Run the second command and press **Z** to see a simulated EV battery-management warning.

```sh
sudo sh qnx/scripts/start_cluster.sh --coolant-demo
sudo sh qnx/scripts/start_cluster.sh --ev-demo
```

## Run a local GGUF model

Foresight Q8 can load a Qwen GGUF inside the diagnostics process on the Pi. The launcher looks in `qnx/build/models` for `qwen2.5-0.5b-instruct-q4_k_m.gguf`. It also accepts a single GGUF with a different filename or a file selected through `FORESIGHT_MODEL_PATH`. Simulated ECU input works with local inference.

The native build needs `libllama`, `libggml`, and their matching headers. QNX publishes b9006 packages for AArch64. If the libraries are already installed, keep them and use the matching headers. The QNX b9006 `-dev` package supplies build metadata, so use upstream b9006 headers when `llama.h` is missing. [QNX AArch64 packages](https://repo.oss.qnx.com/8.0.3/extra/aarch64/) · [llama.cpp b9006](https://github.com/ggml-org/llama.cpp/releases/tag/b9006)

```sh
# On the Pi, if the QNX llama.cpp runtime is missing
sudo apk add llama.cpp-dev

# From the deployed project root, obtain the matching headers if needed
git clone --depth 1 --branch b9006 https://github.com/ggml-org/llama.cpp.git "$HOME/llama-b9006"
mkdir -p sdk-include/llama-b9006 qnx/build/models
cp "$HOME/llama-b9006/include/llama.h" "$HOME/llama-b9006/ggml/include/"*.h sdk-include/llama-b9006/

# Reuse the Pi's existing native CMake build
cmake -S qnx -B qnx/build -DCMAKE_SUPPRESS_REGENERATION=ON \
  -DFORESIGHT_ENABLE_GGUF=ON \
  -DFORESIGHT_LLAMA_INCLUDE_DIR="$PWD/sdk-include/llama-b9006"
cmake --build qnx/build --target ai_copilot --parallel 4
```

Copy the [Qwen GGUF](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF) into `qnx/build/models` and restart the cockpit. The diagnostics log reports `Local GGUF ready` after startup. Press **M** to select a simulated DTC and **A** to run inference. The panel shows the built-in code reference while it waits for the first model output, then displays the response incrementally under `LOCAL GGUF MODEL`. The built-in guide remains available if the model fails to open or generate text.

For a Pi without internet access, place the matching QNX AArch64 libraries in `llama-runtime/` under the project root and pass `-DCMAKE_LIBRARY_PATH="$PWD/llama-runtime"` at configure time. Include the llama, ggml, and ggml-base link names and versioned libraries, the ggml CPU plugin, and the C++ and OpenMP runtimes required by the packages. The launcher adds that folder to the diagnostics process's library search path. [QNX runtime library lookup](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/dll_Runtime_linker.html)

### Ask a question from the console

Use `ask_model.sh` with the GGUF-enabled diagnostics build to pass a typed question directly to Qwen. The command runs independently of the cockpit. If the dashboard is open, stop it first to keep the Pi from loading two model copies.

```sh
cd ~/foresight-q8
sh qnx/scripts/ask_model.sh "Say hello to the QNX Hackathon judges in one short sentence."
```

Set `FORESIGHT_MODEL_PATH` if your GGUF uses a different filename or location. The response prints under `LOCAL GGUF MODEL`. Typed questions exercise the inference path planned for future speech-to-text and spoken responses.

For several questions in a row, start a resident session with `sh qnx/scripts/ask_model.sh --interactive`. Wait for the `qwen>` prompt, type one question per line, and press **Ctrl+D** to exit. The model stays loaded and streams text as it generates. Each question starts with a fresh context.

## Optional model relay

The built-in guide covers P0300 and P0117 without a network. To enable generated explanations, run the following relay on a separate workstation on a trusted bench LAN. The relay forwards a single snapshot to the workstation's local Ollama model when the operator presses **A**. The cockpit labels the response as a model suggestion.

```sh
# On the workstation, with Ollama running and a local model already installed
python tools/diagnostics_relay.py --bind WORKSTATION_LAN_IP --model YOUR_LOCAL_MODEL_TAG
```

```sh
# On the Pi
export FORESIGHT_DIAGNOSTICS_URL=http://WORKSTATION_LAN_IP:8787/diagnostics
sh qnx/scripts/start_cluster.sh --mock
```

The relay can run on the Pi if the model server runs there. Keep its default bind address and set `FORESIGHT_DIAGNOSTICS_URL=http://127.0.0.1:8787/diagnostics` for the cockpit. With a local `llama-server`, start the relay with `--api openai --model MODEL_ID`, using the ID returned by `GET /v1/models`. Use `--upstream` if the server listens on a different port. [llama.cpp server API](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)

Use synthetic telemetry for the public demo. The client allows up to 60 seconds for local generation and falls back to the built-in guide when the relay is unavailable. [Ollama generate API](https://docs.ollama.com/api/generate)

## Measure the QNX behavior

Run two passes with the same loop target and input source. Keep a simulated close target active in both passes with **D**, or place a fixed obstacle in front of the physical sensor. Capture a baseline, then hold the scene steady while triggering **S** and **K** separately. Allow each service to recover before triggering the next.

```sh
uname -a
pidin -p cluster_ui threads
pidin -p lidar_service threads
pidin -p ai_copilot threads
pidin -p mp3_service threads
grep 'UI LOOP HZ' /tmp/foresight-q8.log
# Optional with kernel tracing enabled
sh qnx/scripts/capture_trace.sh /tmp/foresight-q8.kev 30
```

Report observed loop Hz, the increase in missed deadlines, alert receipt counts, and watchdog counter changes. A late iteration finishes more than 2 ms after its planned next wake time, after startup warmup. Alert latch time starts at the ranging service's message timestamp and ends when the UI loop consumes the snapshot. A negative value indicates no sample yet. Measuring time until a pixel changes on the monitor requires a separate display measurement.

## Reproduce the image and run protocol tests

```sh
cmake -S qnx -B build_host -G Ninja -DFORESIGHT_PREVIEW_ONLY=ON
cmake --build build_host
./build_host/cluster_ui/cluster_ui --snapshot build_host/cockpit.ppm
ffmpeg -y -i build_host/cockpit.ppm -frames:v 1 -update 1 docs/cockpit-preview.png
cc -std=c11 -Wall -Wextra -I common tests/test_protocol.c -o build_host/test_protocol
./build_host/test_protocol
```

On Windows, use a GCC-compatible compiler and add `.exe` to the executable paths.

## License

Original project code and the procedurally generated `music/demo-tone.mp3` use [Apache 2.0](LICENSE). See the [third-party notices](THIRD_PARTY_NOTICES.md) for the bundled VL53L5CX driver, MP3 decoder, external dependencies, and the font provenance check.

