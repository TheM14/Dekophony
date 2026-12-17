# Dekophony

[English](README.en.md) · [模块与扩展](module/README.md) · [应用集成](docs/integration.md) · [对象音频接口](docs/object-audio.md) · [数学说明](docs/math.md)

Dekophony 是一个开源的 C++20 对象音频解码与渲染框架。它可以从 **E-AC-3 JOC** 重建对象波形和空间元数据，渲染为多声道扬声器或双耳耳机音频，也可以直接导出 **ADM BWF** 和 **DAMF** 母版。已有的多声道 PCM 可以作为固定位置音源接入同一组渲染器。

各组件通过内存中的 [`ObjectAudioFrame`](include/dekophony/object_audio.h) 交换音频、场景和采样时间。你可以直接使用命令行处理文件，也可以单独链接所需组件，接入自己的音源或渲染算法。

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

发布包分别为 `dekophony_windows.zip`、`dekophony_linux.zip` 和 `dekophony_macos.zip`。解压后在包的根目录运行版本检查，Windows 下使用 `.\dekophony.exe --version`，Linux 和 macOS 使用 `./dekophony --version`。下文以本地构建路径为例。

CLI 经 `dekophony_core` 调用[六个独立组件](module/README.md#共享库)。运行 CLI 时请整套部署同一构建的七个共享库。Windows 的 DLL 与 `dekophony.exe` 放在一起，Linux 和 macOS 的共享库位于 `lib/`。Windows 的 `lib/` 提供导入库。开发应用时，可从同一版本的源码安装[配套 C 头文件](docs/integration.md#直接调用组件)。

- **解码 E-AC-3** 需要 FFmpeg。当前 [E-AC-3 Decoder](module/eac3_decoder/README.md) 封装 FFmpeg 命令行，项目尚未自主实现基础 E-AC-3 解码算法。CLI 依次使用 `--ffmpeg PATH`、环境变量 `FFMPEG` 和 `PATH` 中的 `ffmpeg`。容器输入会提取第一条音轨。
- **双耳渲染** 需要自备 `.personalized_headphone` 文件。Rosella 从中读取听者的方向响应、距离参数和房间模型。其他输出无需此文件。
- **安装**时执行 `cmake --install build --config Release --prefix stage`，程序、库与公共 C 头文件分别放入 `stage/bin/`、`stage/lib/` 和 `stage/include/`。Windows 的 DLL 也位于 `stage/bin/`。跳过测试可在配置时传 `-DDEKOPHONY_BUILD_TESTS=OFF`。
- **可选测试**随配置启用。CMake 找到 FFmpeg 后，CTest 会验证实际解码。可用 `-DDEKOPHONY_TEST_FFMPEG:FILEPATH=...` 指定可执行文件。另可用 `-DDEKOPHONY_TEST_ROSELLA_MODEL:FILEPATH=...` 指定模型，启用双耳渲染和流复位测试。
- [组件基准测试](tests/benchmark/README.md)使用合成信号检查帧时序、空间移动和导出行为。运行 `ctest --test-dir build -C Release -L benchmark -V` 可查看各组件的耗时与实际加载的库。

## 处理一首歌

假设 `input.m4a` 的第一条音轨为 E-AC-3 JOC。以下每条命令独立运行，每次选择一种输出。双耳示例使用你提供的模型文件。

```sh
./build/dekophony input.m4a -o song.adm.wav
./build/dekophony input.m4a --damf --bed-layout 5.1 -o song.atmos
./build/dekophony input.m4a --speaker-layout 7.1.2 -o speakers.wav
./build/dekophony input.m4a --binaural --personalized-headphone "listener.personalized_headphone" -o headphones.wav
```

| 输出 | 选择方式 | 得到的内容 |
|---|---|---|
| ADM BWF | 默认 | 单个 WAV，默认 5.1 Bed 加 15 个对象，共 21 轨 |
| DAMF | `--damf` | 同名 `.atmos`、`.atmos.audio` 和 `.atmos.metadata` 三个文件，默认 0.1 Bed 共 16 轨。上例指定 5.1，共 21 轨 |
| 扬声器 WAV | `--speaker-layout` | 按[布局和声道顺序表](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md)生成 2.0 至 9.1.6 共 12 种布局之一 |
| 双耳 WAV | `--binaural` | 48 kHz 立体声，默认 Mid 距离、Public 滤波器组。未指定模型路径时查找可执行文件旁的 `HRTF/binaural.personalized_headphone` |

未指定 `-o` 时，CLI 将成品写入可执行文件旁的 `output/`。JOC 文件任务的 JSON 报告默认路径为 `<输出>.report.json`，可用 `--report-json PATH` 指定。路径使用 UTF-8。

### 母版的 Bed、峰值与兼容性

Bed 是一组带固定扬声器标签的音轨。JOC 的全频段声音保存在对象轨，Bed 中只有低频效果轨（LFE）承载音频，其余轨写静音。两种格式都支持 `--bed-layout 5.1`、`7.1` 和 `7.1.2`，DAMF 还支持 `0.1`。改变 Bed 仅改变轨道映射和相关元数据。对象和非 LFE 的 Bed 轨默认使用 Mid 双耳提示，LFE 固定为 Off。DAMF 用 `undefined` 表示依赖接收端默认值的 Mid。

**两种母版均固定为 48 kHz、24 位整数 PCM。** 导出器扫描整个节目，仅当任一轨的采样绝对值超过 1 时，才统一衰减全部轨道，将量化前的采样峰值降至 −0.1 dBFS。CLI 会报告衰减量，JSON 的 `master_attenuation_db` 以正数表示该值。量化时向零截断，不加抖动。输出目录还需预留每分钟约 184 MB 的临时空间。

接收端对 0.1 Bed 的支持可能不同，需要常规布局时可显式选择 5.1。已有测试还发现部分工具严格校验 ADM 的节目名或 DBMD 时存在兼容问题。[母版导出指南](module/atmos_master_exporter/docs/object-export.md)列出轨号、属性保留范围和已验证的导入工具。

### 渲染、诊断与外部 PCM

- 扬声器和双耳 WAV 默认为 `float32`。可用 `--speaker-format int24` 或 `--binaural-format int24`。超出满刻度时由 `--clip-action` 决定处理方式，默认 `ask`。非交互运行建议显式选 `float32`、`abort` 或允许截断的 `continue`。多声道 WAV 的声道掩码为 0，请按布局表映射输出。
- `--duration 30` 处理开头约 30 秒，向上取整到完整音频帧。`--gain-db -3` 对重建波形应用统一增益。`--dry-run` 只校验配置。更多参数见 `--help`。
- `--bed PATH` 提供与码流对齐的[基础载体 PCM](module/eac3_decoder/docs/eac3-decoder.md)，仍需输入 JOC 码流。`--bed-layout` 选择母版声床。`--keep-raw` 另存母版衰减前的 16 路交错 float32，顺序为 LFE、对象 1 至 15。
- 普通 2.0、5.1 或 7.1 WAV 可通过 [Multichannel PCM Source](module/multichannel_pcm/README.md) 直接渲染，无需 FFmpeg。`--input-layout` 指定输入布局，省略时按声道数推断。`--speaker-layout` 选择目标扬声器布局。WAV 默认输出双耳音频，需要 Rosella 模型。

```sh
./build/dekophony input.eac3 --metadata-only --print-metadata summary --report-json inspection.json
./build/dekophony input.eac3 --bed core.f32le --duration 30 --speaker-layout 5.1 -o preview.wav
./build/dekophony mix.wav --input-layout 5.1 --binaural --personalized-headphone "listener.personalized_headphone" -o mix-headphones.wav
./build/dekophony mix.wav --input-layout 5.1 --speaker-layout 7.1.2 -o mix-speakers.wav
```

WAV 输入按 48 kHz 渲染，默认保留该采样率。`--output-rate input` 将结果转回原采样率。运行 `--list-input-layouts` 查看支持的输入布局。请核对[声道顺序与 WAV 选项](module/multichannel_pcm/docs/multichannel-pcm.md)，尤其是 5.1 的后环绕位置。此路径仅输出渲染后的 WAV。

元数据诊断使用单位置块、最多 16 槽的兼容视图。实际重建支持多位置块。诊断限制、损坏帧处理和跨层检查见 [JOC 接口](module/joc_rebuilder/docs/joc-rebuilder.md)。

## 模块如何连接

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
    frame -->|"15 个对象槽 + LFE"| exporter["Dolby Atmos Master Exporter"]
    speaker --> channels["多声道 PCM"]
    rosella --> stereo["双声道 PCM"]
    exporter --> master["ADM BWF / DAMF"]
```

| 能力 | 组件与文档 |
|---|---|
| 空间音频生成 | [JOC Rebuilder](module/joc_rebuilder/README.md) · [重建数学](module/joc_rebuilder/docs/joc-rebuilder-math.md) · [Multichannel PCM Source](module/multichannel_pcm/README.md) · [声道映射推导](module/multichannel_pcm/docs/multichannel-pcm-math.md) |
| 扬声器渲染输出 | [Dolby Equal-Power Speaker Renderer](module/dolby_equal_power_speaker_renderer/README.md) · [声像、校准与下混](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md) |
| 双耳渲染输出 | [Rosella Binaural Renderer](module/rosella_binaural_renderer/README.md) · [球谐函数与房间卷积](module/rosella_binaural_renderer/docs/rosella-binaural-math.md) · [SIMD](module/rosella_binaural_renderer/docs/simd.md) |
| 空间音频导出 | [Dolby Atmos Master Exporter](module/atmos_master_exporter/README.md) · [ADM 与 DAMF 映射](module/atmos_master_exporter/docs/object-export.md) |

同一段 JOC 码流分成两路。一路解出基础 PCM，另一路以完整同步帧送入重建器，从 EMDF 中提取 ID14 的矩阵参数和 ID11 的场景信息。两路按采样时间配对。普通多声道 PCM 则直接映射为固定位置对象。

[E-AC-3 Decoder](module/eac3_decoder/README.md)、[EMDF](module/emdf/README.md) 和 [OAMD](module/oamd/README.md) 为当前 JOC 路径提供解码和解析能力，均可独立构建。上述四类能力由接口区分，具体实现在 `module/` 下平铺。

## 集成与替换

- **生成和导出**共用[对象音频帧](docs/object-audio.md)。新音源填写连续的时间戳、平面 PCM 和场景。新导出器按目标格式保存它们。当前母版导出器要求 15 个全频段槽加 LFE，普通多声道音源产生的较少槽位可直接送入两种渲染器。
- **更换算法**时，实现 [`dekophony::speaker::Renderer`](include/dekophony/speaker_renderer.h) 或 [`dekophony::binaural::Renderer`](include/dekophony/binaural_renderer.h)，由调用方选择实例。基础解码后端遵守 [`dekophony::decoder::Decoder`](module/eac3_decoder/include/dekophony/eac3_decoder.h) 契约。组件名称可自定，接入方式见[模块与扩展](module/README.md)。
- **宿主应用**可通过 [`dekophony_core.h`](include/dekophony_core.h) 运行文件任务，或使用 [`dekophony_stream.h`](include/dekophony_stream.h) 推送码流与基础 PCM、逐批读出音频。使用[对象音频 C ABI](docs/object-audio-abi.md)可在共享库之间传递完整场景与 PCM。[应用集成指南](docs/integration.md)提供 CMake 和 C 示例。

## 许可与参考资料

项目采用 [MIT 许可](LICENSE)。第三方资源、数据表和相关声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
