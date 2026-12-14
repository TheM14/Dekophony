# JOC Rebuilder

把基础多声道 PCM 和同一时间段的原始同步帧组合成[对象音频帧](../../docs/object-audio.md)。从同步帧中提取 ID14 矩阵和 ID11 空间元数据，输出 48 kHz 平面 float32、一路 LFE 和 15 个对象槽。每帧 1536 个采样，未声明或不活动的槽仍占位。组件不调用 FFmpeg，不依赖 Decoder、扬声器、双耳、HRTF 或导出器。

需要 CMake 3.20+、支持 `std::barrier` 的 C++20 编译器和线程库。从根目录运行

```sh
cmake -S src/joc_rebuilder -B build/rebuilder -DCMAKE_BUILD_TYPE=Release -DJOC_BUILD_TESTS=ON
cmake --build build/rebuilder --config Release --target joc_rebuilder_tests
ctest --test-dir build/rebuilder -C Release -R "^rebuilder$" --output-on-failure
```

只需库时构建并链接 `joc_rebuilder`。下面的函数接收**恰好一个完整音频帧**的原始字节（含全部子流），以及相同帧的交错 PCM。多帧输入要复用同一实例，最后才调用 `finish_metadata`。

```cpp
#include "joc/rebuilder.h"

bool rebuild_one(std::span<const std::uint8_t> bytes,
                 const joc::audio::CorePcmFrame& pcm,
                 joc::audio::ObjectAudioFrame& out) {
    joc::rebuild::Rebuilder r;
    return r.open().ok() && r.push_metadata(bytes).ok() &&
           r.finish_metadata().ok() && r.ready() &&
           r.rebuild(pcm, out).ok() && out.valid();
}
```

- [对象重建数学](../../docs/joc-rebuilder-math.md)从码流时间基准出发，按信号流程推导增益、QMF 分析、相移、参数带分配、矩阵插值与合成。第 9.3 节用两帧输入核对对象和 LFE 输出。
- [接口与连续调用](../../docs/joc-rebuilder.md)说明如何分块喂入、对齐帧和处理错误。
- [独立测试](../../tests/test_rebuilder.cpp)自行构造输入。自编上游只需提供[相同格式的 PCM](../../docs/eac3-decoder.md) 和对应码流。自编重建器可直接产生 `ObjectAudioFrame`，在组装层替换本组件。
