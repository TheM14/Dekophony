#include "decoder_internal.h"

#include <set>

namespace dekophony::eac3::detail {
namespace {

double gain_word(int word, int fraction, double scale) {
    const int signed_word = signed_value(word, 8);
    const double magnitude = std::abs(signed_word) * scale;
    int rounded = int(magnitude);
    const double residual = magnitude - rounded;
    if (residual > .5 || (residual == .5 && (rounded & 1))) { ++rounded; }
    const int u = signed_word < 0 ? -rounded : rounded;
    const int unit = 1 << fraction;
    return std::ldexp(1. + (u & (unit - 1)) / double(unit), u >> fraction);
}

double block_gain(const RawOptions& options, const SyncInfo& core, const SyncInfo& control, int b, int p) {
    const int d = core.dialnorm[p] ? core.dialnorm[p] : 31;
    const double dialogue = options.target_level ? std::pow(10., (options.target_level + d) / 20.) : 1;
    if (options.heavy_compression && control.compr[p] >= 0) {
        return dialogue * gain_word(control.compr[p], 4, 1);
    }
    return dialogue * gain_word(control.blocks[b].dynrng[p], 5, options.drc_scale);
}

const Window* lookahead(const Slice* next, Key key) {
    if (next) {
        for (const auto& s : next->streams) {
            if (s.slot() != key.first) { continue; }
            for (const auto& t : s.tracks) {
                const auto& r = t.blocks.front().rotation;
                if (t.speaker == key.second && r) { return &r->signal; }
            }
        }
    }
    return nullptr;
}

double fade(int i, int length) {
    const double v = std::sin(pi * (i + 1) / (2 * (length + 1)));
    return v * v;
}

}  // namespace

void History::schedule(int location, int length, std::int64_t origin, std::string& warning) {
    const auto time = origin + 4 * location;
    const int pre = 256 + 4 * location % 256;
    const auto start = time - (pre + length + 256);
    const int lag = 256 + pre - length;
    if (start < origin || start - lag < first_sample || (!events.empty() && events.back().end > start)) {
        warning = "skipped late, overlapping or unprimed transient";
        return;
    }
    events.push_back({start, time, lag});
}

double History::repair(std::int64_t time, double sample) {
    raw[time % raw.size()] = sample;  // unmodified reference, even during a fade
    while (!events.empty() && time >= events.front().end) { events.pop_front(); }
    if (events.empty() || time < events.front().start) { return sample; }
    const auto [start, end, lag] = events.front();
    const int i = int(time - start);
    const double a = i < 256 ? fade(i, 256) : time < end - 128 ? 1. : 1 - fade(int(time - end + 128), 128);
    return (1 - a) * sample + a * raw[(time - lag) % raw.size()];
}

void render(Slice& slice, const Slice* next, const RawOptions& options, Histories& histories,
            std::int64_t clock, RawPcm& pcm) {
    pcm = {};
    pcm.sample_rate = slice.rate;
    pcm.samples = 256 * slice.count;
    pcm.warning = slice.warning;
    std::map<Speaker, int> routes;
    std::set<Speaker> dependent;
    bool fallback = options.core_only;
    for (auto& s : slice.streams) {
        if (!s.info.error.empty()) {
            pcm.concealed = true;
            if (!s.mapped) { fallback = true; }
        }
        for (const auto& t : s.tracks) {
            if (s.slot() && !dependent.insert(t.speaker).second) {
                fallback = true;
                pcm.warning = "conflicting dependent positions";
            }
            routes[t.speaker] = s.slot();
        }
    }
    if (routes.size() > 16) {
        fallback = true;
        pcm.warning = "program exceeds 16 channels";
    }
    if (fallback) {
        routes.clear();
        for (const auto& t : slice.streams.front().tracks) { routes[t.speaker] = 0; }
    }
    for (const auto& route : routes) { pcm.speakers.push_back(route.first); }
    pcm.interleaved.resize(pcm.samples * routes.size());
    const auto& core = slice.streams.front();
    const auto& last = slice.streams.back();
    const auto& control = fallback || !last.info.error.empty() ? core : last;
    std::set<Key> active;

    for (auto& s : slice.streams) {
        for (int b = 0; b < slice.count; ++b) {
            auto& gain = s.info.blocks[b].gain;
            for (int p = 0; p <= int(s.dual); ++p) {
                gain[p] = core.info.error.empty() && control.info.error.empty()
                              ? block_gain(options, core.info, control.info, b, p)
                              : 1;
            }
        }
        // Even replaced channels retain their own window history.
        for (auto& t : s.tracks) {
            const Key key{s.slot(), t.speaker};
            active.insert(key);
            auto& state = histories.try_emplace(key, seed(options.program, key), clock).first->second;
            const auto route = routes.find(t.speaker);
            const bool selected = route != routes.end() && route->second == s.slot();
            const auto col = std::distance(routes.begin(), route);
            const int p = s.dual && &t == &s.tracks[1] ? 1 : 0;
            if (!s.info.error.empty()) { state.events.clear(); }
            if (t.location >= 0) { state.schedule(t.location, t.length, clock, pcm.warning); }
            for (int b = 0; b < slice.count; ++b) {
                auto& plane = t.blocks[b];
                if (plane.rotation) {
                    const Window* after = nullptr;
                    if (b + 1 == slice.count) {
                        after = lookahead(next, key);
                    } else if (auto& r = t.blocks[b + 1].rotation) {
                        after = &r->signal;
                    }
                    rotate(plane.x, *plane.rotation, state.previous, after, state.noise);
                    state.previous = plane.rotation->signal;
                } else {
                    state.previous.fill(0);
                }
                if (plane.expansion) { extend(plane.x, *plane.expansion, state.noise.spx); }
                const double gain = s.info.blocks[b].gain[p];
                const auto signal = synthesis(plane.x, plane.switched);
                for (int n = 0; n < 256; ++n) {
                    const int sample = b * 256 + n;
                    double y = 2 * (state.tail[n] + gain * signal[n]);
                    state.tail[n] = gain * signal[n + 256];
                    if (options.clip) { y = std::clamp(y, -1., 1.); }
                    y = state.repair(clock + sample, y);
                    if (selected) { pcm.interleaved[sample * routes.size() + col] = y; }
                }
            }
        }
    }
    std::erase_if(histories, [&](const auto& item) { return !active.contains(item.first); });
    for (auto& stream : slice.streams) { pcm.streams.push_back(std::move(stream.info)); }
}

}  // namespace dekophony::eac3::detail
