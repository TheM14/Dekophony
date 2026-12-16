# E-AC-3 Decoder

**目前没有自主实现 E-AC-3 解码算法。** [Decoder 公共接口](include/dekophony/eac3_decoder.h)的占位实现封装 FFmpeg 命令行，解出基础多声道音频，再按帧返回内存中的 PCM。

本组件还提供独立的[同步帧读取器](include/dekophony/eac3_reader.h)，供文件任务和 JOC Rebuilder 复用。它识别 AC-3 与 E-AC-3 的帧边界，读取子流标识和声道配置，并给同一音频帧内的所有子流分配相同的帧号。此步骤无需启动 FFmpeg。JOC 矩阵解析和对象重建由 [JOC Rebuilder](../joc_rebuilder/README.md) 负责。

- 输入为从头开始的裸码流路径、预计的总音频帧数和核心布局。容器由文件前端先提取第一条音轨。[文件适配接口](include/dekophony/eac3_file_input.h)与后端无关的 `Decoder` 契约分开声明。[进程调用](src/ffmpeg/process.cpp)只供本组件的解封装和 FFmpeg 解码使用。实际项目用码流分组计数和 Rebuilder 识别的布局。
- 输出为 48 kHz、每声道 1536 个采样的交错 float32 帧，带起始采样编号和布局。六声道显式指定 `-ac 6`，八声道保留原顺序。完整命令、声道表、错误及替换步骤见[接口说明](docs/eac3-decoder.md)。
- 构建需要 CMake 3.20+ 和 C++20。运行默认后端需要能解 E-AC-3 的 `ffmpeg`，可设置环境变量 `FFMPEG`，否则从 PATH 查找。主 CLI 可用 `--ffmpeg PATH` 覆盖。`make_pcm_reader` 只读已有 PCM，运行时不需要 FFmpeg。

从仓库根目录独立构建并测试

```sh
cmake -S module/eac3_decoder -B build/decoder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/decoder --config Release --target eac3_decoder_tests
ctest --test-dir build/decoder -C Release -R "^decoder_" --output-on-failure
```

只需库时构建 `eac3_decoder`。下例读取一个已知为 **4 帧 5.1** 的文件，与可选的 CTest 生成样本对应。调用方通过 CMake 链接 `eac3_decoder`。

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

[独立测试](tests/test_decoder.cpp)覆盖直接读 PCM 和真实子进程。配置时找不到 FFmpeg 时只注册前者。未来自主后端实现同一组 `Decoder` 操作，在 CLI 选择它即可。下游仍然接收相同的 [CorePcmFrame](../../include/dekophony/core_pcm.h)。

## 动态库

同一份源码还生成 `dekophony_eac3` 动态库。链接该目标并包含 [dekophony_eac3.h](include/dekophony_eac3.h) 可直接通过 C ABI 调用，详见[会话与缓冲区寿命](docs/eac3-decoder.md#动态库会话)。FFmpeg 后端仍需可执行文件。
