# Rosella Binaural Renderer

[English](README.en.md) · [文件渲染](#文件渲染) · [独立构建](#独立构建) · [C++ 接口](#c-接口) · [共享库 C 接口](#共享库-c-接口) · [数学模型](docs/rosella-binaural-math.md)（[EN](docs/rosella-binaural-math.en.md)）

Rosella 将 [`ObjectAudioFrame`](../../docs/object-audio.md) 渲染为 48 kHz 左右耳交错的双精度 PCM。它直接读取对象位置、LFE 和听者的 `.personalized_headphone` 模型，提供 Near、Mid、Far 三档距离及两套滤波器组。输入可以来自 JOC、[多声道 PCM](../multichannel_pcm/README.md)或调用者自己构造的对象帧。

## 文件渲染

```sh
dekophony input.m4a --binaural --personalized-headphone "HRTF/listener.personalized_headphone" -o headphones.wav
dekophony input.m4a --binaural --binaural-mode near --rosella-filterbank 2
```

未给路径或仅给出 `--personalized-headphone` 时，CLI 读取可执行文件旁的 `HRTF/binaural.personalized_headphone`。缺少模型会报错。模型和滤波器组选项仅用于双耳渲染。

`--binaural-mode` 默认 `mid`。`near` 采用近距参数，房间发送为零。`mid` 与 `far` 各自使用模型中的距离参数，同时计算直达声和房间声。LFE 总是通过固定的低频增益进入两耳。CLI 不接受 `off` 作为 Rosella 的全局距离档。对象帧可以单独指定 Off。

`--rosella-filterbank` 可选 `1`（Public，默认）或 `2`（Captured）。两套系数均已内置，渲染器分别补偿 961 或 448 个采样的延迟。

Public 的 10 抽头 QMF 合成可用[缩放伴随构造](docs/rosella-binaural-math.md#8-77-带到双耳时域波形的合成)数值复现。13 抽头指低频 hybrid 滤波器。

`--binaural-format` 默认为 `float32`，可选 `int24`。尾声参数在 JOC 文件任务和普通 WAV 输入中的含义见[缓冲与宿主适配](#缓冲与宿主适配)。

## 独立构建

需要 CMake 3.20 以上和 C++20 编译器。从仓库根目录运行以下命令。FFT、分析与合成系数及 [SIMD 运行时派发](src/simd/README.md) 均由本组件维护。构建和基础测试无需声学资源、JOC 解码器或扬声器渲染器。

```sh
cmake -S module/rosella_binaural_renderer -B build/rosella -DCMAKE_BUILD_TYPE=Release
cmake --build build/rosella --config Release
ctest --test-dir build/rosella -C Release --output-on-failure
```

实际渲染需要自行提供受支持的 48 kHz 模型。配置时追加 `-DDEKOPHONY_TEST_ROSELLA_MODEL:FILEPATH="/path/to/binaural.personalized_headphone"` 可启用双滤波器组的端到端测试。项目不附带听者的个性化文件。

只需共享库时可执行 `cmake --build build/rosella --config Release --target dekophony_rosella`。调用方式见[最小 C 示例](#最小-c-示例)。

## C++ 单帧示例

使用 CMake 的 `add_subdirectory` 加入本目录，链接静态目标 `rosella_binaural_renderer`。下例将一个对象帧渲染到 `output`。完整节目循环调用 `render`，依次收集每次输出，最后只调用一次 `finish`。

```cpp
#include "dekophony/rosella_binaural.h"

dekophony::Status render_one(const std::string& path, const dekophony::audio::ObjectAudioFrame& frame,
                       std::vector<double>& output) {
    dekophony::rosella::Options options;
    options.model_path = path;
    std::unique_ptr<dekophony::binaural::Renderer> renderer;
    auto status = dekophony::rosella::create(options, renderer);
    if (!status.ok()) { return status; }

    status = renderer->render(frame, output);
    if (!status.ok()) { return status; }
    std::vector<double> end;
    status = renderer->finish(end);
    if (status.ok()) { output.insert(output.end(), end.begin(), end.end()); }
    return status;
}
```

短节目可能在 `finish` 时才返回第一对采样，详见[缓冲与宿主适配](#缓冲与宿主适配)。

## C++ 接口

[`dekophony::binaural::Renderer`](../../include/dekophony/binaural_renderer.h) 接收 `audio::ObjectAudioFrame` 或其只读视图，允许直接传入实际对象数。一个实例按时间顺序处理一个节目，由调用方通过 `std::unique_ptr<Renderer>` 持有。

| 调用 | 成功后的约定 |
| --- | --- |
| `render(frame, stereo)` | 读取整帧，调用期间借用输入。将当前可交付的数据写入 `stereo`，覆盖原内容。允许暂时为空。 |
| `render_view(view, stereo)` | 从[对象帧 C ABI](../../docs/object-audio-abi.md)恢复的 `audio::ObjectAudioFrameView` 可直接交给此入口。与 `render` 共用缓冲和时间轴。 |
| `finish(stereo)` | 交付尚未返回的节目和尾声，覆盖原内容。空节目和重复结束都返回空。结束后再次 `render` 需先复位。 |
| `reset()` | 保留资源和设置，清除采样时钟、元数据、滤波历史、待交付音频和结束状态。下次从 PTS 0 开始。 |
| `stats()` | 返回按单声道计的已接收采样数、已调度的场景数、变化的对象目标计数及已补偿的滤波器延迟。首次回填不计入位置变化。 |

输出为 48 kHz `std::vector<double>`，次序为 `L0,R0,L1,R1,…`。每耳采样数等于元素数除以 2。浮点幅度可能超过 1，组件内不定标、不截断、不写 WAV。调用者按顺序拼接结果，不能按输入长度截断每一次输出。对同一实例的调用须串行。

## 输入帧与元数据

- `sample_rate=48000`，`frame_samples=N>0`，`object_count=M`。`pcm_planar` 按平面连续存放 $(M+1)N$ 个 float32。第 0 平面为 LFE，没有时写零。每个节目固定 $M$，允许 $M=0$，也可多于 15。更换对象平面数前先 `reset`。
- `pts_samples` 从零开始，每帧增加上一帧的实际 $N$。输入可分成不同长度，末帧直接给实际长度。`valid()` 检查形状，调用者负责提供有限 PCM 与合法坐标。
- `metadata` 为空时沿用历史。提供场景时按 `audio::object_indices` 配对声明与平面，跳过 LFE/LFE2。每个对象的块数应等于 `block_count`。全动态列表可直接从第一个全频对象开始。纯 Bed 用 `program.bed_labels` 取固定坐标，多出的声明不产生 PCM。
- 动态对象更新使用 `qx/qy/qz`、`enable_elevation` 和 `not_active`。省略位置时，默认构造的有效 `ObjectRenderState` 位于正前方。非活跃块保持上一位置。没有场景的节目按原点渲染。对象增益、大小、区域、扬声器 trim 等不在该路径应用，具体见[数学说明第 2 节](docs/rosella-binaural-math.md)。
- 有场景时 `outer_offset` 必须非负。每个块的位置事件为 `pts_samples + outer_offset + block_offset_samples`。元素偏移已计入块偏移。首个场景的首块在处理开始前回填到 0。后续事件加 `object_delay_samples` 后按[公共时间算例](../../docs/object-audio.md#元数据事件的调度与对齐)对齐到最近的 32 点边界，等距取早，再应用 `ramp_duration_samples`。上游负责给出对象对齐延迟，Rosella 不再叠加 JOC 专用常数。
- [逐对象双耳模式](../../docs/object-audio.md#逐对象双耳模式)由 `scene.objects[i].blocks[b].render.binaural_mode` 指定，省略时保持前值。例如 `render.binaural_mode = audio::BinauralMode::Off` 将该对象切到等功率立体声干声。模式按输入采样切换，独立于位置斜坡。各距离档保留自己的滤波历史，房间尾音自然衰减。C 调用者使用[对象帧 ABI v2](../../docs/object-audio-abi.md)。

## Rosella 实例创建与配置

调用 [`dekophony::rosella::create(options, renderer, summary)`](include/dekophony/rosella_binaural.h)。成功时替换输出指针，模型归新实例所有。可选的 `std::string* summary` 接收模型摘要。创建失败保留已有指针。接口返回 [`dekophony::Status`](../../include/dekophony/status.h)，用 `ok()` 判断，失败时读取 `code()`、`stage()` 和 `message()`。

| `Options` 字段 | 取值与默认值 |
| --- | --- |
| `model_path` | 必填，UTF-8 文件路径。工厂不搜索目录。 |
| `profile` | `Profile::Near`（1）、`Far`（2）、`Mid`（3，默认），为每个全频对象提供初始距离档。 |
| `filterbank` | `Filterbank::Public`（1，默认）或 `Captured`（2）。分析和合成同步切换，分别补偿 961 或 448 个采样。 |
| `tail_seconds` | 默认 5.0。非负有限秒数，换算后的整块静音长度须能以 uint32 表示。零仍包含保护块。 |

模型为听者提供的 `.personalized_headphone` JSON，含方向响应、耳间差异、距离参数和房间系数。Rosella 自行解析，运行时无需外部声学软件。解析路径是 `personalized_hrtf.virtualizer_parameters.rosella_coefficients`。该整数数组要通过 rp 标记、长度和校验检查。支持 48 kHz、表 A+B 且无 C 的变体。表 A 维度为 64、选项数为 3、标量小于 0.5，表 B 使用 20 个相位标记和 36 个方向项。原始 rp 二进制和其他表型不在此接口的支持范围内。模型只在创建时读取，重置时不重复加载。

### 错误与恢复

| 情况 | 状态与处理 |
| --- | --- |
| 选项无效、帧形状或时间不连续、节目中途换平面数 | `DEKOPHONY_ERR_INVALID_ARGUMENT`。在提交场景前被拒绝的输入可修正后重交。 |
| 模型找不到、读取失败、数据错误、表型不支持 | 分别为 `DEKOPHONY_ERR_HRTF_NOT_FOUND`、`DEKOPHONY_ERR_IO`、`DEKOPHONY_ERR_HRTF_FORMAT`、`DEKOPHONY_ERR_NOT_SUPPORTED`。 |
| 编码事件倒退、斜坡重叠、首场景过晚 | `DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT`。时间线可能已部分更新，修正后从复位状态重新送入。 |
| 结束后继续输入，或场景调度失败后未复位 | `DEKOPHONY_ERR_STATE`。失败调用的音频不得使用。 |

## 共享库 C 接口

[`dekophony_rosella`](include/dekophony_rosella.h) 与 C++ 静态库共用实现，可独立于 `dekophony_core` 使用。通过 CMake 链接 `dekophony_rosella` 即可取得公共包含路径。手动集成时，加入本模块的 `include/` 和仓库根目录的 `include/`，Windows 链接 `dekophony_rosella.lib` 并部署同一构建的 `dekophony_rosella.dll`。

1. 核对 `dekophony_rosella_abi_version()` 和 `DEKOPHONY_ROSELLA_ABI_VERSION`。v1 覆盖本模块的配置和统计记录，输入帧另按对象音频 ABI v1 检查。
2. 调用 `dekophony_rosella_config_init`，指定 UTF-8 的 `model_path` 并创建会话。模型由 DLL 载入一次，路径只在创建期间借用。成功后可用 `dekophony_rosella_model_summary` 读取 UTF-8 摘要，指针在会话销毁前有效。
3. `profile`、`filterbank` 和 `tail_seconds` 沿用[工厂选项](#rosella-实例创建与配置)的取值和默认值。`profile` 默认 `DEKOPHONY_ROSELLA_MID`，可改用 `DEKOPHONY_ROSELLA_NEAR` 或 `DEKOPHONY_ROSELLA_FAR`。`filterbank` 默认 `DEKOPHONY_ROSELLA_PUBLIC`，可改用 `DEKOPHONY_ROSELLA_CAPTURED`。显式传 0 秒时仍会排空滤波器。
4. 按[输入帧约定](#输入帧与元数据)从 PTS 0 逐帧调用 `dekophony_rosella_render`，仅在调用期间借用输入。最后用 `dekophony_rosella_finish` 取齐缓冲的节目内容和尾声。重复结束返回空，复用时先调用 `dekophony_rosella_reset`，模型和配置不变。
5. `dekophony_rosella_get_stats` 对应 C++ 的 `stats()`。调用者无需再次裁剪已补偿的延迟。

### 缓冲区所有权

用 `dekophony_rosella_pcm_create` 建立可复用的输出缓冲区。每次成功的 `render` 或 `finish` 替换指定缓冲区的内容。`dekophony_rosella_pcm_data` 返回只读指针和每耳采样数 `N`，对应 `2 * N` 个 double，顺序为 `L0, R0, L1, R1, …`。空输出返回空指针且 `N = 0`。Rosella 按批次处理，允许多帧暂时没有输出。

输出由 DLL 持有，直到同一个缓冲区被再次用作输出或销毁。独立的缓冲区可在渲染器复位或销毁后继续读取。同步处理可循环使用同一缓冲区。异步写盘时，生产者把缓冲区句柄交给写线程，再用另一个空闲缓冲区渲染。写线程用完后再归还句柄。同一缓冲区禁止同时读写。分别用 `dekophony_rosella_pcm_destroy` 和 `dekophony_rosella_destroy` 释放缓冲区和会话，释放完全部句柄后才能卸载 DLL。

### 最小 C 示例

下例处理一个短节目。`consume` 应在返回前读取完这批数据，参数 `pairs` 使用每耳采样数。连续节目中重复 `render` 和读取步骤，结束时只排空一次。

```c
#include "dekophony_rosella.h"

int32_t render_one(const char* path, const dekophony_object_frame* frame,
                   void (*consume)(const double* samples, uint64_t pairs)) {
    dekophony_rosella_renderer* renderer = NULL;
    dekophony_rosella_config config;
    dekophony_rosella_config_init(&config);
    config.model_path = path;
    int32_t code = dekophony_rosella_create(&config, &renderer);
    if (code != DEKOPHONY_OK) return code;

    dekophony_rosella_pcm* pcm = dekophony_rosella_pcm_create();
    if (!pcm) {
        dekophony_rosella_destroy(renderer);
        return DEKOPHONY_ERR_OUT_OF_MEMORY;
    }
    code = dekophony_rosella_render(renderer, frame, pcm);
    if (code == DEKOPHONY_OK) {
        uint64_t pairs;
        const double* samples = dekophony_rosella_pcm_data(pcm, &pairs);
        if (pairs) consume(samples, pairs);
        code = dekophony_rosella_finish(renderer, pcm);
        if (code == DEKOPHONY_OK) {
            samples = dekophony_rosella_pcm_data(pcm, &pairs);
            if (pairs) consume(samples, pairs);
        }
    }
    dekophony_rosella_pcm_destroy(pcm);
    dekophony_rosella_destroy(renderer);
    return code;
}
```

状态函数返回固定宽度的 `int32_t`，见[状态码](../../include/dekophony/error.h)。失败时丢弃本次输出。用 `dekophony_rosella_last_error(&stage)` 获取消息和阶段名，两者应在同一线程下一次返回状态码的调用前复制。模型错误、不可恢复的时间线错误及复位规则见[错误与恢复](#错误与恢复)。缓冲区创建失败直接返回空指针。

## 缓冲与宿主适配

Rosella 按 98304 点一批运行。比如每次传入 1536 点，前 63 次可能都没有输出，第 64 次才返回首批扣除滤波器延迟后的数据。`finish` 排空不足一批的节目和尾声。最后一个控制块若不足 512 点，内部补零量会在整段输出末尾扣除。具体长度见[数学说明第 9 节](docs/rosella-binaural-math.md)。`--binaural-chunk-frames` 仅为兼容参数，不改变批长。

[核心库](../../docs/integration.md)的文件任务和 C 流均使用 UTF-8 的 `personalized_headphone_path`。`binaural_mode` 取 1、2、3 分别为 Near、Far、Mid，零值取 Mid。`rosella_filterbank` 为零时选 Public。这些零值约定只适用于核心库，独立 C 和 C++ 接口须传有效枚举。初始化时将保留字段清零。

| 入口 | 缓冲、排空与尾声 |
| --- | --- |
| JOC 文件任务 | 设置 `dekophony_task_config.operation = DEKOPHONY_OP_BINAURAL`。重建和渲染后转为 float32，再按阈值裁切末尾近静音。`--binaural-tail-seconds` 指定静音预算，默认 5 秒。`--binaural-tail-threshold` 默认 $10^{-8}$。两项传 0 均沿用各自的默认值。 |
| C 流 | 设置 `dekophony_stream_config.output = DEKOPHONY_STREAM_OUT_BINAURAL`。完整对象帧按实际长度渲染，[多声道 PCM](../multichannel_pcm/README.md#输入配置) 直连时短末帧补到 1536 点，`samples_in` 只计实际输入。尾声默认 5 秒，设置 `reserved_binaural_flags = DEKOPHONY_STREAM_F_EXPLICIT_TAIL` 时按 `binaural_tail_seconds` 的实际值解释，包括 0。 |
| [普通 WAV 输入](../multichannel_pcm/README.md#主-cli-的-wav-输入) | CLI 默认尾声为 2 秒，显式指定 0 秒与直接调用 C++ 工厂传入 `tail_seconds=0` 一致。 |

C 流的 `dekophony_stream_pull` 按容量交付交错 float32，缓冲期间可能暂时返回零点。输入结束后调用 `dekophony_stream_flush`，继续读取至空。可用输入及采样数单位见[流接口](../../docs/integration.md)。

核心库 ABI 为 8，文件任务配置为 v6，低层 [`ejoc_*` ABI](../../include/eac3joc_core.h) 为 6。此前直接传入方向场、复增益或房间系数的双耳接口已移除。使用这些接口的宿主需要改用上面的文件任务、C 流或独立 C++ 接口，提供 Rosella 模型并重新链接。

## 替换双耳渲染器

替换时实现 `render`、`finish`、`reset` 和 `stats`，若需要直接借用 PCM 则另实现 `render_view`，在自己的程序中创建对应实例。核心的文件和流入口通过[双耳适配层](../../core/binaural_backend.cpp)调用共享库。更换核心使用的实现时一并替换适配层和链接目标。参数文件、滤波器组及装载错误由各实现的工厂处理。新实现可以有不同的处理批长与尾声策略。对象提供者、扬声器组件和母版导出均不需要读取双耳设置。

## 测试与参考资料

[C++ 测试](tests/test_rosella_binaural.cpp) · [C ABI 数值对照](tests/test_rosella_abi.cpp) · [数据与系数来源](../../THIRD_PARTY_NOTICES.md)
