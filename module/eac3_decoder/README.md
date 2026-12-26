# E-AC-3 Decoder

[English](README.en.md) · [独立构建](#独立构建) · [最小调用示例](#最小调用示例) · [解码会话](#解码会话与调用顺序) · [PCM 帧格式](#pcm-帧格式与声道顺序) · [原生解码](#原生解码与容器输入) · [共享库 C 接口](#动态库会话) · [数学模型](docs/eac3-decoder-math.md)（[EN](docs/eac3-decoder-math.en.md)）

[默认解码会话](include/dekophony/eac3_decoder.h) 在进程内将 E-AC-3 裸流解码为多声道 PCM，按需读帧，无需外部程序或临时 PCM。[原生流式接口](include/dekophony/eac3_raw.h) 支持多种采样率和块数。

输入为从头开始的 E-AC-3 裸码流、音频帧总数与核心布局。输出为 48 kHz 交错 float32，每帧每声道 1536 点。同步帧读取器可以独立使用。JOC 矩阵解析和对象重建由 [JOC Rebuilder](../joc_rebuilder/README.md) 负责。

## 独立构建

需要 CMake 3.20+ 和 C++20 编译器。从仓库根目录执行以下命令。

```sh
cmake -S module/eac3_decoder -B build/decoder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/decoder --config Release
ctest --test-dir build/decoder -C Release --output-on-failure
```

[文件输入](src/file_input.cpp)把容器交给[解复用器](src/eac3_demux.cpp)选轨，按格式读取 [MP4](src/mp4_demux.cpp)、[Matroska](src/matroska_demux.cpp) 或 [MPEG-TS](src/mpeg_ts_demux.cpp) 音频包。[流式解码器](src/eac3_raw.cpp)接收基本流，依次处理[帧语法](src/eac3_parser.cpp)、[位分配和反量化](src/eac3_quantization.cpp)、[逆变换](src/eac3_transform.cpp)与 [PCM 合成](src/eac3_render.cpp)。

## 最小调用示例

仅使用解码库时，构建并链接 CMake 目标 `eac3_decoder`。下例读取一个包含 **4 帧 5.1** 音频的文件，对应 CTest 的 `decoder_fixture` 合成样本。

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

[同步帧读取接口](include/dekophony/eac3_reader.h)的[实现](src/eac3_reader.cpp)从连续字节中切出 AC-3 和 E-AC-3 同步帧，解析帧长、子流标识和声道配置。读取器从 0 开始编号。独立子流 0 开始下一组，AC-3 核心按独立子流 0 处理。[文件读取](include/dekophony/eac3_file_input.h)、Trim 探测、元数据报告与 Rebuilder 共用这个帧号。

`dekophony::eac3::FrameReader` 可在 PCM 后端启动前使用。用 `push` 追加字节，循环调用 `next` 取出同步帧。`Ok` 表示取到一帧，`End` 表示当前没有完整帧，`Fail` 时从 `error()` 和 `error_message()` 读取错误。输入结束后调用 `finish()` 并继续读取，末尾残帧此时会报错。`Frame::data` 借用读取器的缓冲区，请在下一次 `push` 或销毁读取器前消费。该头文件与 `dekophony/eac3_decoder.h` 分离，替换 PCM 后端只需遵循下述 PCM 契约。

当前公开接口是 C++20 源码接口，供同一工具链下编译链接。头文件不需要媒体库头文件。文件与流式调用分别使用 `dekophony_task_execute` 与 `dekophony_stream_push`。

`dekophony::eac3::read_skip_fields` 接收一个完整同步帧，按音频块顺序返回非空 `skipfld` 的起始位（相对同步字）及字节数。它复用音频块语法解析器，无需合成 PCM。无字段或帧校验、语法解析失败时返回空列表。

## 解码会话与调用顺序

`dekophony::decoder::Decoder` 的对象由调用方独占。一个实例顺序处理一条输入。允许在不同线程上先后调用，例如主线程打开、生产线程读取、线程结束后主线程关闭。不要并发操作同一实例。

| 操作 | 成功时的约定 |
|---|---|
| `check() const` | 原生解码器直接返回成功。自定义后端可在此检查运行条件，不解码。 |
| `open(const DecodeRequest&)` | 重开时丢弃旧会话，从采样 0 开始。调用方保证输入文件在会话中可读。 |
| `read(CorePcmFrame&, bool& eof)` | 每次只返回一个完整帧。成功且 `eof == false` 才能使用帧内容。最后一帧之后，重复读取都成功且 `eof == true`。 |
| `close()` | 关闭输入文件，释放解码状态。可重复调用。要从头播放，重新打开输入。 |

`DecodeRequest` 各字段如下。

| 字段 | 含义 |
|---|---|
| `elementary_path` | UTF-8 裸码流文件路径，含全部子流。外部 PCM 读取器忽略此字段。 |
| `layout` | 这一会话应输出的声道身份及次序，必须已知。文件任务使用 Rebuilder 从首个完整有效组得到的 `layout()`。独立调用者也可直接指定已知布局。 |
| `frame_count` | 完整输入的音频帧总数，正整数。文件任务通过分组计数获得。 |
| `dynamic_range_scale` | 0 至 1 的动态范围压缩比例，默认 0，关闭相应动态范围处理。 |
| `target_level` | 对白目标 −31 至 −1 dBFS，默认 0 关闭。 |
| `frame_limit` | 可选的播放前缀长度，单位为音频帧。0 读到末尾，非零时取它和总帧数的较小值。 |

文件前端可额外包含 [`dekophony/eac3_file_input.h`](include/dekophony/eac3_file_input.h)。`ElementaryFile::prepare()` 直接使用标准字序的裸流，其他输入由[文件前端](#容器选轨与时间戳)提取或转换。临时基本流由 `ElementaryFile` 管理，销毁该实例后路径失效。`SyncframeFile::next` 返回 `false` 后检查 `status()` 区分正常结束和读取失败。`count_audio_frames` 只统计首个错误前已读到的音频帧，不能替代完整性检查。

`make_default_decoder()` 返回原生后端。`make_pcm_reader(path)` 返回遵守相同读帧约定的外部 PCM 源。后者使用已经解码好的样本，不会再施加动态范围或目标电平控制。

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

## 原生解码与容器输入

[RawDecoder](include/dekophony/eac3_raw.h) 接受任意分块的压缩字节，输出一个节目的离散声道。它以独立子流 0 为时间片起点，校验编号、采样率和块数。每个时间片交付每声道 `256 × B` 点，B 为 1、2、3 或 6。依赖流按 `chanmap` 替换原位置或补充新位置。输出 `RawPcm` 提供交错 double、声道位置、实际采样率、起始样点和掩蔽标记。每个选中的同步帧都记录字节偏移、CRC、BSI 边界、各块控制字和实际增益、尾数范围、addbsi、skip 和 aux 位区间。位号从该同步字起算，使用这些范围的调用方需自行保留压缩字节。

```cpp
#include "dekophony/eac3_raw.h"

using namespace dekophony::eac3;
// 为同一条流保留 decoder，每次收到字节或到达流尾时调用。
RawDecoder::Result feed(RawDecoder& decoder, std::span<const std::uint8_t> bytes,
                        bool final_chunk, void (*consume)(const RawPcm&)) {
    decoder.push(bytes);
    if (final_chunk) { decoder.finish(); }
    RawPcm pcm;
    for (;;) {
        const auto result = decoder.next(pcm);
        if (result != RawDecoder::Result::Frame) { return result; }
        consume(pcm);
    }
}
```

返回 `NeedInput` 时继续供数，`End` 表示正常结束，`Error` 时检查 `decoder.status()`。

- **时序与恢复**　包尾不封片。下一独立流 0 或 `finish()` 才封片，末尾残帧报错。CRC 或语法错误让整条同步帧用零频谱接续旧窗尾，保留时间，错误记在 `streams[i].error`。失步后只接受 CRC 通过的完整节目起点。丢失的未知时长不作猜测。中断时用 `reset(新样点)` 重新定位，清空前视、尾窗、抖动和瞬态历史。历史不足、迟到或重叠的瞬态跳过并记录警告。
- **版本**　默认 ETSI TS 102 366 V1.4.1。常规采样率为 48、44.1 和 32 kHz。增强耦合按幅度分发，跳过每个后续声道的 `9(K−1)` 位保留区。显式选择 `RawOptions::standard = Standard::Atsc2018` 后，改读 K 组角度和混沌码，使用相邻块作复数相位投影。跨帧时最多多等待一个时间片，缺邻块补零。单位零角按该模型恢复一半幅度。ATSC 的 24、22.05 和 16 kHz 路径采用实验性半带号听阈和显式衰减减半。
- **音量**　原生接口默认对白目标 −31 dBFS，文件适配层沿用 0，即不调节对白。普通动态控制默认关闭，比例 0 到 1，先缩放有符号控制字并就近舍入，正中取偶。重压缩优先整帧 compr，缺失回到普通动态控制。核心使用独立流控制字，完整扩展节目使用最后一个关联依赖流的控制字。增益在窗重叠之前逐块施加。默认保留浮点余量，原生接口显式设置 `clip` 时在重叠相加后限幅。
- **数值配置**　使用整数位分配、双精度 AHT、FFT 实现的长短逆变换和 257 项累加的 KBD 窗。按节目、子流、位置、用途分配 64 位线性同余随机源，抖动为均匀噪声乘 1/√2，SPX 用单位方差噪声。瞬态处理使用互补 Hann 淡入淡出。无额外全通去相关、定点兼容处理、下混或重采样。

`make_default_decoder()` 在 `open` 时只准备首帧，后续按需读文件。仅接受符合上表的 48 kHz 六块时间片，不擅自拼接短帧。请求 5.1 时只取独立流。完整读取时校验总帧数，限制前缀时只检查已读取部分。固定 C 接口没有独立的掩蔽标志，需要诊断信息时使用 `RawDecoder`。共享库的 C ABI 为 2，使用 `dekophony_eac3_create_default` 创建内置解码器。

### 容器选轨与时间戳

[文件前端](src/file_input.cpp)按内容识别输入。标准字序裸流直接沿用原路径。容器和字交换裸流在私有临时目录生成一份压缩基本流，解码、JOC 和元数据共用该文件。释放输入句柄时删除临时文件。外部 `--bed` 仍读取无头小端 float32 PCM，可只提供时长限制所需的整帧前缀。从外部解复用器接收裸流时，使用[命令行标准输入](../../README.md#从标准输入读取音频)。

| 输入 | 原始轨号 | 选中轨的包与时间 |
|---|---|---|
| Blu-ray EB3 | 单轨 | 每组音频帧从 16 字节时间码头（`01 10`）开始。按同步帧长度读出核心及其扩展子流，合为一个包。来源偏移不含头部，播放时间由采样数决定 |
| MP4/M4A、分片 MP4 | `track_ID` | 按普通样本表或分片索引读取 `ec-3` 样本，保留 `dec3` 配置、轨道时基和编辑偏移。独立媒体段需匹配的 `--init-segment` |
| MKV/MKA | `TrackNumber` | 读 `A_EAC3`，拆开 Xiph、固定长度或 EBML lacing，恢复剥离的帧头。时间戳以纳秒表示，扣除 CodecDelay |
| TS、M2TS | 节目号和 PID | 解析 188、192、204 字节物理包及 PAT/PMT，识别 ATSC、DVB 和 HDMV 信令。每个 PES 保留分段来源，展开 90 kHz 时间戳回绕 |

普通 MP4/M4A 的样本数必须与分块表和解码时长表 `stts` 一致。可选的显示时间偏移表 `ctts` 只作用于已有样本。读取器保留表内偏移，未覆盖的样本使用 `PTS = DTS`，跳过样本数为零的表项并忽略多余偏移。表项字节不完整或样本超出 `mdat` 范围仍会报错。

用 `--program` 限定 TS 节目，`--audio-track` 指定原始十进制轨号。指定的轨道必须是可读的明文 E-AC-3。自动选择时先匹配 `--audio-language` 语言标签，再比较启用和默认标志。C 接口将 [`dekophony_input_selection`](../../include/dekophony_input.h) 传给 `dekophony_eac3_input_create_selected` 或 `dekophony_task_execute_with_input`。全零结构使用自动选择。

[C++ 包接口](include/dekophony/eac3_demux.h)支持文件、内存和可定位的短读回调。回调可接管包内字节，`Report` 提供轨道表、选中下标、音频帧数与每声道编码样点数。读取成功后再提交输出。可直接将各包的 `payload` 送给同一个 `RawDecoder`，仅在输入结束时调用 `finish()`。PES 时间戳锚定包内起始的第一个新访问单元，包头可能是上一帧的尾部。

文件任务从编码样点 0 开始，保留完整帧。容器时间戳、末帧较短的展示时长和 DiscardPadding 供包接口使用。加密、加扰、外部媒体引用、复杂编辑、播放列表和跨断点拼接不受支持。检测到断流或不兼容的节目重映射会报错。

## 错误处理与后端替换

每次操作检查 `dekophony::Status::ok()`。失败时读取 `code()`、`stage()` 和 `message()`。参数有误返回 `DEKOPHONY_ERR_INVALID_ARGUMENT`，未打开会话就读取返回 `DEKOPHONY_ERR_STATE`，找不到输入文件返回 `DEKOPHONY_ERR_INPUT_NOT_FOUND`。末尾同步帧不完整会报 `DEKOPHONY_ERR_BITSTREAM_TRUNCATED`，实际帧数或声道布局与请求不符会报 `DEKOPHONY_ERR_INPUT_FORMAT`。读取失败时丢弃当前输出，重新打开输入后再读。

[CLI](../../core/cli/dekophony.cpp) 通过 `dekophony_task_config` 选择输入。指定 `--bed` 时，`bed_path` 指向已经对齐的 float32 PCM。省略时使用原生解码器。共享库的[文件任务入口](../../core/api/dekophony_task_api.cpp)通过 `file_decoder` 创建相应的 C++ 实例，交给 `task::validate` 和 `task::run`。所有权留在库内。`--backend` 保持原有 DSP 含义。

自编实现继承 `Decoder`，实现 `open/read/close`，按需实现 `check`。替换默认解码时，只需在文件任务入口的工厂接入实现并调整链接目标。要保留多个可选后端，在 CLI 与这个入口传递对应选择。容器提取可继续独立使用，重建、渲染及导出组件不参与选择。

[集成测试](../../tests/test_core.cpp)中的 `test_injected_pcm_decoder` 给出可运行的最小后端。它只接受一帧 5.1 的请求，在内存中产生一个 LFE 脉冲并交给文件任务。测试不提供 `--bed` 文件，核对输出中唯一非零样本的平面、采样号和幅度。

## 共享的基础 PCM 视图

[C 结构](../../include/dekophony_core_pcm.h)与 [C++ 视图](../../include/dekophony/core_pcm.h)表示同一帧。`struct_size` 和 `abi_version` 按基础 PCM ABI v1 填写。`layout` 的四个取值区分 5.1、后环绕 7.1、前高 5.1.2 和顶中 5.1.2。采样率为 48000，每声道 1536 点，交错 float32 元素总数为 9216 或 12288。`pts_samples` 从 0 开始，帧间增加 1536。处理下一帧之前完成本帧重建。

原有 `Decoder::read` 仍交付拥有数据的 `CorePcmFrame`。`read_view` 可借用解码器已有缓冲区，默认回退到 `read` 和调用者提供的存储。`Rebuilder::rebuild_view` 直接消费这个只读视图。C++ 接口增加虚函数，使用既有实现时应重新编译。跨库只传 C 记录。

## 动态库会话

链接 `dekophony_eac3`。[头文件](include/dekophony_eac3.h)中函数均以 `dekophony_eac3_` 开头。路径为 UTF-8。调用方先核对 `abi_version()`。返回状态码为 0 表示成功，出错时在同一线程立即读取 `last_error(&stage)`，需要保留的文字由调用方复制。

1. 若需要解封装或统计帧数，依次调用 `input_create_selected`、`input_check` 和 `input_prepare`。自动选轨时将 `input_create_selected` 的第二个参数设为 `NULL`。`input_prepare` 提供基本流路径和音频帧总数。同一音频帧中的多个子流共用一个索引。可选用 `scan_create` / `scan_next` / `scan_destroy` 逐个读取同步帧。成功且数据指针为空表示文件结束。下一次读取前使用完当前字节。
2. 文件前端选用 `create_default` 或 `create_pcm`，再 `check` 和 `open`。传入基本流路径、重建器识别的布局、完整音频帧数、动态范围参数、目标电平和帧数上限。上限 0 表示不限。
3. 循环调用 `read`。仅在成功且 `eof == 0` 时使用返回的交错 PCM，通常直接传给 JOC 重建器。在下次读取、关闭、重新打开或销毁前完成消费。无需释放该指针。
4. `close` 允许复用会话，`destroy` 销毁解码器。最后 `input_destroy`，此时临时基本流文件和借用的路径失效。
