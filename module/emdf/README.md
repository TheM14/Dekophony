# EMDF Parser

[English](README.en.md) · [公共头文件](include/emdf_parser.h) · [独立测试](tests/test_emdf_parser.cpp) · [OAMD Parser](../oamd/README.md)

`emdf_parser` 从一段内存中定位 EMDF 容器，解析目录并提取载荷。它保留每个载荷的 ID、起始位、字节数、采样偏移和可选组号。解析器不解释载荷内容。将 ID11 和 ID14 配对、检查嵌套和处理多个候选容器的规则由 [JOC Rebuilder](../joc_rebuilder/src/bitstream/joc_container.cpp) 维护。

## 独立构建

需要 CMake 3.20 以上、C++20 编译器和仓库公共头文件。无需链接 JOC 重建器或解码器。从仓库根目录执行以下命令。

```sh
cmake -S module/emdf -B build/emdf -DCMAKE_BUILD_TYPE=Release
cmake --build build/emdf --config Release
ctest --test-dir build/emdf -C Release --output-on-failure
```

## 载荷提取示例

链接 CMake 目标 `emdf_parser`。容器可从任意一位开始。下例从已知的起始位提取指定 ID 的载荷。`data` 指向调用方持有的原始缓冲区，`size` 是有效字节数。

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

## EMDF 容器解析流程

1. `marker_offsets(data, size, &offsets)` 搜索同步字 `0x5838`，按起始位从小到大返回候选。已知容器位置时可以跳过搜索。
2. 对每个候选调用 `parse_at(data, size, start_bit, &container)`。只有返回的 `Status::ok()` 为真时才可使用该目录。载荷中偶然出现的同步字也会命中搜索。
3. `container.find(id)` 返回目录中对应条目的指针，没有该 ID 时返回空指针。指针仅在该目录存活且未被改写期间有效。
4. `extract_payload_bytes(data, size, *entry, &bytes)` 将载荷按最高位在前的顺序重新对齐成字节。请传回与第 2 步相同的缓冲区。调用成功后，`bytes` 可独立保存。需要整个容器时可将已验证的目录交给 `extract_container_bytes`。

若传输层提供了分段边界，第 2 步可改用 `parse_fragments(data, size, fragments, &container)`。从同步字起，按物理顺序传入互不重叠的 `{start_bit, bits}` 区间，拼接后的总长度须为整字节。目录仍记录原缓冲区中的物理起始位。跨段时请保留目录项的 `fragments`，上述提取函数会自动跳过段间数据。

## 偏移和长度

| 字段 | 单位及含义 |
| --- | --- |
| `Container::start_bit` | 原始缓冲区内的起始位，首字节最高位为 0 |
| `Container::raw_size` | 包含同步字与长度字段的总字节数 |
| `Container::payload_count` | 有效目录项数 |
| `Payload::bit_offset`、`size` | 原始缓冲区中的载荷起始位和载荷字节数 |
| `Payload::sample_offset` | 外层时间偏移，单位为采样，缺省为 0 |
| `Payload::has_group_id`、`group_id` | 只有声明了组号时才可用它判断载荷之间的关联 |

`bit_offset` 用于从字节中取出载荷，`sample_offset` 用于在波形上定位事件。提取[ID11 场景](../oamd/README.md#场景数据与时间偏移)时请保留原目录项的 `sample_offset`，提取出的载荷字节本身不含这个外层字段。

例如起始位为 3、载荷位偏移为 59 时，载荷从原始缓冲区第 7 号字节内的第 3 位开始。直接从第 7 号字节复制会多读前 3 位。独立测试逐一检查了 8 种起始对齐。

当前接受 `version = 0`、`key_id = 0` 的容器，载荷数上限为 16（[`DEKOPHONY_MAX_EMDF_PAYLOADS`](../../include/dekophony_core.h)）。重复 ID、越界长度或缺少终止符会使解析失败。`parse_at` 和提取操作的错误码、阶段和消息由 [`Status`](../../include/dekophony/status.h) 提供。

[公共头文件](include/emdf_parser.h) · [独立测试](tests/test_emdf_parser.cpp) · [OAMD Parser](../oamd/README.md)
