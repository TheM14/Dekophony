# JOC Rebuilder

把基础多声道 PCM 和同一时间段的原始同步帧组合成[对象音频帧](../../docs/object-audio.md)。从同步帧中提取 ID14 矩阵和 [ID11 空间元数据](../oamd/README.md)，输出 48 kHz 平面 float32、一路 LFE 和 15 个对象槽。每帧 1536 个采样，未声明或不活动的槽仍占位。

`joc_rebuilder` 静态库包含 E-AC-3 Decoder 的[同步帧读取器](../eac3_decoder/include/dekophony/eac3_reader.h)和独立的 [EMDF](../emdf/README.md)、[OAMD](../oamd/README.md) 解析器。[码流解析代码](src/bitstream/)负责 JOC 容器选择、ID14 矩阵与 Huffman 表、声道布局和跨层检查。调用方可以直接提供 PCM，无需链接解码后端、渲染器或导出器，也无需安装 FFmpeg 或 HRTF 资源。

需要 CMake 3.20+、支持 `std::barrier` 的 C++20 编译器和线程库。从根目录运行

```sh
cmake -S module/joc_rebuilder -B build/rebuilder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/rebuilder --config Release --target joc_rebuilder_tests
ctest --test-dir build/rebuilder -C Release -R "^rebuilder$" --output-on-failure
```

只需库时构建并链接 `joc_rebuilder`。下面的函数接收**恰好一个完整音频帧**的原始字节（含全部子流），以及相同帧的交错 PCM。多帧输入要复用同一实例，最后才调用 `finish_metadata`。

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

- [重建内核](src/reconstruction_kernel.cpp)通过[帧适配层](src/kernel_adapter.cpp)接收矩阵和 PCM。底层 C 接口沿用 `ejoc_renderer_*` 名称。
- [对象重建数学](docs/joc-rebuilder-math.md)从码流时间基准出发，按信号流程推导增益、QMF 分析、相移、参数带分配、矩阵插值与合成。第 9.3 节用两帧输入核对对象和 LFE 输出。
- [English mathematical notes](docs/joc-rebuilder-math.en.md) cover the signal flow and the frame equations.
- [接口与连续调用](docs/joc-rebuilder.md)说明如何分块喂入、对齐帧和处理错误。文件前端通过[只读元数据接口](include/dekophony/metadata_inspection.h)获取诊断摘要、节目 Trim 和 Bed 描述，无需先解码 PCM。
- [独立测试](tests/test_rebuilder.cpp)自行构造输入。自编上游只需提供[相同格式的 PCM](../eac3_decoder/docs/eac3-decoder.md) 和对应码流。自编重建器可直接产生 `ObjectAudioFrame`，在组装层替换本组件。

## 动态库

独立构建还会生成 `dekophony_joc` 动态库。它接收同步帧字节和交错基础 PCM，直接交付[对象帧](../../include/dekophony_object_audio.h)。内含同步帧读取、EMDF、OAMD 与重建内核，可单独加载，无需 FFmpeg、核心库或渲染器。参见 [C 头文件](include/dekophony_joc.h)与[缓冲区示例](docs/joc-rebuilder.md#动态库与输出缓冲区)。
