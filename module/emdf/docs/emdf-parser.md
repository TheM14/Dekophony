# EMDF 容器解析接口

[模块与构建](../README.md) · [公共头文件](../include/emdf_parser.h) · [独立测试](../tests/test_emdf_parser.cpp)

`dekophony::emdf` 从一段内存中提取载荷。输入是原始字节指针 `data` 和有效字节数 `size`，容器可从任意一位开始。解析器不保留输入的所有权。

## 从同步字到载荷

1. `marker_offsets(data, size, &offsets)` 搜索同步字 `0x5838`，按起始位从小到大返回候选。已知容器位置时可以跳过搜索。
2. 对每个候选调用 `parse_at(data, size, start_bit, &container)`。只有返回的 `Status::ok()` 为真时才可使用该目录。载荷中偶然出现的同步字也会命中搜索。
3. `container.find(id)` 返回目录中对应条目的指针，没有该 ID 时返回空指针。指针仅在该目录存活且未被改写期间有效。
4. `extract_payload_bytes(data, size, *entry, &bytes)` 将载荷按最高位在前的顺序重新对齐成字节。请传回与第 2 步相同的缓冲区。调用成功后，`bytes` 可独立保存。需要整个容器时可将已验证的目录交给 `extract_container_bytes`。

## 偏移和长度

| 字段 | 单位及含义 |
| --- | --- |
| `Container::start_bit` | 原始缓冲区内的起始位，首字节最高位为 0 |
| `Container::raw_size` | 包含同步字与长度字段的总字节数 |
| `Container::payload_count` | 有效目录项数 |
| `Payload::bit_offset`、`size` | 原始缓冲区中的载荷起始位和载荷字节数 |
| `Payload::sample_offset` | 外层时间偏移，单位为采样，缺省为 0 |
| `Payload::has_group_id`、`group_id` | 只有声明了组号时才可用它判断载荷之间的关联 |

`bit_offset` 用于从字节中取出载荷，`sample_offset` 用于在波形上定位事件。提取[ID11 场景](../../oamd/docs/oamd-parser.md)时请保留原目录项的 `sample_offset`，提取出的载荷字节本身不含这个外层字段。

例如起始位为 3、载荷位偏移为 59 时，载荷从原始缓冲区第 7 号字节内的第 3 位开始。直接从第 7 号字节复制会多读前 3 位。独立测试逐一检查了 8 种起始对齐。

当前限定版本和密钥编号均为 0。单个容器最多容纳 [16 个载荷](../../../include/dekophony_core.h)。重复 ID、越界长度或缺少终止符会使解析失败。错误码、阶段和消息由 [`Status`](../../../include/dekophony/status.h) 提供。ID11 与 ID14 的配对和多个容器候选的选择属于 [JOC Rebuilder](../../joc_rebuilder/README.md)。
