# Rosella 共享库 C 接口

[构建与静态库](../README.md) · [C 头文件](../include/dekophony_rosella.h) · [对象帧 C ABI](../../../docs/object-audio-abi.md) · [模型与时间轴](rosella-binaural.md) · [数值对照测试](../tests/test_rosella_abi.cpp)

`dekophony_rosella` 从 48 kHz 对象帧生成左右耳交错的 float64 PCM。它使用与静态目标 `rosella_binaural_renderer` 相同的实现，可以独立于 `dekophony_core` 使用。通过 CMake 链接 `dekophony_rosella` 即可取得所需的公共包含路径。手动集成时，加入本模块的 `include/` 和仓库根目录的 `include/`，Windows 链接 `dekophony_rosella.lib` 并部署同一构建的 `dekophony_rosella.dll`。

## 会话与参数

1. 核对 `dekophony_rosella_abi_version()` 和 `DEKOPHONY_ROSELLA_ABI_VERSION`。v1 覆盖本模块的配置和统计记录，输入帧另按对象音频 ABI v1 检查。
2. 调用 `dekophony_rosella_config_init`，指定 UTF-8 的 `model_path` 并创建会话。模型由 DLL 载入一次，路径只在创建期间借用。成功后可用 `dekophony_rosella_model_summary` 读取 UTF-8 摘要，指针在会话销毁前有效。
3. `profile` 默认为 `DEKOPHONY_ROSELLA_MID`，另有 `NEAR`、`FAR`。`filterbank` 默认为 `DEKOPHONY_ROSELLA_PUBLIC`，也可选 `DEKOPHONY_ROSELLA_CAPTURED`。`tail_seconds` 默认 5 秒，显式传 0 表示零秒预算，滤波器排空仍可能产生采样。外层文件任务与流配置的默认值由各自入口解释。
4. 一个实例顺序处理一个节目。从 PTS 0 逐帧调用 `dekophony_rosella_render`。输入只在本次调用中借用，帧长可变，同一节目平面数固定。最后调用 `dekophony_rosella_finish` 取齐缓冲的节目内容和尾声。重复结束返回空，复用时先 `dekophony_rosella_reset`。复位保留模型和配置。
5. `dekophony_rosella_get_stats` 返回已输入的每声道采样数、元数据更新次数、位置过渡次数及已补偿的延迟。调用者无需再次裁剪延迟。

## 缓冲区所有权

用 `dekophony_rosella_pcm_create` 建立可复用的输出缓冲区。每次成功的 `render` 或 `finish` 替换指定缓冲区的内容。`dekophony_rosella_pcm_data` 返回只读指针和每耳采样数 `N`，对应 `2 * N` 个 double，顺序为 `L0, R0, L1, R1, …`。空输出返回空指针且 `N = 0`。Rosella 按批次处理，允许多帧暂时没有输出。

输出由 DLL 持有，直到同一个缓冲区被再次用作输出或销毁。独立的缓冲区可在渲染器复位或销毁后继续读取。同步处理可循环使用同一缓冲区。异步写盘时，生产者把缓冲区句柄交给写线程，再用另一个空闲缓冲区渲染。写线程用完后再归还句柄。同一缓冲区禁止同时读写。分别用 `dekophony_rosella_pcm_destroy` 和 `dekophony_rosella_destroy` 释放缓冲区和会话，释放完全部句柄后才能卸载 DLL。

## 最小 C 示例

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

状态函数返回固定宽度的 `int32_t`，见[状态码](../../../include/dekophony/error.h)。失败时丢弃本次输出。用 `dekophony_rosella_last_error(&stage)` 获取消息和阶段名，两者应在同一线程下一次返回状态码的调用前复制。模型错误、不可恢复的时间线错误及复位规则见[错误处理](rosella-binaural.md)。缓冲区创建失败直接返回空指针。
