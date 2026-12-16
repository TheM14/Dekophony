# Dolby Atmos Master Exporter

杜比全景声对象音频母版导出器。将内存中的[对象音频帧](../../docs/object-audio.md)写成 ADM BWF 或 DAMF。两种格式共用 [`dekophony::atmos::MasterExporter`](include/dekophony/atmos_master_exporter.h) 和 Bed 布局表。模块负责保存对象波形及空间元数据，不执行解码、对象重建或扬声器、双耳渲染。

| 格式 | 默认 Bed | 其他可选 Bed | 交付文件 |
|---|---|---|---|
| ADM BWF | 5.1，21 轨 | 7.1、7.1.2 | 单个 RF64 `.wav`，含 AXML、CHNA 和 DBMD |
| DAMF | 0.1，16 轨 | 5.1、7.1、7.1.2 | `.atmos`、`.atmos.audio`、`.atmos.metadata`，放在同一目录，打开 `.atmos` |

输入为 48 kHz、平面 float32，一路 LFE 加 15 个全频段对象槽。这里要求 `ObjectAudioFrame::object_count == 15`，场景声明数量可不同。直接提交只有 2、5 或 7 个槽的[多声道 PCM 音源](../multichannel_pcm/README.md)会返回参数错误。每个对象保留独立轨道。Bed 只有 LFE 有信号，其他声道写静音，方便后续编辑。对象与非 LFE 声道的双耳提示默认为 Mid，LFE 固定为 Off。DAMF 的 Mid 采用 `undefined`，取决于接收端默认值。

> [!IMPORTANT]
> **本导出器将 ADM BWF 和 DAMF 固定写为 48 kHz、24 位有符号整数 PCM。** 这一位深和采样率符合 [Dolby Atmos 音乐交付指南第 7 页](https://www.dolby.com/siteassets/dolby-creator-lab/dolby-atmos-music-accelerator/dolby-atmos-music-delivery-playbook-1.pdf#page=7)对 ADM BWF 的要求。
>
> 导出器先扫描整段 LFE 和 15 个对象的采样峰值。**仅当最大绝对值超过 1 时，才对全部轨道统一衰减至峰值 −0.1 dBFS**，保持各轨的相对电平和节目动态。峰值等于或低于 1 时保持原电平。随后[量化为 24 位](../../core/foundation/pcm24.h)，向零截断，不加抖动。
>
> CLI 会在触发保护时报告输入峰值和衰减量。使用 `--keep-raw` 可另存衰减前的浮点音频。`--clip-action` 只控制直接渲染的 WAV。

导出器在输出目录临时保存 16 路 `float32` PCM，每分钟约需 184 MB，另需预留母版本身的空间。完成、取消或写入失败时自动清理。此保护仅针对各轨的采样峰值，后续渲染混音的峰值和采样间真峰值仍需单独检查。

## 独立构建

需要 CMake 3.20+ 和 C++20 编译器。在仓库根目录执行以下命令。组件从仓库引用共享头文件及 UTF-8 路径工具，无需 FFmpeg、JOC Rebuilder、渲染器、HRTF 或 Dolby 软件。

```sh
cmake -S module/atmos_master_exporter -B build/atmos-standalone -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/atmos-standalone --config Release
ctest --test-dir build/atmos-standalone -C Release --output-on-failure
```

只需库时构建目标 `atmos_master_exporter`。在外部 CMake 工程中，把 `REPO` 设为本仓库的绝对路径。假设已有程序目标 `my_app`，按以下方式链接。MSVC 调用方需要与静态库使用相同的运行时。

```cmake
add_subdirectory("${REPO}/module/atmos_master_exporter" atmos-build)
target_link_libraries(my_app PRIVATE atmos_master_exporter)
if(MSVC)
    set_property(TARGET my_app PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(my_app PRIVATE /utf-8)
endif()
```

## 从对象帧写一份母版

下例接收连续对象帧。第一帧的 `pts_samples` 为 0，此后每次加上上一帧的 `frame_samples`。也可以在每帧到达时直接调用 `write`，写完即可复用该帧。

```cpp
#include <span>
#include "dekophony/atmos_master_exporter.h"

dekophony::Status save_master(const std::string& path, dekophony::atmos::Format format,
                        std::span<const dekophony::audio::ObjectAudioFrame> frames) {
    dekophony::atmos::Options options;
    options.format = format;
    dekophony::atmos::MasterExporter writer;
    auto status = writer.open(path, options);
    if (!status.ok()) { return status; }
    for (const auto& frame : frames) {
        status = writer.write(frame);
        if (!status.ok()) { return status; }
    }
    return writer.finalize();
}
```

选择 `Format::AdmBwf` 或 `Format::Damf`。如需 5.1 DAMF，在 `open` 前设置 `options.bed_layout = "5.1"`。未完成的写入由析构函数清理。ADM 在打开时就会截断目标文件，请使用可覆盖的输出路径。

在 `finalize()` 成功后读取 `writer.stats()`。`input_peak` 和 `output_peak` 分别是衰减前后的线性采样峰值，`attenuation_db` 是衰减的分贝数，未触发时为 0。具体算法和报告字段见[导出接口](docs/object-export.md#母版峰值保护与量化)。

## 与完整项目配合

完整项目的 `dekophony` 负责选择上游解码和重建流程。文件任务与独立调用方使用相同的导出接口。下列命令需要在完整项目中构建 `dekophony`，处理压缩音频默认使用 [FFmpeg 后端](../eac3_decoder/README.md)。

```sh
dekophony input.ec3 -o out/mix.wav
dekophony input.ec3 --bed-layout 7.1.2 -o out/legacy.wav
dekophony input.ec3 --damf -o out/mix.atmos
dekophony input.ec3 --damf --bed-layout 5.1 -o out/compat.atmos
```

- [导出接口与轨道映射](docs/object-export.md)说明选项、时间对齐、文件生命周期及如何接入其他导出器。第 6 节说明 0.1 DAMF 的实测范围及 ADM 严格校验的限制。
- [独立测试](tests/test_master_export.cpp)通过公开接口输入合成对象帧，覆盖七种格式与布局组合，核对轨道顺序、峰值保护、量化和元数据。
- 两个写入器共用[布局](src/bed_layout.h)和[峰值保护及 PCM 打包](src/master_pcm_spool.cpp)。ADM 的[轨迹](src/adm_tracks.cpp)、[元数据](src/adm_metadata.cpp)和 [RF64 写入](src/adm_writer.cpp)，以及 DAMF 的[事件](src/damf_metadata.cpp)和[三文件写入](src/damf_writer.cpp)都属于本模块。

## 共享库

独立目标 `dekophony_atmos_master` 在同一库中提供 ADM BWF 和 DAMF。用[共享库 C 接口](include/dekophony_atmos_master.h)同步写入[对象帧](../../docs/object-audio-abi.md)。C++ 静态目标 `atmos_master_exporter` 仍可直接使用，`write_view` 可接收只读帧。用法和交付规则见[导出接口](docs/object-export.md)。
