# 应用集成指南

[项目主页](../README.md) · [模块与扩展](../module/README.md) · [对象帧与时钟](object-audio.md)

| 应用场景 | 建议入口 | 数据读写职责 |
|---|---|---|
| 从文件生成母版、扬声器 WAV 或双耳 WAV | [`dekophony_task_execute`](../include/dekophony_core.h) | 库读取输入、调用已选后端、管理写盘与报告数据 |
| 播放器自己读取数据并逐批接收 PCM | [`dekophony_stream_*`](../include/dekophony_stream.h) | 宿主推入已匹配的码流与 PCM，或直接提供 PCM |
| 在共享库间传递完整场景和对象 PCM | [对象音频 C ABI v1](object-audio-abi.md) | 发送方保有数据，接收方在同步调用内读取 |
| 自制音源、读取场景、替换渲染算法或写出其他格式 | [C++20 组件](../module/README.md) | 调用方选择组件并在内存中交付 `ObjectAudioFrame` |

## 1. 按需链接 C++ 组件

各模块可以从仓库根目录单独配置，例如 `cmake -S module/multichannel_pcm -B build/pcm`。保留仓库的相对目录结构，组件会引用公共头文件、CMake 规则以及所需的共享代码。独立构建不要求编译主 CLI。

在外部 CMake 工程中，假设仓库位于 `vendor/audio`，且本地 `monitor.cpp` 是消费对象帧的程序。以下例子只链接多声道 PCM 音源和扬声器实现。

```cmake
cmake_minimum_required(VERSION 3.20)
project(monitor LANGUAGES CXX)
set(DEKOPHONY_BUILD_TESTS OFF)
add_subdirectory(vendor/audio/module/multichannel_pcm)
add_subdirectory(vendor/audio/module/dolby_equal_power_speaker_renderer)
add_executable(monitor monitor.cpp)
target_link_libraries(monitor PRIVATE multichannel_pcm dolby_equal_power_speaker_renderer)
if(MSVC)
    set_property(TARGET monitor PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
```

两个目标会传递所需的公共头文件目录。MSVC 下示例让应用与静态库使用相同的运行库。把 [PCM 音源](../module/multichannel_pcm/README.md) 的 `pull(frame)` 输出直接传给[扬声器](../module/dolby_equal_power_speaker_renderer/README.md) 的 `render(frame, pcm)`。若还要监听耳机，可把同一个只读帧传给[双耳接口](../include/dekophony/binaural_renderer.h)，并在结束时单独收集 `finish` 的输出。

## 2. 共享库与文件任务

### 直接调用组件

发布包仅含 CLI 和库。使用与发布标签对应的源码执行 `cmake --install`，即可从安装目录的 `include/` 取得[各组件的 C 头文件](../module/README.md#共享库)。加入包含路径时保留子目录。Windows 下链接 `lib/` 中相应的 `.lib` 并在程序旁放置同名 DLL。Linux 和 macOS 的库名分别形如 `libdekophony_joc.so` 和 `libdekophony_joc.dylib`，宿主需能在运行时找到它们。直接调用单个组件只需部署所选的库及其资源。各组件按自己的 `*_abi_version()` 核对头文件版本，E-AC-3 模块为 2，其余五个模块为 1。跨库调用传 C 记录和不透明句柄，释放句柄时调用创建方提供的销毁函数。

以已有基础 PCM 的宿主为例，先把相应的同步帧字节送入 `dekophony_joc_push_metadata`，重建器就绪后用 `dekophony_joc_rebuild` 生成一帧。将 `dekophony_joc_output_frame` 的返回值直接交给 `dekophony_equal_power_render` 即可得到扬声器输出。若上游使用 `dekophony_eac3_read`，返回的[基础 PCM 帧](../include/dekophony_core_pcm.h)可以直接作为重建输入。对象帧和基础 PCM 帧的内存寿命分别由两个生产者管理。

[可编译的 C 示例](../tests/test_module_chain.c)检查六个组件的 ABI，并验证两个在途帧互不覆盖。其[外部 CMake 工程](../tests/package/CMakeLists.txt)使用安装后的头文件和解压包中的库。假设已按[构建说明](../README.md#构建与运行)编译相同版本，并将发布包解压到仓库下的 `package/`，从仓库根目录执行以下命令即可复核。

```sh
cmake --install build --config Release --prefix stage
cmake -S tests/package -B build/package-test -DCMAKE_BUILD_TYPE=Release \
  "-DPACKAGE_DIR:PATH=$PWD/package" "-DPACKAGE_INCLUDE_DIR:PATH=$PWD/stage/include"
cmake --build build/package-test --config Release
ctest --test-dir build/package-test -C Release --output-on-failure
```

### 通过核心库运行任务

使用文件任务或流式 API 的宿主链接 `dekophony_core`。核心库依赖六个组件，启动时需要加载全套共享库，即使只执行其中一种操作。Windows 发布包将七个 DLL 放在 CLI 旁，`lib/` 放置导入库。Linux 和 macOS 发布包将七个共享库放在 CLI 旁的 `lib/`。源代码安装树将 CLI 和 Windows DLL 放在 `bin/`，保留并列的 `include/` 和 `lib/`。C++ 静态目标按上一节从源代码构建。

[主 CLI](../core/cli/dekophony.cpp) 与应用使用同一套文件任务和流式 C 接口。EXE 负责命令行、路径、WAV 读取、采样率转换及报告落盘。解码、对象重建、两种渲染、母版导出和 WAV 写入在共享库中完成。推入和拉取用的缓冲区由宿主提供，对象音源回调中的帧归音源所有，流句柄用 `dekophony_stream_destroy` 释放。C++ 容器和渲染实例始终由创建它们的一侧管理。

请将 CLI 与同一构建的共享库配套部署。`dekophony_frontend_*` 仅供配套 CLI 使用。宿主应用请使用安装目录 `include/` 中的公共头文件。

**从 2.0.0 迁移**　核心库 ABI 保持为 8，仅使用 [C 流式接口](#3-c-流式接口的输入与输出)的宿主可以继续使用原有结构。文件任务配置单独编号。v6 移除了外部解码程序的路径字段，后续字段的偏移随之变化。使用文件任务的宿主需用新版头文件重新编译并链接 `dekophony_core`。校验和执行任务时，库会同时检查配置结构的大小与版本，收到 v4 或 v5 配置时返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`。

直接调用 E-AC-3 模块时，核对该模块的 ABI 版本为 2。调用 `dekophony_eac3_create_default` 创建解码器，调用 `dekophony_eac3_input_create_selected` 打开输入。自动选轨时将第二个参数设为 `NULL`。

1. 用 `dekophony_abi_version()` 核对 `DEKOPHONY_ABI_VERSION`（8），用 `dekophony_task_config_size()` 核对 `sizeof(dekophony_task_config)`。[低层计算接口](../include/eac3joc_core.h)的 `EJOC_ABI_VERSION` 为 6。
2. 将 `dekophony_task_config` 清零，设置 `struct_size = sizeof(dekophony_task_config)` 和 `struct_version = DEKOPHONY_TASK_CONFIG_VERSION`（6），再填写输入与输出路径及 `operation`。字符串按 UTF-8 编码，确保到同步调用返回时仍有效。保留字段清零。`duration_frames` 按音频帧计数，0 表示完整输入。
3. `dekophony_task_validate` 返回配置诊断，可先传空数组和容量 0 查询条数，再读取 `dekophony_validation_issue`。配置检查无法代替完整数据的解析。
4. 调用 `dekophony_task_execute`。可用 `dekophony_event_sink` 接收进度和告警。复制需保留的事件内容。需要取消时，将 `dekophony_cancel_token_create` 返回的令牌交给配置，使用 `dekophony_cancel_token_request` 请求取消，任务退出后再销毁令牌。
5. 检查返回的 `dekophony_error`，成功值为 `DEKOPHONY_OK`。任务运行错误查看 `dekophony_task_result` 的 `error_code`、`error_stage`、`error_message`。`dekophony_task_result_to_json` 可先传空缓冲取得包含结束符的字节数，再分配并取回 JSON。需要包含母版输入峰值和衰减量的完整报告时，可用 `dekophony_task_execute_with_report` 代替 `dekophony_task_execute`。配置结构有效时，任务成功或失败都会在返回前同步回调一次。回调提供的 UTF-8 JSON 仅在回调期间有效，字节数不含结尾的空字符。两个母版统计字段仅在完成母版写入后提供。原有 `dekophony_task_result` 的大小、版本和基础 JSON 保持不变。

| `operation` | 关键字段 |
|---|---|
| `DEKOPHONY_OP_ADM_BWF`、`DEKOPHONY_OP_DAMF` | `bed_layout = NULL` 选择各自默认 Bed。`adm_binaural_mode = 0` 表示 Off，需复现 CLI 默认值时显式写 `DEKOPHONY_BINAURAL_MID`。详见[完整 C 示例](../module/atmos_master_exporter/README.md#c-文件任务)。 |
| `DEKOPHONY_OP_SPEAKER` | `speaker_layout_name` 选择输出布局。`speaker_metadata_offset` 为 0 时使用文件默认补偿 1473。 |
| `DEKOPHONY_OP_BINAURAL` | 填写 `personalized_headphone_path`。`binaural_mode` 和 `rosella_filterbank` 为 0 时分别取 Mid 和 Public。 |

两个 WAV 模式的 `output_format` 默认为 `DEKOPHONY_FORMAT_FLOAT32`。输出整数 WAV 时用 `clip_action` 指定超出满幅后的处理。母版固定写 24 位，使用[导出器的全局衰减规则](../module/atmos_master_exporter/docs/object-export.md#母版峰值保护与量化)。

## 3. C 流式接口的输入与输出

一个 `dekophony_stream` 服务一个顺序播放的节目，同一实例在一个线程中操作。创建配置与缓冲结构均先清零，填 `struct_size = sizeof(...)` 和 `struct_version = DEKOPHONY_ABI_VERSION`。通过 `config.input` 选择路径，推入时由 `buffer.kind` 区分具体数据。

| `config.input` | 每次 `push` 传入的内容 |
|---|---|
| `DEKOPHONY_STREAM_IN_EAC3` | 分别推入 `DEKOPHONY_STREAM_IN_EAC3` 裸流字节和 `DEKOPHONY_STREAM_IN_CORE_PCM` 交错 PCM。前者使用 `bytes/byte_count`，后者使用 `pcm/sample_count`，每个采样时刻 6 或 8 个 float32。两路从同一时间原点开始，结束时必须恰好配对。这里由宿主解码基础 PCM。 |
| `DEKOPHONY_STREAM_IN_PCM_LAYOUT` | 推入同名种类的交错 float32，填写 `channels` 和 `sample_rate=48000`。`pcm_layout` 选择 2.0、5.1、7.1 或按声道数推断。可跨调用拼帧，短尾帧在 `flush` 时交付，直连渲染或固定 16 平面输出补至 1536 点，完整对象回调保留实际长度，`samples_in` 只计真实输入。 |
| `DEKOPHONY_STREAM_IN_PCM_OBJECTS16` | 每帧为 `[16][1536]` 平面 float32。短输入仍按 1536 的平面间距读取，每次提交的最后一个不足帧独立补零。此入口只传波形，没有位置更新。当前扬声器在没有场景时仅直通可用的 LFE，Rosella 在没有场景时按原点处理。需要传位置时用下一行的完整对象帧。 |
| `DEKOPHONY_STREAM_IN_OBJECT_FRAME` | 调用 `dekophony_stream_push_object_frame` 同步提交[完整对象帧](object-audio-abi.md)，保留实际帧长。支持扬声器或双耳输出。 |

其中 `DEKOPHONY_STREAM_IN_CORE_PCM` 用作配对数据的缓冲类型。要处理独立的多声道节目，请选 `DEKOPHONY_STREAM_IN_PCM_LAYOUT`。固定位置音源的两项默认元数据偏移均为 0。

C 流将 `binaural_tail_seconds = 0` 解释为默认的 5 秒。需要明确指定 0 秒时，同时设置 `reserved_binaural_flags = DEKOPHONY_STREAM_F_EXPLICIT_TAIL`。该标志只影响流接口。

- **声道与单位**　`sample_count`、`consumed_samples`、`produced_samples` 均按每声道采样数计。`consumed_bytes` 只计裸流字节。每次检查返回值后再使用相应计数。
- **读出 PCM**　查询 `dekophony_stream_status` 得到 `output_channels`。调用 `pull` 前设置 `out_pcm` 和每声道容量 `sample_count`。返回时 `sample_count` 会被实际产出数覆盖，下次调用必须重填容量。扬声器和双耳返回交错 float32。双耳可能连续多次返回零对采样，详见[缓冲与排空](../module/rosella_binaural_renderer/README.md#缓冲与宿主适配)。
- **接收场景和 PCM**　选择 `DEKOPHONY_STREAM_OUT_OBJECT_FRAME`，用 `dekophony_stream_create_object_source` 为 E-AC-3 或多声道 PCM 注册同步回调。详见[跨库传帧示例](object-audio-abi.md#核心库的对象帧输出)。
- **读出对象**　`DEKOPHONY_STREAM_OUT_PCM_OBJECTS16` 返回连续的 `[16][1536]` 帧，平面 0 为 LFE。这条路径仅传音频。建议以 1536 的整数倍为容量读取。小容量读取会切分线性缓冲，拼齐整帧后再按平面解释。禁止对象 16 路输入再选择相同输出。CLI 的 `--keep-raw` 文件则按采样时刻交错。
- **结束和复用**　边推边拉。输入结束后调用 `dekophony_stream_flush`，继续读取至空。`ended` 表示已经结束输入，缓冲里仍可能有音频。`dekophony_stream_reset` 丢弃未取走的数据，重置解析、重建、渲染与计数器。复用时从新节目的起点开始。同一实例不支持直接跳到中间。使用完调用 `dekophony_stream_destroy`。

### 最小 C 示例

下面将一个时刻的立体声送入固定位置音源，渲染到 2.0。为了展示补齐，示例先结束输入，再读出唯一一帧。长节目应在每次推入之后就读取已有输出。

```c
#include "dekophony_stream.h"

int main(void) {
    dekophony_stream_config cfg = {0};
    cfg.struct_size = sizeof cfg;
    cfg.struct_version = DEKOPHONY_ABI_VERSION;
    cfg.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    cfg.pcm_layout = "2.0";
    cfg.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    cfg.speaker_layout_name = "2.0";
    dekophony_stream *s = NULL;
    if (dekophony_stream_create(&cfg, &s) != DEKOPHONY_OK) return 1;

    const float pair[] = {0.25f, 0.0f};
    dekophony_stream_buffer in = {0}, out = {0};
    in.struct_size = sizeof in;
    in.struct_version = DEKOPHONY_ABI_VERSION;
    in.kind = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    in.channels = 2;
    in.sample_rate = 48000;
    in.pcm = pair;
    in.sample_count = 1;

    float stereo[2 * DEKOPHONY_FRAME_SAMPLES];
    out.struct_size = sizeof out;
    out.struct_version = DEKOPHONY_ABI_VERSION;
    out.kind = DEKOPHONY_STREAM_OUT_SPEAKER;
    out.out_pcm = stereo;
    out.sample_count = DEKOPHONY_FRAME_SAMPLES;
    uint32_t used = 0, got = 0;
    int ok = dekophony_stream_push(s, &in, &used, NULL) == DEKOPHONY_OK && used == 1 &&
             dekophony_stream_flush(s) == DEKOPHONY_OK &&
             dekophony_stream_pull(s, &out, &got) == DEKOPHONY_OK &&
             got == DEKOPHONY_FRAME_SAMPLES && stereo[0] == 0.25f;
    dekophony_stream_destroy(s);
    return ok ? 0 : 2;
}
```
