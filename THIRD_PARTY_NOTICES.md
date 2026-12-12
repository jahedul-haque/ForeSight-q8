# Third-party notices

Foresight Q8’s original source and generated demo tone use the root [Apache License 2.0](LICENSE). The components below have their own terms.

## Bundled source

| Component | License and attribution | Where it is used |
| --- | --- | --- |
| STMicroelectronics VL53L5CX Ultra Lite Driver and sensor firmware data | BSD 3-Clause. Copyright 2021 STMicroelectronics. [Full notice](qnx/lidar_service/uld/LICENSE-ST.txt) · [STM32duino upstream](https://github.com/stm32duino/VL53L5CX) | The ULD API, configuration headers, sensor firmware data, and adapted class and platform code under `qnx/lidar_service/uld/`. |
| `dr_mp3` | The bundled header offers MIT No Attribution or a public-domain dedication. Copyright 2023 David Reid under the MIT No Attribution option. [Bundled license text](qnx/mp3_service/dr_mp3.h#L5187) · [dr_libs upstream](https://github.com/mackron/dr_libs) | The MP3 decoder in `qnx/mp3_service/dr_mp3.h`. The header also credits [minimp3](https://github.com/lieff/minimp3/blob/master/LICENSE) under CC0 1.0. |

The ST notice permits redistribution of the source and binaries under its conditions. Keep the copyright, conditions, and disclaimer in source copies. Include the full ST notice with any binary release that contains the driver. ST’s name and contributor names require prior permission for use as an endorsement.

## Dependencies you obtain separately

| Component | License and upstream source | Role |
| --- | --- | --- |
| QNX SDP 8.0, QNX OS, QNX Screen, and BSP components | QNX license terms. [QNX Everywhere licensing](https://qnx.software/en/developers/get-started/qnx-everywhere/licensing) | Build toolchain and target platform. Obtain SDK headers, runtime libraries, BSPs, and images from QNX. |
| `llama.cpp` and `ggml` | MIT. [b9006 upstream license](https://github.com/ggml-org/llama.cpp/blob/b9006/LICENSE) · [QNX packages](https://repo.oss.qnx.com/8.0.3/extra/aarch64/) | Optional native GGUF inference. |
| LLVM `libc++`, `libc++abi`, and OpenMP | Apache 2.0 with LLVM Exceptions in upstream LLVM. Use the notices for the exact QNX builds you distribute. [LLVM project terms](https://llvm.org/LICENSE.txt) · [QNX packages](https://repo.oss.qnx.com/8.0.3/core/aarch64/) | Runtime dependencies of the offline QNX `llama.cpp` package used during development. |
| Qwen2.5-0.5B-Instruct-GGUF | Apache 2.0 for this specific model release. [Official model card](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF) | Model weights downloaded separately for on-device diagnostics. |
| SDL2 | zlib license. [SDL2 license](https://github.com/libsdl-org/SDL/blob/SDL2/LICENSE.txt) | Optional audio output. |
| libcurl | curl license. [curl license](https://curl.se/docs/copyright.html) | Optional HTTP diagnostics relay client. |
| Ollama | MIT. [Ollama license](https://github.com/ollama/ollama/blob/main/LICENSE) | Optional external runtime supported by the Python relay. |
| Zephyr and Seeed’s PlatformIO board platform | Apache 2.0 at the upstream project level. Individual firmware modules and toolchain components carry their own terms. [Zephyr license](https://github.com/zephyrproject-rtos/zephyr/blob/main/LICENSE) · [Seeed board platform](https://github.com/Seeed-Studio/platform-seeedboards) | Building the XIAO STM32C5 bridge firmware. |

The public source release uses the dependency links above. The offline Pi bundle and SDK header copies are local build inputs. If you release a firmware image or runtime bundle, verify the notices for the exact packages included in that artifact.

## Provenance still to confirm

The embedded 5×7 glyph table in [`qnx/cluster_ui/render_hud.c`](qnx/cluster_ui/render_hud.c) has no source attribution. Several glyphs match both published [Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library/blob/master/src/glcdfont.c) and [SSD1306Ascii](https://github.com/greiman/SSD1306Ascii/blob/master/src/fonts/font5x7.h) tables. Those matches do not identify the original source. Confirm where the table came from, or replace it with a font with documented provenance before distributing the dashboard source or binary.
