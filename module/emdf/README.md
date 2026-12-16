# EMDF Parser

`emdf_parser` 从一段内存中定位 EMDF 容器，解析目录并提取载荷。它保留每个载荷的 ID、起始位、字节数、采样偏移和可选组号。解析器不解释载荷内容。将 ID11 和 ID14 配对、检查嵌套和处理多个候选容器的规则由 [JOC Rebuilder](../joc_rebuilder/src/bitstream/joc_container.cpp) 维护。

## 独立构建

需要 CMake 3.20 以上、C++20 编译器和仓库公共头文件。从仓库根目录执行以下命令。

```sh
cmake -S module/emdf -B build/emdf -DCMAKE_BUILD_TYPE=Release
cmake --build build/emdf --config Release
ctest --test-dir build/emdf -C Release --output-on-failure
```

## 提取载荷

链接 CMake 目标 `emdf_parser`。下例从已知的容器起始位提取指定 ID 的载荷。若起始位未知，可先调用 `marker_offsets`，再用 `parse_at` 逐个验证候选。同步字可能出现在其他数据中，单独命中同步字无法证明容器有效。

```cpp
#include "emdf_parser.h"

bool extract(const std::uint8_t* data, std::size_t size, std::size_t start_bit,
             std::uint8_t id, std::vector<std::uint8_t>& bytes) {
    dekophony::emdf::Container container;
    if (!dekophony::emdf::parse_at(data, size, start_bit, &container).ok()) { return false; }
    const auto* entry = container.find(id);
    return entry && dekophony::emdf::extract_payload_bytes(data, size, *entry, &bytes).ok();
}
```

- `size` 和 `raw_size` 的单位是字节。`start_bit` 和 `bit_offset` 相对于原始缓冲区，从最高位起计。目录只记录偏移，提取时要传回同一缓冲区。成功提取的字节由调用方持有。
- 当前接受 `version = 0`、`key_id = 0` 的容器，载荷容量沿用 [`DEKOPHONY_MAX_EMDF_PAYLOADS`](../../include/dekophony_core.h) 的 16 项上限。没有 JOC 重建器或音频解码器的链接依赖。
- `parse_at` 和 `extract_payload_bytes` 返回 [`Status`](../../include/dekophony/status.h)，可检查错误码、阶段和消息。`find` 未找到指定 ID 时返回空指针。

[接口说明](docs/emdf-parser.md)列出解析顺序和字段单位。[公共头文件](include/emdf_parser.h)与[独立测试](tests/test_emdf_parser.cpp)给出各入口的用法。提取 ID11 后可直接传给 [OAMD Parser](../oamd/README.md)。
