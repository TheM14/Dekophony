# OAMD Parser

`oamd_parser` 读取一个完整的 ID11 载荷，将节目声明、Bed 标签、对象属性、时间块和 Trim 信息展开为 [`audio::Scene`](../../docs/object-audio.md)。它只解析元数据，不解码 PCM，也不选择扬声器或双耳算法。调用方负责提取载荷、保留外层采样偏移并对齐 PCM。

## 独立构建

需要 CMake 3.20 以上和 C++20 编译器。从仓库根目录执行以下命令。

```sh
cmake -S module/oamd -B build/oamd -DCMAKE_BUILD_TYPE=Release
cmake --build build/oamd --config Release
ctest --test-dir build/oamd -C Release --output-on-failure
```

## 读取一帧

链接 CMake 目标 `oamd_parser`，将 ID11 的首字节地址和字节数传给 [`parse_id11_state`](include/oamd_parser.h)。仅在返回成功后使用结果。场景数据由 `OamdUpdate` 持有，分块和多对象信息在 `frame_state` 中。

```cpp
#include "oamd_parser.h"

dekophony::Status read_scene(const std::uint8_t* payload, std::size_t size,
                       dekophony::audio::Scene& scene) {
    dekophony::oamd::OamdUpdate update;
    auto status = dekophony::oamd::parse_id11_state(payload, size, &update);
    if (status.ok()) { scene = update.frame_state; }
    return status;
}
```

旧入口 `parse_id11` 只接受能放入 16 槽、单位置块视图的载荷。只需要节目布局或 Trim 时，可调用 `parse_id11_bed_assignments` 或 `parse_trim`。ID11 内部时间、坐标和属性换算见[对象重建数学第 11 节](../joc_rebuilder/docs/joc-rebuilder-math.md)，解析样例见[接口说明](docs/oamd-parser.md)与[独立测试](tests/test_oamd_metadata.cpp)。
