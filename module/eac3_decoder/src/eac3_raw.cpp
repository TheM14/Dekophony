#include "decoder_internal.h"
#include "eac3_syncframe.h"

#include <limits>

namespace dekophony::eac3 {
using namespace detail;

namespace {

bool needs_next(const Slice& slice) {
    for (const auto& s : slice.streams) {
        for (const auto& t : s.tracks) {
            if (t.blocks.back().rotation) { return true; }
        }
    }
    return false;
}

}  // namespace

struct RawDecoder::Impl {
    RawOptions options;
    Status status;
    std::vector<std::uint8_t> buffer;
    std::size_t offset = 0, consumed = 0;
    bool finished = false, searching = false;
    int parent = -1, dependent = 0, previous_rate = 0;
    bool converted = false;
    std::int64_t anchor = 0, clock = 0;
    Slice assembling;
    std::optional<Slice> pending;
    Dithers dithers;
    Histories histories;

    explicit Impl(RawOptions config) : options(config) {
        if (config.program > 7 || config.target_level > 0 || config.target_level < -31 ||
            !(config.drc_scale >= 0 && config.drc_scale <= 1)) {
            status = Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "decode", "invalid raw decoder options");
        }
    }

    Result fail(dekophony_error code, const char* reason) {
        status = Status::fail(code, "decode", "byte " + std::to_string(offset + consumed) + ": " + reason);
        return Result::Error;
    }

    Result incomplete() {
        return finished ? fail(DEKOPHONY_ERR_BITSTREAM_TRUNCATED, "incomplete syncframe") : Result::NeedInput;
    }

    Result emit(Slice& slice, const Slice* after, RawPcm& pcm) {
        const auto limit = std::numeric_limits<std::int64_t>::max() - 8192;
        if (clock > limit || anchor > limit - clock) {
            return fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "sample time overflow");
        }
        if (slice.rate != previous_rate || !slice.warning.empty()) { histories.clear(); }
        previous_rate = slice.rate;
        render(slice, after, options, histories, clock, pcm);
        pcm.pts_samples = anchor + clock;
        clock += pcm.samples;
        return Result::Frame;
    }

    // At a known frame boundary a failed CRC with a plausible length is
    // a timed erasure. After sync loss, only a complete, verified program
    // start can establish a new boundary.
    bool verified_start(Bytes bytes) const {
        Frame f;
        return parse_syncframe_header(bytes.data(), bytes.size(), 0, &f) && f.strmtyp != 1 &&
               f.strmtyp != 3 && !f.substreamid && (f.bsid <= 8 || (f.bsid >= 11 && f.bsid <= 16)) &&
               timing(f, options.standard).rate && f.size <= bytes.size() &&
               valid_crc(bytes.first(f.size), !f.codec);
    }

    bool seek_after_truncation(Bytes bytes) {
        for (std::size_t i = 1; i + 6 <= bytes.size(); ++i) {
            if (bytes[i] == 0x0b && verified_start(bytes.subspan(i))) {
                consumed += i;
                searching = true;
                return true;
            }
        }
        return false;
    }

    bool append(Frame& f) {
        const auto [rate, count] = timing(f, options.standard);
        if (!rate) {
            fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "reserved sampling rate");
            return false;
        }
        if (f.strmtyp == 1) {
            if (parent < 0 || converted || f.substreamid != dependent++) {
                fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "unexpected dependent substream");
                return false;
            }
        } else {
            if (f.substreamid != ++parent) {
                fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "independent substream out of order");
                return false;
            }
            converted = f.strmtyp == 2;
            dependent = 0;
            if (!parent) {
                assembling.rate = rate;
                assembling.count = count;
                if (!assembling.warning.empty() || (pending ? pending->rate : previous_rate) != rate) {
                    dithers.clear();
                }
            }
        }
        if (assembling.rate != rate || assembling.count != count) {
            fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "inconsistent substream timing");
            return false;
        }
        if (parent == int(options.program) && (!options.core_only || f.strmtyp != 1)) {
            f.offset = offset + consumed;
            assembling.streams.push_back(parse(f, count, options, dithers, synthesis));
        }
        consumed += f.size;
        return true;
    }

    Result next(RawPcm& pcm) {
        if (!status.ok()) { return Result::Error; }
        for (;;) {
            const auto bytes = Bytes(buffer).subspan(consumed);
            const bool end = bytes.empty() && finished;
            if (pending && (!needs_next(*pending) || (end && parent < 0))) {
                auto result = emit(*pending, nullptr, pcm);
                pending.reset();
                return result;
            }
            if (!end) {
                if (bytes.size() < 6 || (!finished && bytes.size() < 12)) { return incomplete(); }
                Frame f;
                if (!parse_syncframe_header(bytes.data(), bytes.size(), 0, &f) || f.strmtyp == 3) {
                    searching = true;
                    if (parent < 0) {
                        ++consumed;
                        continue;
                    }
                    // Seal the complete group before attempting to resync.
                } else if (parent < 0 || f.strmtyp == 1 || f.substreamid != 0) {
                    if (f.size > bytes.size()) {
                        if (finished && seek_after_truncation(bytes)) {
                            if (parent < 0) { continue; }
                        } else {
                            return incomplete();
                        }
                    } else {
                        if (searching) {
                            if (!verified_start(bytes)) {
                                ++consumed;
                                continue;
                            }
                            assembling.warning =
                                "resynchronized at byte " + std::to_string(offset + consumed);
                            searching = false;
                        }
                        if (!append(f)) { return Result::Error; }
                        continue;
                    }
                }
            } else {
                if (searching) { return fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "lost sync"); }
                if (parent < 0) { return Result::End; }
            }

            if (assembling.streams.empty()) {
                return fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "selected program missing");
            }
            parent = -1;
            if (pending) {
                const bool contiguous = assembling.rate == pending->rate && assembling.warning.empty();
                auto result = emit(*pending, contiguous ? &assembling : nullptr, pcm);
                pending = std::exchange(assembling, Slice{});
                return result;
            }
            pending = std::exchange(assembling, Slice{});
        }
    }
};

RawDecoder::RawDecoder(RawOptions options) : impl_(std::make_unique<Impl>(options)) {}
RawDecoder::~RawDecoder() = default;

void RawDecoder::push(std::span<const std::uint8_t> bytes) {
    auto& d = *impl_;
    if (d.finished || !d.status.ok()) { return; }
    if (d.consumed) {
        d.buffer.erase(d.buffer.begin(), d.buffer.begin() + d.consumed);
        d.offset += std::exchange(d.consumed, 0);
    }
    d.buffer.insert(d.buffer.end(), bytes.begin(), bytes.end());
}

void RawDecoder::finish() {
    impl_->finished = true;
}
RawDecoder::Result RawDecoder::next(RawPcm& pcm) {
    return impl_->next(pcm);
}
const Status& RawDecoder::status() const {
    return impl_->status;
}
void RawDecoder::reset(std::int64_t pts) {
    impl_ = std::make_unique<Impl>(impl_->options);
    impl_->anchor = pts;
}

}  // namespace dekophony::eac3
