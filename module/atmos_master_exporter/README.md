# Dolby Atmos Master Exporter

[English](README.en.md) · [命令行用法](#命令行用法) · [独立构建](#独立构建) · [C++ 接口](#c20-对象帧接口) · [共享库 C 接口](#共享库-c-abi-v1) · [C 文件任务](#c-文件任务) · [轨道映射与兼容性](docs/object-export.md)

杜比全景声对象音频母版导出器。将内存中的[对象音频帧](../../docs/object-audio.md)写成 ADM BWF 或 DAMF。两种格式共用 [`dekophony::atmos::MasterExporter`](include/dekophony/atmos_master_exporter.h) 和 Bed 布局表。模块负责保存对象波形及空间元数据，不执行解码、对象重建或扬声器、双耳渲染。

| 格式 | 默认 Bed | 其他可选 Bed | 交付文件 |
|---|---|---|---|
| ADM BWF | 5.1（6 条 Bed 轨） | 7.1、7.1.2 | 单个 RF64 `.wav`，含 AXML、CHNA 和 DBMD |
| DAMF | 0.1（1 条 Bed 轨） | 5.1、7.1、7.1.2 | `.atmos`、`.atmos.audio`、`.atmos.metadata`，放在同一目录，打开 `.atmos` |

输入为 48 kHz 平面 `float32`，平面 0 为 LFE，随后是 `ObjectAudioFrame::object_count` 个全频段对象槽。首个成功写入的帧确定整份母版的槽数，允许 0 至 118 个。场景声明数和活动对象数可随帧变化。[多声道 PCM 音源](../multichannel_pcm/README.md)的对象帧也可直接写入。

每个对象按实际使用的[双耳模式分轨](docs/object-export.md#动态双耳模式与物理轨)，同一模式再次出现时复用原轨。未携带模式命令时仍为每槽一轨。分轨后最多 118 条对象轨，含 Bed 最多 128 轨。Bed 中仅 LFE 有信号，其余声道写静音。以现有 JOC 的 15 个槽为例，默认 ADM BWF 为 21 轨，默认 DAMF 为 16 轨。

> [!IMPORTANT]
> **本导出器将 ADM BWF 和 DAMF 固定写为 48 kHz、24 位有符号整数 PCM。** 这一位深和采样率符合 [Dolby Atmos 音乐交付指南第 7 页](https://www.dolby.com/siteassets/dolby-creator-lab/dolby-atmos-music-accelerator/dolby-atmos-music-delivery-playbook-1.pdf#page=7)对 ADM BWF 的要求。
>
> 导出器先扫描整段 LFE 和全部对象的采样峰值。**仅当最大绝对值超过 1 时，才对全部轨道统一衰减至峰值 −0.1 dBFS**，保持各轨的相对电平和节目动态。峰值等于或低于 1 时保持原电平。随后[量化为 24 位](../../core/foundation/pcm24.h)，向零截断，不加抖动。

导出器在输出目录临时保存 LFE 和全部对象的 `float32` PCM，每路每分钟约需 11.52 MB，另需预留母版本身的空间。完成、取消或写入失败时自动清理。此保护仅针对各轨的采样峰值，后续渲染混音的峰值和采样间真峰值仍需单独检查。

## 命令行用法

使用[主程序](../../README.md#构建与运行)从 E-AC-3 JOC 文件导出母版。以下命令均可独立运行。

```text
dekophony input.m4a -o song.adm.wav
dekophony input.m4a --bed-layout 7.1.2 -o song.legacy.wav
dekophony input.m4a --damf -o song.atmos
dekophony input.m4a --damf --bed-layout 7.1 -o song.71.atmos
```

- 输入文件名是位置参数。不指定输出文件时，在可执行文件旁的 `output/` 下生成 `<名称>.adm.wav` 或 `<名称>.atmos`。DAMF 自定义路径缺少 `.atmos` 时会补上该后缀。
- `--damf`、`--speaker-layout` 和 `--binaural` 互斥。`--bed-layout` 仅用于母版导出。显式传入空值、不支持的布局或给直接渲染模式指定输出 Bed，配置校验都会失败。CLI 返回 2，不自动改用其他布局。
- `--bed PATH` 表示外部解码的核心 PCM。它不决定文件 Bed。`--keep-raw` 保存母版衰减和量化前的音频，每个采样时刻写 16 个交错 float32，小端序，首先是 LFE，然后是对象 1 到 15。
- `--gain-db` 在导出器接收对象帧之前生效。`--clip-action` 只控制直接渲染的 int24 WAV。
- CLI 在触发峰值保护时报告输入峰值和衰减量。

## 独立构建

需要 CMake 3.20+ 和 C++20 编译器。在仓库根目录执行以下命令。组件从仓库引用共享头文件及 UTF-8 路径工具，无需 JOC Rebuilder、渲染器、HRTF 或 Dolby 软件。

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

## C++ 母版导出示例

**注意**　ADM 在打开时会创建或截断目标 WAV。取消导出会删除未完成的 WAV，无法恢复同名旧文件。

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

选择 `Format::AdmBwf` 或 `Format::Damf`。如需 5.1 DAMF，在 `open` 前设置 `options.bed_layout = "5.1"`。

在 `finalize()` 成功后读取 `writer.stats()`。`input_peak` 和 `output_peak` 分别是衰减前后的线性采样峰值，`attenuation_db` 是衰减的分贝数，未触发时为 0。具体算法和报告字段见[母版峰值保护与量化](docs/object-export.md#母版峰值保护与量化)。

## C++20 对象帧接口

下表使用 `dekophony::atmos` 命名空间。静态目标 `atmos_master_exporter` 也可通过 `write_view` 接收只读对象帧。

| `Options` 字段 | 取值与默认行为 |
|---|---|
| `format` | 默认 `Format::AdmBwf`。选择 `Format::Damf` 写出三文件母版。 |
| `bed_layout` | 省略时采用[布局表](docs/object-export.md)中的格式默认值。显式空字符串或不支持的布局返回 `DEKOPHONY_ERR_LAYOUT_UNSUPPORTED`。 |
| `binaural_mode` | 对象初始模式与非 LFE Bed 模式，默认 `BinauralMode::Mid`。另可指定 `Off`、`Near`、`Far`、`Unspecified`。LFE 固定为 Off。 |
| `trajectory_mode` | 默认 `TrajectoryMode::Compact`。`Dense64` 仅用于 ADM。DAMF 按[格式说明第 5 节](docs/object-export.md)独立生成事件。 |
| `adm_trim` | 可选的节目级 `audio::ProgramTrim`。ADM 优先采用显式值，否则取提交的前 64 帧中第一次出现的 trim。DAMF 不接受此选项，按场景更新对象的 trim 旁路标志。 |

每个 `MasterExporter` 同时写一份母版。一次调用结束后再从其他线程接手，避免并发调用同一实例。所有路径按 UTF-8 传递。

1. `validation_errors(options)` 不访问文件。返回的每个 `Status` 用 `stage()` 指明无效字段，空列表表示选项可用。`open(path, options)` 也会校验并返回首个错误，成功后保存配置副本。`stats().bed_layout` 给出实际布局，`stats().tracks` 在首帧写入成功前为 0。
2. `write(const audio::ObjectAudioFrame&)` 每次同步借用[一帧](../../include/dekophony/object_audio.h)。帧须满足 `valid()`，PCM 值均为有限数。时间戳从 0 开始，等于已接收的每轨采样数 `stats().samples`。帧长由 `frame_samples` 指定，支持不同长度的连续帧。省略 `metadata` 时沿用上一状态。具有零项声明的 `Scene` 仍是显式快照，不能当作无更新。函数返回后可立即复用输入内存。
3. 至少写一帧后调用 `finalize()`。写入期间 `stats().tracks` 为 Bed 加输入槽数，收尾成功后为实际总轨数。分轨超限时返回 `DEKOPHONY_ERR_INVALID_ARGUMENT` 并关闭本次写入。全局峰值确定后，导出器统一调整电平、量化并完成文件。成功后 `stats().transitions` 表示 ADM 对象块总数或 DAMF 对象事件总数，均不含 Bed。完成或取消后可用 `open` 开始下一份母版。
4. 对象槽数超限、写入中途改变槽数、帧结构错误或 PCM 中含 NaN、无穷大时返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`。未打开、重复打开、时间戳不连续或空母版收尾返回 `DEKOPHONY_ERR_STATE`。这两类错误不消耗帧，也不更新峰值。写入 I/O 失败、已接收音频后的收尾失败或显式 `abort()` 都会关闭本次写入。析构也会清理未完成的输出。检查 `Status::code()`、`stage()` 和 `message()` 获取原因。

DAMF 的发布与回滚规则见[格式说明第 4 节](docs/object-export.md)。`damf_manifest_path(path)` 补全清单后缀，`is_damf_member(manifest, path)` 用于检查其他输出是否占用清单或配套文件的路径。

## 共享库 C ABI v1

链接 `dekophony_atmos_master` 可写出两种母版。

包含 [dekophony_atmos_master.h](include/dekophony_atmos_master.h)，调用 `dekophony_atmos_master_config_init` 设置缺省值。`format` 取 0 导出 ADM BWF，取 1 导出 DAMF。`bed_layout` 留空指针时按格式选默认值。验证函数 `dekophony_atmos_master_validate` 从索引 0 开始逐项返回问题，`issue_count` 给出问题总数。打开时同样检查参数。

用 `dekophony_atmos_master_open(path, &config, &master)` 创建会话。逐帧调用 `dekophony_atmos_master_write(master, &frame)`，仅在调用期间借用[对象帧](../../docs/object-audio-abi.md)，槽数及时间戳约定与 C++ 相同。最后调用 `dekophony_atmos_master_finalize`，通过 `dekophony_atmos_master_get_stats` 取得布局、轨数、峰值、衰减和事件统计。布局名由会话持有，继续写入、完成或销毁前应复制。无论成功或失败均用 `dekophony_atmos_master_destroy` 释放，未完成时取消输出。失败后可在同一线程下一次状态调用前复制 `dekophony_atmos_master_last_error(&stage)`。

## C 文件任务

[公共头文件](../../include/dekophony_core.h)中 `dekophony_task_config` 版本为 6，核心库 ABI 为 8。以下函数默认使用原生解码器，MP4、Matroska 和 MPEG-TS 由同一模块提取 E-AC-3 音轨。传入的路径按 UTF-8 编码，字符串必须在同步调用结束前保持有效。

```c
#include "dekophony_core.h"

dekophony_error export_master(const char *input, const char *output, int damf,
                        const char *bed, dekophony_task_result *result) {
    dekophony_task_config cfg = {0};
    cfg.struct_size = sizeof cfg;
    cfg.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    cfg.input_path = input;
    cfg.output_path = output;
    cfg.operation = damf ? DEKOPHONY_OP_DAMF : DEKOPHONY_OP_ADM_BWF;
    cfg.bed_layout = bed;
    cfg.adm_binaural_mode = DEKOPHONY_BINAURAL_MID;
    return dekophony_task_execute(&cfg, NULL, result);
}
```

`bed_layout == NULL` 按格式选择默认值。非空指针必须指向表中可用的布局名。可先用 `dekophony_task_validate` 取得具体的字段错误。对 15 个对象的 JOC 输入，需要 25 轨输出时，显式设置 `bed_layout = "7.1.2"`。

`adm_binaural_mode` 为两种母版指定双耳播放提示。CLI 的 `--binaural-mode` 默认为 Mid，也可选择 Off、Near 或 Far。非 LFE 的 Bed 轨使用该设置，对象在收到首条模式命令前也使用该设置。LFE 固定为 Off。静音轨也预先写入提示，方便在工作站中补录或替换音频。DAMF 的 Mid 写为 `undefined`，取决于接收端默认值。该设置不会改变 PCM。

使用 C 接口时，若要复现 CLI 默认值，请像上例一样显式传入 `DEKOPHONY_BINAURAL_MID`。`adm_binaural_mode` 为零表示 Off。

`dekophony_task_result.output_samples` 是每轨采样数，`output_format_actual` 为 `DEKOPHONY_FORMAT_PCM24`。字节数及 SHA-256 针对主文件，ADM 是整个 WAV，DAMF 仅是清单。核对 DAMF 音频或事件时分别比较两个配套文件。

[文件任务](../../core/task/task.cpp)将对象帧移交写入线程，由这个线程调用 `MasterExporter::write`。任务层保留输入文件读取、进度、取消和报告。为保持短片段导出行为，任务在 ADM 导出前从输入码流的前 64 帧预读节目 trim，通过 `adm_trim` 传入。独立调用方不需要提供码流。既有 JOC 输入每帧 1536 个采样，导出器始终使用帧上的采样时间戳。

## 项目集成与验证

需要接入其他对象音频导出器时，在组装层把同一个 `ObjectAudioFrame` 交给新的组件。新组件负责自己的轨道表、元数据和文件生命周期。无需改动重建器、扬声器或双耳渲染器，也无需依赖本模块的私有写入器。

- [轨道映射与兼容性](docs/object-export.md)说明轨道编号、文件结构、时间对齐及元数据保留范围。第 6 节列出 DAMF 0.1 Bed 的实测范围及 ADM 严格校验的限制。
- [独立测试](tests/test_master_export.cpp)通过公开接口输入合成对象帧，覆盖七种格式与布局组合，核对轨道顺序、峰值保护、量化和元数据。
- 两个写入器共用[布局](src/bed_layout.h)和[峰值保护及 PCM 打包](src/master_pcm_spool.cpp)。ADM 的[轨迹](src/adm_tracks.cpp)、[元数据](src/adm_metadata.cpp)和 [RF64 写入](src/adm_writer.cpp)，以及 DAMF 的[事件](src/damf_metadata.cpp)和[三文件写入](src/damf_writer.cpp)都属于本模块。
