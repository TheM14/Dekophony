#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "dekophony/status.h"

namespace dekophony::eac3 {

// Native discrete output order. Dual mono carries two different programs.
enum class Speaker {
    L,
    R,
    C,
    LFE,
    Lrs,
    Rrs,
    Ls,
    Rs,
    Cs,
    Lc,
    Rc,
    Ts,
    Lsd,
    Rsd,
    Lw,
    Rw,
    Vhl,
    Vhr,
    Vhc,
    Lts,
    Rts,
    LFE2,
    Ch1,
    Ch2
};

enum class Standard { Etsi2017, Atsc2018 };

struct RawOptions {
    Standard standard = Standard::Etsi2017;
    unsigned program = 0;
    bool core_only = false;
    int target_level = -31;  // 0 bypasses dialogue normalization
    double drc_scale = 0;
    bool heavy_compression = false;  // prefer compr, fall back to dynrng
    bool clip = false;               // retain floating-point headroom by default
};

// All bit positions are relative to the syncword at byte_offset.
struct BitRange {
    int bit = 0, length = 0;
};
struct BlockInfo {
    int start = 0, rematrix = 0, exponents = 0, end = 0;
    BitRange skip;
    // Coding order, followed by LFE (index 5) and coupling (index 6).
    std::array<BitRange, 7> mantissas{};
    std::array<int, 2> dynrng{};
    std::array<double, 2> gain{};
};

struct SyncInfo {
    std::uint64_t byte_offset = 0;
    int bytes = 0, stream_type = 0, id = 0, bsi_end = 0;
    bool crc_ok = false;
    BitRange addbsi, aux;
    std::array<int, 2> dialnorm{}, compr{-1, -1};
    std::vector<BlockInfo> blocks;
    std::string error;
};

struct RawPcm {
    std::int64_t pts_samples = 0;
    int sample_rate = 0, samples = 0;
    std::vector<Speaker> speakers;
    std::vector<double> interleaved;
    std::vector<SyncInfo> streams;  // selected independent and its dependents
    bool concealed = false;
    std::string warning;
};

class RawDecoder {
public:
    enum class Result { Frame, NeedInput, End, Error };

    explicit RawDecoder(RawOptions options = {});
    ~RawDecoder();
    RawDecoder(const RawDecoder&) = delete;
    RawDecoder& operator=(const RawDecoder&) = delete;

    void push(std::span<const std::uint8_t> bytes);
    void finish();
    Result next(RawPcm& pcm);
    const Status& status() const;
    // Discontinuity. Discard pending input and all histories, retain options.
    void reset(std::int64_t pts_samples = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dekophony::eac3
