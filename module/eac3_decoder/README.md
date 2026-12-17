# E-AC-3 Decoder

[English](README.en.md) · [独立构建](#独立构建) · [最小调用示例](#最小调用示例) · [解码会话](#解码会话与调用顺序) · [PCM 帧格式](#pcm-帧格式与声道顺序) · [FFmpeg 后端](#ffmpeg-命令行占位实现) · [共享库 C 接口](#动态库会话)

**目前没有自主实现 E-AC-3 解码算法。** [Decoder 公共接口](include/dekophony/eac3_decoder.h)的占位实现封装 FFmpeg 命令行，解出基础多声道音频，再按帧返回内存中的 PCM。

输入为从头开始的 E-AC-3 裸码流、音频帧总数与核心布局。输出为 48 kHz 交错 float32，每帧每声道 1536 点。同步帧读取器可以独立使用，无需启动 FFmpeg。JOC 矩阵解析和对象重建由 [JOC Rebuilder](../joc_rebuilder/README.md) 负责。

## 独立构建

需要 CMake 3.20+ 和 C++20 编译器。运行默认后端需安装支持 E-AC-3 的 `ffmpeg`，也可通过 `make_pcm_reader` 读取已有 PCM。从仓库根目录执行以下命令。

```sh
cmake -S module/eac3_decoder -B build/decoder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/decoder --config Release --target eac3_decoder_tests
ctest --test-dir build/decoder -C Release -R "^decoder_" --output-on-failure
```

[独立测试](tests/test_decoder.cpp)覆盖直接读 PCM 和真实子进程。配置时找不到 FFmpeg 时只注册前者。

## 最小调用示例

仅使用解码库时，构建并链接 CMake 目标 `eac3_decoder`。下例读取一个包含 **4 帧 5.1** 音频的文件，与可选的 CTest 测试样本对应。

```cpp
#include "dekophony/eac3_decoder.h"

int main() {
    auto decoder = dekophony::decoder::make_default_decoder();
    if (!decoder->open({"decoder_fixture.eac3", dekophony::audio::CoreLayout::Surround51, 4}).ok()) {
        return 1;
    }
    dekophony::audio::CorePcmFrame frame;
    bool eof = false;
    for (;;) {
        if (!decoder->read(frame, eof).ok()) { return 2; }
        if (eof) { break; }
        if (!frame.valid()) { return 3; }  // 此处可交给 Rebuilder
    }
    decoder->close();
}
```

## 输入码流与同步帧分组

Decoder 与 JOC Rebuilder 从同一条基本流中分别取得基础 PCM 和对象重建元数据，按音频帧号对齐。独立子流和依赖子流可以覆盖同一段时间，两个同步帧也可能只对应每声道 1536 个采样。分组规则见[重建会话](../joc_rebuilder/README.md#重建会话与调用顺序)。

[同步帧读取接口](include/dekophony/eac3_reader.h)的[实现](src/eac3_reader.cpp)从连续字节中切出 AC-3 和 E-AC-3 同步帧，解析帧长、子流标识和声道配置。读取器从 0 开始编号。在当前组内再次遇到相同的 `(codec, strmtyp, substreamid)` 时，新同步帧开始下一组，音频帧号加一。[文件读取](include/dekophony/eac3_file_input.h)、Trim 探测、元数据报告与 Rebuilder 共用这个帧号。

`dekophony::eac3::FrameReader` 可在 PCM 后端启动前使用。用 `push` 追加字节，循环调用 `next` 取出同步帧。`Ok` 表示取到一帧，`End` 表示当前没有完整帧，`Fail` 时从 `error()` 和 `error_message()` 读取错误。输入结束后调用 `finish()` 并继续读取，末尾残帧此时会报错。`Frame::data` 借用读取器的缓冲区，请在下一次 `push` 或销毁读取器前消费。该头文件与 `dekophony/eac3_decoder.h` 分离，替换 PCM 后端只需遵循下述 PCM 契约。

当前公开接口是 C++20 源码接口，供同一工具链下编译链接。头文件不需要媒体库头文件。文件与流式调用分别使用 `dekophony_task_execute` 与 `dekophony_stream_push`。

## 解码会话与调用顺序

`dekophony::decoder::Decoder` 的对象由调用方独占。一个实例顺序处理一条输入。允许在不同线程上先后调用，例如主线程打开、生产线程读取、线程结束后主线程关闭。不要并发操作同一实例。

| 操作 | 成功时的约定 |
|---|---|
| `check() const` | 检查运行依赖，默认成功。用于配置校验，不解码。 |
| `open(const DecodeRequest&)` | 重开时丢弃旧会话，从采样 0 开始。调用方保证输入文件在会话中可读。 |
| `read(CorePcmFrame&, bool& eof)` | 每次只返回一个完整帧。成功且 `eof == false` 才能使用帧内容。最后一帧之后，重复读取都成功且 `eof == true`。 |
| `close()` | 幂等，释放会话及自有临时文件。销毁也释放资源。没有 seek，定位需重开并按顺序重放。 |

`DecodeRequest` 各字段如下。

| 字段 | 含义 |
|---|---|
| `elementary_path` | UTF-8 裸码流文件路径，含全部子流。外部 PCM 读取器忽略此字段。 |
| `layout` | 这一会话应输出的声道身份及次序，必须已知。文件任务使用 Rebuilder 从首个完整有效组得到的 `layout()`。独立调用者也可直接指定已知布局。 |
| `frame_count` | 完整输入的音频帧总数，正整数。文件任务通过分组计数获得。 |
| `dynamic_range_scale` | 有限的动态范围压缩比例，默认 0，关闭相应动态范围处理。 |
| `target_level` | 整数目标电平，单位 dB，默认 0 表示不另行指定。可接受的非零范围取决于实现，失败向调用方报告。 |
| `frame_limit` | 可选的播放前缀长度，单位为音频帧。0 读到末尾，非零时取它和总帧数的较小值。 |

文件前端可额外包含 [`dekophony/eac3_file_input.h`](include/dekophony/eac3_file_input.h)。`ElementaryFile::prepare()` 让裸流直接通过，其他容器先提取音轨，临时路径在该实例销毁时失效。`SyncframeFile::next` 返回 `false` 后检查 `status()` 区分正常结束和读取失败。`count_audio_frames` 只统计首个错误前已读到的音频帧，不能替代完整性检查。配置特定可执行文件和工作目录的 `make_ffmpeg_decoder` 仅供组装层使用，统一的 `Decoder` 接口不包含这些参数。

`make_default_decoder()` 返回当前命令行后端。`make_pcm_reader(path)` 返回遵守相同读帧约定的外部 PCM 源。后者使用已经解码好的样本，不会再施加动态范围或目标电平控制。

## PCM 帧格式与声道顺序

令音频帧从 $f=0$ 开始。`audio::CorePcmFrame` 拥有自己的 `std::vector<float> interleaved`。每个采样时刻有 $C$ 个值，索引为 `n * C + c`，其中 $0\le n<1536$、 $0\le c<C$。采样率 `sample_rate` 必须为 48000 Hz，`pts_samples` 等于 $1536f$，从基本流起点计算，不含容器时间戳、重建延迟或元数据偏移。时长为每声道 1536 个采样，即 32 ms。浮点满量程参考幅度为 1，保留原值，不在此处施加用户增益、JOC 增益或逐样本钳位。

| `CoreLayout` | $C$ | 从索引 0 开始的顺序 | 全频段送入矩阵的下标 |
|---|---:|---|---|
| `Surround51` | 6 | L R C LFE Ls Rs | 0 1 2 4 5 |
| `Rear71` | 8 | L R C LFE Lrs Rrs Ls Rs | 0 1 2 6 7 4 5 |
| `Height512` | 8 | L R C LFE Ls Rs Vhl Vhr | 0 1 2 4 5 6 7 |
| `Top512` | 8 | L R C LFE Ls Rs Lts Rts | 0 1 2 4 5 6 7 |

L、R、C 是前左、前右和中置，Ls/Rs 是侧环绕，Lrs/Rrs 是后环绕。Vhl/Vhr 与 Lts/Rts 是码流映射中区分的两对高处声道。索引 3 是独立低频效果声道 LFE。`Unknown` 只在等待布局时使用。当前会话要求布局固定。输入原生顺序不同的后端要在返回前重排。

`valid()` 检查布局、采样率、长度及起始采样是否落在帧边界。Rebuilder 另查布局及下一帧的确切 PTS。缓冲区本身不能证明哪个声音属于哪个物理声道，也无法识别所有整体错位。裸 PCM 提供者须保证通道身份、起点和内容正确，禁止自行预先补延迟。帧可以移动或保留，继续读取只会覆盖传入的那个对象。

**时间原点与后端替换**　PTS 0 指未裁剪的首个解码采样。当前裸流试验中，相对编码前信号，5.1 和 7.1 载体的前左脉冲均晚 256 点。重建器参考通路再延迟 1217 点，得到默认事件补偿 1473 点。三者的测量基准见[重建数学第 11.2 节与附录 C](../joc_rebuilder/docs/joc-rebuilder-math.md)。替换后端时须保持相同的解码起点和完整帧长度。若后端会自动裁去起始填充，应在后端适配时处理，不能只改帧号，或让下游猜测解码器类型。

## FFmpeg 命令行占位实现

[文件前端](src/file_input.cpp)通过[进程封装](src/ffmpeg/process.cpp)调用 FFmpeg。主 CLI 的 `--ffmpeg PATH` 优先于 `FFMPEG` 环境变量，最后查找 PATH 中的 `ffmpeg`。启动时按独立参数传递路径。以下两行用大写单词代表实际路径或数值，方括号表示可选部分。

```text
ffmpeg -hide_banner -loglevel error -y -i INPUT -map 0:a:0 -vn -c:a copy -f eac3 STREAM
ffmpeg -hide_banner -loglevel error [-target_level LEVEL] -drc_scale SCALE -y -i STREAM -map 0:a:0 -vn [-ac 6] -ar 48000 -c:a pcm_f32le -f f32le PCM
```

第一行只在文件前端遇到非 `.ec3`、非 `.eac3` 后缀时使用。只取第一条音轨，复制压缩数据。容器加 `--bed` 或只查看元数据时仍需这一步。裸流配 `--bed` 或 `--metadata-only` 无需 FFmpeg。

第二行由默认 Decoder 在 `open` 时执行。只在目标电平非零时传 `-target_level`，只在六声道时指定 `-ac 6`。八声道必须保留原布局，强制 `-ac 8` 可能把高度对重映射为后环绕。该后端运行到整条输入结束，检查临时文件长度后顺序读取，`--duration` 限制交付的帧数。占位实现的成本包含一次完整解码和整条基础 PCM 的临时磁盘空间。调用方可用 `--work-dir` 指定父目录。组件间只传内存帧。

当前文件实现面向小端平台，文件中每个值是 4 字节小端 float32，无头。完整解码必须正好得到 `frame_count * 1536 * C * 4` 字节。`--bed` 在限制时长时也可只给足够长的完整帧前缀。文件长度只能校验总量，不能区分两种同为八声道的排列。此路径依赖原始声道声明与解码器的原生通道顺序匹配。项目处理的是与上述 48 kHz 时钟对齐的节目，不承诺任意采样率或任意短块组合都可用。

## 错误处理与后端替换

每次操作检查 `dekophony::Status::ok()`。错误包含 `code()`、`stage()`、`message()`。参数有误返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`，未打开读取返回 `DEKOPHONY_ERR_STATE`，缺少执行文件为 `DEKOPHONY_ERR_LIBRARY_MISSING`，输入不存在为 `DEKOPHONY_ERR_INPUT_NOT_FOUND`，长度错误、短读或解码失败通常为 `DEKOPHONY_ERR_INPUT_FORMAT`。失败不产生有效输出。关闭或重新打开后再读。文件任务还会在预期帧数之前收到 EOF 时失败。

[CLI](../../core/cli/dekophony.cpp) 通过 `dekophony_task_config` 选择输入。指定 `--bed` 时，`bed_path` 指向已经对齐的 float32 PCM。省略时，由 `ffmpeg_path` 和 `work_dir` 配置 FFmpeg 后端。共享库的[文件任务入口](../../core/api/dekophony_task_api.cpp)通过 `file_decoder` 创建相应的 C++ 实例，交给 `task::validate` 和 `task::run`。所有权留在库内。`--backend` 保持原有 DSP 含义。

自编实现继承 `Decoder`，实现 `open/read/close`，按需实现 `check`。替换默认解码时，只需在文件任务入口的工厂接入实现并调整链接目标。要保留多个可选后端，在 CLI 与这个入口传递对应选择。容器提取可继续独立使用，重建、渲染及导出组件不参与选择。

[集成测试](../../tests/test_core.cpp)中的 `test_injected_pcm_decoder` 给出可运行的最小后端。它只接受一帧 5.1 的请求，在内存中产生一个 LFE 脉冲并交给文件任务。测试显式指定不存在的 FFmpeg，不给 `--bed` 文件，核对输出中唯一非零样本的平面、采样号和幅度。

## 共享的基础 PCM 视图

[C 结构](../../include/dekophony_core_pcm.h)与 [C++ 视图](../../include/dekophony/core_pcm.h)表示同一帧。`struct_size` 和 `abi_version` 按基础 PCM ABI v1 填写。`layout` 的四个取值区分 5.1、后环绕 7.1、前高 5.1.2 和顶中 5.1.2。采样率为 48000，每声道 1536 点，交错 float32 元素总数为 9216 或 12288。`pts_samples` 从 0 开始，帧间增加 1536。处理下一帧之前完成本帧重建。

原有 `Decoder::read` 仍交付拥有数据的 `CorePcmFrame`。`read_view` 可借用解码器已有缓冲区，默认回退到 `read` 和调用者提供的存储。`Rebuilder::rebuild_view` 直接消费这个只读视图。C++ 接口增加虚函数，使用既有实现时应重新编译。跨库只传 C 记录。

## 动态库会话

链接 `dekophony_eac3`。[头文件](include/dekophony_eac3.h)中函数均以 `dekophony_eac3_` 开头。路径为 UTF-8。调用方先核对 `abi_version()`。返回状态码为 0 表示成功，出错时在同一线程立即读取 `last_error(&stage)`，需要保留的文字由调用方复制。

1. 若需要解封装或统计帧数，先 `input_create`、`input_check` 和 `input_prepare`。后者提供基本流路径和音频帧总数。同一音频帧中的多个子流共用一个索引。可选用 `scan_create` / `scan_next` / `scan_destroy` 逐个读取同步帧。成功且数据指针为空表示文件结束。下一次读取前使用完当前字节。
2. 文件前端选用 `create_ffmpeg` 或 `create_pcm`，再 `check` 和 `open`。传入基本流路径、重建器识别的布局、完整音频帧数、动态范围参数、目标电平和帧数上限。上限 0 表示不限。
3. 循环调用 `read`。仅在成功且 `eof == 0` 时使用返回的交错 PCM，通常直接传给 JOC 重建器。在下次读取、关闭、重新打开或销毁前完成消费。无需释放该指针。
4. `close` 允许复用会话，`destroy` 销毁解码器。最后 `input_destroy`，此时临时基本流文件和借用的路径失效。
