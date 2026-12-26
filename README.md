# Dekophony

[English](README.en.md) · [模块与数学模型](module/README.md#组件职责与接口) · [应用集成](docs/integration.md) · [对象音频接口](docs/object-audio.md)

Dekophony 是一个开源的 C++20 对象音频解码与渲染框架。它可以从 **E-AC-3 JOC** 重建对象波形和空间元数据，渲染为多声道扬声器或双耳耳机音频，也可以直接导出 **ADM BWF** 和 **DAMF** 母版。已有的多声道 PCM 可以作为固定位置音源接入同一组渲染器。

各组件通过内存中的 [`ObjectAudioFrame`](include/dekophony/object_audio.h) 交换音频波形、场景元数据与采样时钟。既可直接通过命令行处理文件，也可按需单独链接组件，接入自定义音源或渲染算法。

## 构建与运行

需要 CMake 3.20 或更高版本、C 和 C++20 编译器，以及支持 `std::barrier` 的标准库。以下命令在仓库根目录执行，使用 Ninja。Windows 可在 Visual Studio 2022 的 x64 开发者 PowerShell 中运行。

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/dekophony --help
```

`-h` 和 `--help` 自动选择帮助语言。Windows 使用当前用户的显示语言，Linux 和 macOS 依次读取 `LC_ALL`、`LC_MESSAGES`、`LANG` 中第一个非空值。中文环境显示简体中文，其他环境显示英文。用 `--help=zh` 或 `--help=en` 可直接指定帮助语言。

Windows 下可直接运行 `.\build\dekophony.exe`。使用 Visual Studio 等多配置生成器时，构建加 `--config Release`，测试加 `-C Release`，可执行文件通常位于 `build/Release/`。[持续集成](.github/workflows/ci.yml)包含 Windows、Linux 和 macOS 的构建与测试配置。

下载并解压对应平台的 `dekophony_v<版本号>_<平台>.zip`（`windows`、`linux` 或 `macos`，早期发布包省略版本号），保留同一构建的七个共享库及其目录结构。在包根目录运行 `.\dekophony.exe --version`（Windows）或 `./dekophony --version`（Linux、macOS）。[安装与集成](docs/integration.md#直接调用组件)说明如何取得配套 C 头文件。

- **E-AC-3 输入**支持裸流、带时间码的 Blu-ray EB3、MP4/M4A、分片 MP4、Matroska（MKV/MKA）及 MPEG-TS/M2TS。[原生解复用与解码](module/eac3_decoder/README.md#容器选轨与时间戳)均无需安装 FFmpeg。
- **双耳渲染** 需要自备 `.personalized_headphone` 文件。Rosella 从中读取听者的方向响应、距离参数和房间模型。其他输出无需此文件。
- **测试**　原生解码测试和[组件基准测试](tests/benchmark/README.md)使用项目自行生成的合成码流。部分双耳测试另需本地耳机模型。要跳过测试，配置时传 `-DDEKOPHONY_BUILD_TESTS=OFF`。

## 命令行用法

假设 `input.m4a` 包含一条 E-AC-3 JOC 音轨。程序自动跳过 AAC 等其他编码。以下每条命令独立运行，双耳示例需传入听者自备的模型文件。

```sh
./build/dekophony input.m4a -o song.adm.wav
./build/dekophony input.m4a --damf --bed-layout 5.1 -o song.atmos
./build/dekophony input.m4a --speaker-layout 7.1.2 -o speakers.wav
./build/dekophony input.m4a --binaural --personalized-headphone "listener.personalized_headphone" -o headphones.wav
```

多音轨输入可用 `--audio-language jpn` 优先选择日语，或用 `--audio-track 2` 指定原始轨号。TS 支持 `--program 1 --audio-track 257`，这里的 257 是十进制 PID。单独的 MP4 媒体段用 `./build/dekophony media.m4s --init-segment init.mp4 -o song.adm.wav`。渲染和母版导出需要所选轨包含 JOC。

| 输出格式 | 命令行选项 | 产物说明 |
|---|---|---|
| ADM BWF | 默认 | 单个 WAV，默认 5.1 Bed 加 15 个对象，共 21 轨 |
| DAMF | `--damf` | 同名 `.atmos`、`.atmos.audio` 和 `.atmos.metadata` 三个文件，默认 0.1 Bed 共 16 轨。上例指定 5.1，共 21 轨 |
| 扬声器 WAV | `--speaker-layout` | 按[布局和声道顺序表](module/dolby_equal_power_speaker_renderer/README.md#输出与声道顺序)生成 2.0 至 9.1.6 共 12 种布局之一 |
| [双耳 WAV](module/rosella_binaural_renderer/README.md#文件渲染) | `--binaural` | 48 kHz 立体声，默认 Mid 距离、Public 滤波器组。未指定模型路径时查找可执行文件旁的 `HRTF/binaural.personalized_headphone` |

未指定 `-o` 时，CLI 将成品写入可执行文件旁的 `output/`。JOC 文件任务的 JSON 报告默认路径为 `<输出>.report.json`，可用 `--report-json PATH` 指定。路径使用 UTF-8。

**母版固定为 48 kHz、24 位整数 PCM。** Bed 中只有 LFE 承载音频。整段采样峰值超过 1 时，全部轨道统一衰减至 −0.1 dBFS。输出目录每分钟需另留约 184 MB 临时空间。部分工具对 DAMF 0.1 Bed、ADM 节目名或 DBMD 有兼容限制。布局、量化和实测范围见[母版导出指南](module/atmos_master_exporter/docs/object-export.md)。

### 渲染、诊断与外部 PCM

- 扬声器和双耳 WAV 默认为 `float32`。可用 `--speaker-format int24` 或 `--binaural-format int24`。超出满刻度时由 `--clip-action` 决定处理方式，默认 `ask`。非交互运行建议显式选 `float32`、`abort` 或允许截断的 `continue`。多声道 WAV 的声道掩码为 0，请按布局表映射输出。
- `--duration 30` 处理开头约 30 秒，向上取整到完整音频帧。`--gain-db -3` 对重建波形应用统一增益。`--dry-run` 只校验配置。更多参数见 `--help`。
- `--bed PATH` 提供与码流对齐的[基础载体 PCM](module/eac3_decoder/README.md#pcm-帧格式与声道顺序)，仍需输入 JOC 码流。`--bed-layout` 选择母版声床。`--keep-raw` 另存母版衰减前的 16 路交错 float32，顺序为 LFE、对象 1 至 15。

```sh
./build/dekophony input.eac3 --metadata-only --print-metadata summary --report-json inspection.json
./build/dekophony input.eac3 --bed core.f32le --duration 30 --speaker-layout 5.1 -o preview.wav
./build/dekophony mix.wav --input-layout 5.1 --speaker-layout 7.1.2 -o mix-speakers.wav
```

普通 2.0、5.1 或 7.1 WAV 可直接渲染。默认输出双耳音频，需要 Rosella 模型。运行 `--list-input-layouts` 查看输入布局。请核对 [WAV 声道顺序与采样率选项](module/multichannel_pcm/README.md#主-cli-的-wav-输入)，尤其是 5.1 的后环绕位置。

元数据诊断使用单位置块、最多 16 槽的兼容视图。实际重建支持多位置块。诊断限制、损坏帧处理和跨层检查见 [JOC 接口](module/joc_rebuilder/README.md#文件任务码流验证与流式接口)。

### 从标准输入读取音频

用 `-` 代替输入文件名，CLI 自动识别裸 E-AC-3 和 WAV。下面以外部 FFmpeg 为例，假设目标音轨是第一条音轨，两个程序均在 PATH 中。Windows 下可在 `cmd.exe` 中执行，避免二进制数据被当作文本转换。

**保留 JOC 对象和元数据**　遇到内置解复用器不支持的容器时，在上游选轨并原样复制压缩音频。下例导出 ADM BWF，也可以改用扬声器、双耳或 DAMF 输出。

```sh
ffmpeg -i input.mkv -map 0:a:0 -c:a copy -f eac3 pipe:1 | dekophony - -o song.adm.wav
```

可用 `--input-format eac3` 显式指定裸流。CLI 按同步帧暂存压缩码流，接收完毕后再解码、扫描元数据和导出。可用 `--work-dir DIR` 指定临时目录，任务结束时自动清理。要与直接读取文件时的截取长度一致，请在 Dekophony 一侧使用 `--duration`。上游按容器时间戳截取时，送入的帧数可能不同。

**直接渲染多声道 PCM**　上游将音频解码成 48 kHz 交错 float32。第一条命令用 WAV 头传递声道数，第二条传递无头 PCM，需指定实际输入布局。

```sh
ffmpeg -i input.mkv -map 0:a:0 -ar 48000 -c:a pcm_f32le -f wav pipe:1 | dekophony - --speaker-layout 7.1.4 -o speakers.wav
ffmpeg -i input.mkv -map 0:a:0 -ar 48000 -c:a pcm_f32le -f f32le pipe:1 | dekophony - --input-format f32le --input-layout 5.1 --speaker-layout 7.1.4 -o speakers.wav
```

PCM 管道按 1536 个采样点分块渲染，输入输出均为 48 kHz。各声道按[布局顺序](module/multichannel_pcm/README.md#输入配置)映射到固定位置，无法从已解码的 PCM 恢复 JOC 对象。输出写入文件，结束时补齐 WAV 头。省略 `--speaker-layout` 时默认使用双耳模型。

## 模块与数据流

```mermaid
flowchart TB
    stream["E-AC-3 JOC"] --> decoder["E-AC-3 Decoder"]
    decoder -->|CorePcmFrame| joc["JOC Rebuilder"]
    stream -->|"含 EMDF 的同步帧"| joc
    pcm["2.0 / 5.1 / 7.1 PCM"] --> fixed["Multichannel PCM Source"]
    joc --> frame["ObjectAudioFrame"]
    fixed --> frame
    frame --> speaker["Dolby Equal-Power Speaker Renderer"]
    frame --> rosella["Rosella Binaural Renderer"]
    frame -->|"0–118 个对象槽 + LFE"| exporter["Dolby Atmos Master Exporter"]
    speaker --> channels["多声道 PCM"]
    rosella --> stereo["双声道 PCM"]
    exporter --> master["ADM BWF / DAMF"]
```

各模块的数学模型涵盖 [E-AC-3 解码](module/eac3_decoder/docs/eac3-decoder-math.md)、[JOC 对象重建](module/joc_rebuilder/docs/joc-rebuilder-math.md)、[多声道 PCM 映射](module/multichannel_pcm/docs/multichannel-pcm-math.md)、[扬声器渲染](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md)和[双耳渲染](module/rosella_binaural_renderer/docs/rosella-binaural-math.md)。[模块与扩展](module/README.md)列出各组件的接口和替换方式。

宿主应用可通过 [`dekophony_core.h`](include/dekophony_core.h) 运行文件任务，或通过 [`dekophony_stream.h`](include/dekophony_stream.h) 逐批收发音频。跨共享库传递场景与 PCM 使用[对象音频 C ABI](docs/object-audio-abi.md)。

## 许可与参考资料

项目采用 [MIT 许可](LICENSE)。第三方资源、数据表和相关声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。[`python-reference` 分支的生成脚本](https://github.com/TheM14/Dekophony/blob/python-reference/tools/generate_rosella_kernels.py)可用公开系数独立复现并核验 Rosella 的 Public 滤波器组。
