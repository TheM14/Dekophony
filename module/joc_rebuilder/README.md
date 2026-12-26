# JOC Rebuilder

[English](README.en.md) · [独立构建](#独立构建) · [C++ 接口](#重建会话与调用顺序) · [连续调用示例](#连续调用示例) · [动态库与输出缓冲区](#动态库与输出缓冲区) · [数学模型](docs/joc-rebuilder-math.md)（[EN](docs/joc-rebuilder-math.en.md)）

JOC Rebuilder 根据基础多声道 PCM 和同一时间段的码流元数据重建[对象音频帧](../../docs/object-audio.md)。输出为 48 kHz 平面 float32，每帧每平面 1536 点。平面 0 为 LFE，随后是 15 个全频段对象槽。未声明或不活动的槽仍占位。

`joc_rebuilder` 静态库包含 E-AC-3 Decoder 的[同步帧读取器](../eac3_decoder/include/dekophony/eac3_reader.h)和独立的 [EMDF](../emdf/README.md)、[OAMD](../oamd/README.md) 解析器。[码流解析代码](src/bitstream/)负责 JOC 容器选择、ID14 矩阵与 Huffman 表、声道布局和跨层检查。调用方可以直接提供 PCM，无需链接解码后端、渲染器或导出器，也无需 HRTF 资源。

## 独立构建

需要 CMake 3.20+、支持 `std::barrier` 的 C++20 编译器和线程库。从仓库根目录执行以下命令。

```sh
cmake -S module/joc_rebuilder -B build/rebuilder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/rebuilder --config Release --target joc_rebuilder_tests
ctest --test-dir build/rebuilder -C Release -R "^rebuilder$" --output-on-failure
```

[独立测试](tests/test_rebuilder.cpp)使用合成输入。

## 最小调用示例

仅使用重建库时，构建并链接 CMake 目标 `joc_rebuilder`。下面的函数接收**恰好一个完整音频帧**的原始字节（含全部子流），以及相同帧的交错 PCM。多帧输入要复用同一实例，最后才调用 `finish_metadata`。

```cpp
#include "dekophony/rebuilder.h"

bool rebuild_one(std::span<const std::uint8_t> bytes,
                 const dekophony::audio::CorePcmFrame& pcm,
                 dekophony::audio::ObjectAudioFrame& out) {
    dekophony::rebuild::Rebuilder r;
    return r.open().ok() && r.push_metadata(bytes).ok() &&
           r.finish_metadata().ok() && r.ready() &&
           r.rebuild(pcm, out).ok() && out.valid();
}
```

## 输入和输出

[`dekophony::rebuild::Rebuilder`](include/dekophony/rebuilder.h) 接收两路时间对齐的输入。

- **码流**　按原顺序提供裸 E-AC-3 同步帧字节，保留独立与依赖子流，以及码流已有的 AC-3 核心。组件从 [EMDF](../emdf/README.md) 容器中配对 ID14（重建矩阵）和 ID11（场景声明、对象属性与时间）。已选中的 ID11 须能由 [OAMD 解析器](../oamd/README.md) 成功解析。输入须包含完整同步帧，不能直接提交 MP4 封装或孤立的 ID14 字段。
- **基础 PCM**　由任意解码器或内存数据源提供与码流对应的 [`audio::CorePcmFrame`](../eac3_decoder/README.md#pcm-帧格式与声道顺序)。已渲染的扬声器音频不能替代基础 PCM。

每次 `rebuild` 成功交付一个 `audio::ObjectAudioFrame`，沿用对应 PCM 帧的首采样编号。内部滤波已引入延迟，调用方不应再次移动波形。整组没有配对载荷时 `metadata` 为空，多个候选无法唯一选择时返回错误，详见[容器选择与恢复](#容器选择帧状态与恢复)。对象位置和增益由下游应用。

`rebuild_view` 接受[基础 PCM 只读视图](../eac3_decoder/README.md#共享的基础-pcm-视图)。调用期间借用输入，与 `rebuild` 共用帧校验、声道映射和重建计算。

## 重建会话与调用顺序

1. `open(const Options& = {})` 创建独立状态。再次调用会清除未消费字节、排队帧、滤波历史、序号和统计。禁止复制实例或并发操作同一实例。`open` 失败后须重新打开。
2. `push_metadata(std::span<const std::uint8_t>)` 可以任意分块，调用结束后输入内存即可复用。独立子流 0 开始新组，AC-3 核心按独立子流 0 处理。依赖编号在各父流内独立计数。本文把这样的一组音频数据称为一个音频帧。
3. `layout()` 在首个可用的完整 JOC 组到达之前返回 `CoreLayout::Unknown`。仅此后才可据它启动文件解码器。开头截断的 ID14 即使带有配置号也不能决定布局。数量矛盾、不可映射或会话中途改变布局会报错。额外一对声道的身份冲突会计数，按实际声道映射工作。
4. `ready()` 为真时，为队首组准备**下一帧** PCM。`rebuild(const CorePcmFrame&, ObjectAudioFrame&)` 先核对 48 kHz、布局、大小和 `pts_samples == stats().frames * 1536`。错误的 PCM 可更正后重试，队首和 DSP 历史不前移。成功后再消费下一帧。
5. 输入结束调用 `finish_metadata()`，使最后一个没有后继同步帧的组也能入队，再循环读取直到 `ready()` 为假。重复结束安全，结束后不可追加。它只封闭元数据流，不会额外合成一帧。空输入不产生帧。有组却始终无完整 JOC 时返回 `DEKOPHONY_ERR_EMDF_TRANSPORT`。最终应核对实际产出数和输入长度。
6. 解析、跨层检查和内核处理失败后检查 `Status`，重新 `open` 才能恢复。未打开或没有就绪组时调用 `rebuild` 返回 `DEKOPHONY_ERR_STATE`。析构释放内核和队列。

推入整个长节目会积累尚未配对的元数据。连续使用时应一边推入一边消费。组件不保存整条 PCM。若 PCM 先到，先在调用方暂存。已有 C 流式入口的缓冲和渲染上限由 `Stream` 管理。

| `Options` 字段 | 默认值 | 说明 |
|---|---:|---|
| `gain_db` | 0 | 输出幅度增益，有限且在 −200 到 200 dB 内。 |
| `native_threads` | 0 | JOC 重建使用的总线程数，包含调用线程。0 或 1 表示仅在调用线程上执行，超过 15 按 15 处理。 |
| `object_delay_samples` | 1473 | 传给使用方的元数据补偿，单位为采样。C++ 接口可以显式写 0。原文件任务配置的 0 表示采用默认值。 |
| `frame_limit` | 0 | 0 表示不限帧数，非零值限定从起点输出的帧数。达到上限后停止提交数据。若指定范围内的帧均已损坏，仍需向后查找首个可靠布局。 |
| `lock_initial_phase` | false | 同一布局内，默认随每个有效 ID14 选择环绕相移，与 C 流式入口一致。文件任务设为 true，沿用首个有效配置的相移选择，保持原有文件处理行为。 |

CLI 省略 `--native-threads` 时使用单线程重建。显式指定时要求正整数，例如 `--native-threads 4` 使用调用线程和 3 个工作线程。此选项只控制 JOC 重建，基础解码、渲染及写盘各自调度。

`stats()` 返回只读引用。`frames`、`last_object_count`、`last_clipgain` 随成功输出更新，后两项是最近一次交给内核的参数。其他计数随解析提前更新，包括 OAMD 载荷数、缺帧、截断、对象数限制、参数带和时槽错误、多余数据、多容器及跨层不一致。重开或销毁实例会使先前引用失效。缺失 ID14 和载荷内部损坏并非一律致命，详见[数学说明](docs/joc-rebuilder-math.md)中的状态表。

## 容器选择、帧状态与恢复

[ETSI TS 102 366 附录 H.1](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf#page=203) 列出了 `auxdata` 和音频块的 `skipfld` 等 EMDF 承载位置。当同步字位于 `skipfld` 起点，且容器长度超过该字段时，重建器通过[音频块解析器](../eac3_decoder/include/dekophony/eac3_reader.h)核实边界，按块序拼接同一同步帧内的后续字段。例如 526 字节的容器可分为 511 和 15 字节。即使直接连续读取能通过语法检查，也可能把中间的音频位误读为矩阵参数。因此，重建、元数据检查和 C 接口的载荷提取共用分段解析结果。

[EMDF 扫描](src/bitstream/joc_container.cpp)在一个同步帧内保留同时包含 ID11、ID14 的容器，按起始位排序，忽略已匹配容器内部的嵌套标记。没有候选时，重建会话继续检查同组的其他同步帧。只有一个顶层候选时直接交给解析器。多个候选时按以下规则选择。

1. ID14 解析失败或帧状态为 2、4、7 时得 0 分。
2. 其余可解析候选得 1 分。若 ID11、ID14 都显式给出组号且两者相同，再加 1 分。
3. 只有唯一且大于零的最高分可以胜出，其他候选计入额外容器诊断。无法唯一选择时返回 `DEKOPHONY_ERR_EMDF_TRANSPORT`。选择成功后仍需检查帧状态和 ID11 场景。

区分 [C 入口](../../include/dekophony_core.h)返回的 `dekophony_error`、输出参数的 `dekophony_frame_params::status` 和[重建状态机](docs/joc-rebuilder-math.md)的内部状态。三者的数字不能互换。下表采用 `status` 的编号。

| 值 | 解析结果与处置 |
|---|---|
| 0 | ID14 通过帧检查。确定布局前仍要核对当前子流和元数据的声明。 |
| 2 | 下混配置超出 0 至 4。单独解析 ID14 可读取该状态，解析重建容器时返回 `DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT`。 |
| 3 | 声明超过 15 个对象槽，限制诊断列表的长度。声明 16 个也会触发。 |
| 4 | 未知参数带索引。 |
| 5 | 阶跃时槽超出 0 至 23 或未严格递增。 |
| 6 | 数据对齐后存在多余整字节。 |
| 7 | 已读到完整的固定字段，随后读取对象参数或矩阵数据时提前结束。只可信任已完整读取的字段。 |

固定字段共 30 位，含 12 位 `joc_header`、8 位 `clipgain` 和 10 位帧序号。固定字段不完整时返回 `DEKOPHONY_ERR_BITSTREAM_TRUNCATED`。状态 7 可计入 `truncated_joc_frames` 并继续重建，单独调用 `dekophony_check_id14_padding` 则报告截断。状态 3 至 7 不能作为新的矩阵目标，初始直通和已建立历史后的保持策略见数学说明第 10 节。

[跨层检查](src/bitstream/joc_parser.cpp)拒绝无法映射的非零扩展配置和改变载体维数的矛盾。附加对的身份与 `chanmap` 不符时记录诊断，按可用的实际声道映射取样。OAMD Bed 可以比核心子流覆盖更多位置。完整 Bed 缺少应有的核心位置时记录 `bed_mask_mismatch_frames`。这些输入检查与母版输出的 Bed 布局彼此独立。

## 连续调用示例

示例接收一个从头开始的裸流和已知完整音频帧数。使用 `Decoder&` 方便演示实际连接，Rebuilder 库本身只需要 PCM 和码流。外层调用者负责释放解码器，下面的局部守卫负责关闭会话。

```cpp
#include "dekophony/eac3_decoder.h"
#include "dekophony/rebuilder.h"
#include <fstream>

bool run(const std::string& path, std::uint64_t frames, dekophony::decoder::Decoder& decoder) {
    std::ifstream input(path, std::ios::binary);  // 示例使用 ASCII 路径
    dekophony::rebuild::Rebuilder r;
    if (!input || !r.open().ok()) { return false; }
    struct Guard {
        dekophony::decoder::Decoder& d;
        ~Guard() { d.close(); }
    } guard{decoder};
    std::uint8_t bytes[16384];
    dekophony::audio::CorePcmFrame pcm;
    dekophony::audio::ObjectAudioFrame objects;
    bool opened = false;
    for (;;) {
        input.read(reinterpret_cast<char*>(bytes), sizeof(bytes));
        if (input.bad()) { return false; }
        const auto n = static_cast<std::size_t>(input.gcount());
        if (!(n ? r.push_metadata({bytes, n}) : r.finish_metadata()).ok()) { return false; }
        if (!opened && r.ready()) {
            if (!decoder.open({path, r.layout(), frames}).ok()) { return false; }
            opened = true;
        }
        while (r.ready()) {
            bool eof = false;
            if (!decoder.read(pcm, eof).ok() || eof ||
                !r.rebuild(pcm, objects).ok() || !objects.valid()) { return false; }
            // 在下一次写入 objects 前消费它，或把帧移给下游。
        }
        if (!n) { break; }
    }
    return opened && r.stats().frames == frames;
}
```

## 文件任务、码流验证与流式接口

[CLI](../../core/cli/dekophony.cpp) 通过文件任务配置选择基础 PCM 来源，由[共享库入口](../../core/api/dekophony_task_api.cpp)创建解码后端。[文件任务](../../core/task/task.cpp) 管理输入、线程和有界队列。重建线程传递整帧 `ObjectAudioFrame`，扬声器渲染、Rosella 和对象音频导出直接读取对象 PCM 与公共场景。固定声道按节目标签设置，目标扬声器选择逻辑留在下游。

[文件任务的只读接口](include/dekophony/metadata_inspection.h)与重建会话独立。`inspect_metadata` 读取一个同步帧，报告载荷数、对象数、`clipgain` 和 OAMD 对象数。无配对载荷时返回空摘要，多个候选无法唯一选择时返回错误。为兼容现有诊断输出，`inspect_metadata` 和 `--metadata-only` 仍使用 ID11 单块、最多 16 槽的视图。多位置块输入会返回错误，不能据此判定 `Rebuilder` 不支持该帧。`probe_trim` 和实际重建使用完整多块视图，前者在没有可用 Trim 时返回空值。`describe_bed` 根据节目声明报告布局名称和除 LFE 外的声道数。

[C 码流验证接口](../../include/dekophony_core.h)通过[三个解析函数](include/dekophony/bitstream_api.h)读取 ID14、解析单个同步帧或检查填充位。该入口供参数检查使用，内部符号跟踪和声道规划留在模块内。取得连续的对象音频帧请使用 `Rebuilder`。

[C 流式入口](../../include/dekophony_stream.h) 的 `DEKOPHONY_STREAM_IN_EAC3` 接受裸流字节，`DEKOPHONY_STREAM_IN_CORE_PCM` 接受同一顺序的交错 PCM。允许跨多次调用拼齐一帧，声道数 0 沿用六声道缺省，采样率 0 沿用 48 kHz 缺省。显式给错采样率或在结束时两路长度不等会报错。`DEKOPHONY_STREAM_OUT_PCM_OBJECTS16` 仍只输出平面音频。需要完整场景时可用上面的 C++ 接口，或用[对象帧回调](../../docs/object-audio-abi.md)选择 `DEKOPHONY_STREAM_OUT_OBJECT_FRAME`。多声道 PCM 则由[独立音源](../multichannel_pcm/README.md#输入配置)产生对象帧。

要更换重建器，在前端组装处改用能产生同一 `ObjectAudioFrame` 的实现。其他音源可按[对象音频约定](../../docs/object-audio.md)提供实际对象数。无需在渲染器内识别解码后端。

## 动态库与输出缓冲区

独立共享库 `dekophony_joc` 可以直接加载，无需链接核心库。[动态库头文件](include/dekophony_joc.h)定义 JOC ABI v1。先比较 `dekophony_joc_abi_version()` 与头文件常量。调用方为每条连续的码流创建一个重建会话，另为每个仍在使用的输出帧创建一个缓冲区。单线程同步消费只需一个缓冲区。

1. 用 `dekophony_joc_create(0.0, 0, 1473, 0, 0, &session)` 创建默认会话。这五个值依次为增益 dB、重建线程数（0 表示默认单线程）、对象延迟样本数、不限帧数和按帧使用相位标志。兼容旧文件任务时把最后一个标志设为 1。
2. 用 `dekophony_joc_push_metadata` 按字节顺序输入原始基本流，包含依赖子流。输入结束时调用 `dekophony_joc_finish_metadata`。`dekophony_joc_layout` 返回 0 时布局尚未确定。每当 `dekophony_joc_ready` 为真，重建器就能消费一帧对应的[基础 PCM](../../include/dekophony_core_pcm.h)。
3. 先调用 `dekophony_joc_output_create(&buffer)`。下面的函数处理一个就绪帧，`consume` 返回前必须完成同步读取。输入 PCM 可以来自 `dekophony_eac3_read` 或其他符合基础 PCM 契约的上游。

```c
#include "dekophony_joc.h"

int32_t rebuild_one(dekophony_joc_rebuilder* session, const dekophony_core_pcm_frame* pcm,
                    dekophony_joc_output* buffer, dekophony_object_frame_callback consume,
                    void* context) {
    int32_t code = dekophony_joc_rebuild(session, pcm, buffer);
    if (code != DEKOPHONY_OK) return code;
    return consume(context, dekophony_joc_output_frame(buffer));
}
```

4. `dekophony_joc_output_frame` 借出帧及其所有嵌套数据。LFE 在第 0 平面，随后是 15 个全频对象槽。异步处理时将缓冲区所有权随任务转交消费者，直到处理完成才可回收。用另一个缓冲区重建下一帧不会改写已交付的帧。同一缓冲区再次参与重建或被销毁时，旧指针失效。
5. `dekophony_joc_get_stats` 提供会话计数与最后一帧的对象数和 `clipgain`。结束后分别用 `dekophony_joc_output_destroy` 和 `dekophony_joc_destroy` 释放缓冲区及会话。状态码非零时立即在当前线程读取 `dekophony_joc_last_error(&stage)`，保留信息需要自行复制。

`inspect`、`probe_trim` 和 `describe_bed` 用于文件诊断。前两者按同步帧读取摘要或节目 Trim，后者从已重建的输出获取 Bed 名称和声道数。头文件引用 `dekophony_core.h` 中的诊断数据结构，直接调用 JOC 动态库无需链接核心库。兼容入口 `ejoc_renderer_*` 仍由 `dekophony_core` 对外提供。

## 实现与推导

- [E-AC-3 解码数学模型第 12 节](../eac3_decoder/docs/eac3-decoder-math.md#12-离散声道输出与-joc-时间基准)说明基础 PCM 的声道顺序，以及各帧如何按采样序号与 JOC 载荷对齐。
- [重建内核](src/reconstruction_kernel.cpp)通过[帧适配层](src/kernel_adapter.cpp)接收矩阵和 PCM。底层 C 接口沿用 `ejoc_renderer_*` 名称。
- [对象重建数学](docs/joc-rebuilder-math.md)从码流时间基准出发，按信号流程推导增益、QMF 分析、相移、参数带分配、矩阵插值与合成。第 9.3 节用两帧输入核对对象和 LFE 输出。
