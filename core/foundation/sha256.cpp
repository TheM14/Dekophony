#include "foundation/sha256.h"

#include <cstring>

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
#define DEKOPHONY_SHA_X86
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#elif (defined(__aarch64__) || defined(_M_ARM64)) && !defined(__AARCH64EB__)
#define DEKOPHONY_SHA_ARM64
#if defined(_MSC_VER) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#if defined(__linux__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#endif

namespace dekophony::crypto {

namespace {

alignas(16) constexpr std::uint32_t kK[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

inline std::uint32_t rotr(std::uint32_t value, unsigned count) {
    return (value >> count) | (value << (32u - count));
}

void scalar_block(std::uint32_t state[8], const std::uint8_t block[64]) {
    std::uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i) {
        w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
               (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
               static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (unsigned i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = state[0];
    std::uint32_t b = state[1];
    std::uint32_t c = state[2];
    std::uint32_t d = state[3];
    std::uint32_t e = state[4];
    std::uint32_t f = state[5];
    std::uint32_t g = state[6];
    std::uint32_t h = state[7];
    for (unsigned i = 0; i < 64; ++i) {
        const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const std::uint32_t ch = (e & f) ^ (~e & g);
        const std::uint32_t temp1 = h + s1 + ch + kK[i] + w[i];
        const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void scalar_blocks(std::uint32_t state[8], const std::uint8_t* data, std::size_t count) {
    for (; count; --count, data += 64) {
        scalar_block(state, data);
    }
}

#if defined(DEKOPHONY_SHA_X86)

bool has_x86_sha() {
    // SHA256RNDS2 uses XMM registers. The byte swaps and word alignment need SSSE3.
#if defined(_MSC_VER)
    int regs[4];
    __cpuid(regs, 0);
    if (regs[0] < 7) { return false; }
    __cpuid(regs, 1);
    if (!(regs[2] & (1 << 9))) { return false; }
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1 << 29)) != 0;
#else
    unsigned a, b, c, d;
    return __get_cpuid(1, &a, &b, &c, &d) && (c & (1u << 9)) &&
           __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & (1u << 29));
#endif
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("sha,ssse3")))
#else
__declspec(noinline)
#endif
void x86_blocks(std::uint32_t state[8], const std::uint8_t* data, std::size_t count) {
    // SHA256RNDS2 names lanes from high to low. Pairwise swaps followed by
    // 64-bit interleaves put [F,E,B,A] and [H,G,D,C] in memory order.
    constexpr int swap_pairs = _MM_SHUFFLE(2, 3, 0, 1);
    const auto badc = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state)), swap_pairs);
    const auto fehg = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state + 4)), swap_pairs);
    auto abef = _mm_unpacklo_epi64(fehg, badc);
    auto cdgh = _mm_unpackhi_epi64(fehg, badc);
    const auto reverse_word = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (; count; --count, data += 64) {
        const auto saved_abef = abef;
        const auto saved_cdgh = cdgh;
        const auto* input = reinterpret_cast<const __m128i*>(data);
        auto w0 = _mm_shuffle_epi8(_mm_loadu_si128(input), reverse_word);
        auto w1 = _mm_shuffle_epi8(_mm_loadu_si128(input + 1), reverse_word);
        auto w2 = _mm_shuffle_epi8(_mm_loadu_si128(input + 2), reverse_word);
        auto w3 = _mm_shuffle_epi8(_mm_loadu_si128(input + 3), reverse_word);
        for (unsigned t = 0; t < 64; t += 4) {
            const auto k = _mm_load_si128(reinterpret_cast<const __m128i*>(kK + t));
            const auto wk = _mm_add_epi32(w0, k);
            cdgh = _mm_sha256rnds2_epu32(cdgh, abef, wk);
            auto next = w0;
            if (t < 48) {
                // Reuse the consumed four words for W[t+16..t+19]. MSG1
                // and MSG2 leave the W[t+9..t+12] term to the caller.
                const auto middle = _mm_alignr_epi8(w3, w2, 4);
                const auto first = _mm_sha256msg1_epu32(w0, w1);
                next = _mm_sha256msg2_epu32(_mm_add_epi32(first, middle), w3);
            }
            abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_srli_si128(wk, 8));
            w0 = w1;
            w1 = w2;
            w2 = w3;
            w3 = next;
        }
        abef = _mm_add_epi32(abef, saved_abef);
        cdgh = _mm_add_epi32(cdgh, saved_cdgh);
    }
    const auto abcd = _mm_shuffle_epi32(_mm_unpackhi_epi64(abef, cdgh), swap_pairs);
    const auto efgh = _mm_shuffle_epi32(_mm_unpacklo_epi64(abef, cdgh), swap_pairs);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state), abcd);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state + 4), efgh);
}

#elif defined(DEKOPHONY_SHA_ARM64)

bool has_arm_sha2() {
#if defined(__linux__) && defined(HWCAP_SHA2)
    return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
#elif defined(__APPLE__)
    int available = 0;
    std::size_t size = sizeof(available);
    return sysctlbyname("hw.optional.arm.FEAT_SHA256", &available, &size, nullptr, 0) == 0 && available;
#elif defined(_WIN32)
    return IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE) != 0;
#else
    return false;
#endif
}

#if defined(__clang__)
__attribute__((target("sha2")))
#elif defined(__GNUC__)
__attribute__((target("+crypto")))
#else
__declspec(noinline)
#endif
void arm64_blocks(std::uint32_t state[8], const std::uint8_t* data, std::size_t count) {
    auto abcd = vld1q_u32(state);
    auto efgh = vld1q_u32(state + 4);
    for (; count; --count, data += 64) {
        const auto saved_abcd = abcd;
        const auto saved_efgh = efgh;
        auto w0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data)));
        auto w1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16)));
        auto w2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 32)));
        auto w3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 48)));
        for (unsigned t = 0; t < 64; t += 4) {
            const auto wk = vaddq_u32(w0, vld1q_u32(kK + t));
            // Both halves need the same input state for these four rounds.
            const auto previous_abcd = abcd;
            abcd = vsha256hq_u32(abcd, efgh, wk);
            efgh = vsha256h2q_u32(efgh, previous_abcd, wk);
            const auto next = t < 48 ? vsha256su1q_u32(vsha256su0q_u32(w0, w1), w2, w3) : w0;
            w0 = w1;
            w1 = w2;
            w2 = w3;
            w3 = next;
        }
        abcd = vaddq_u32(abcd, saved_abcd);
        efgh = vaddq_u32(efgh, saved_efgh);
    }
    vst1q_u32(state, abcd);
    vst1q_u32(state + 4, efgh);
}

#endif

struct Backend {
    void (*blocks)(std::uint32_t*, const std::uint8_t*, std::size_t);
    const char* name;
};

const Backend& backend() {
    static const Backend selected = []() -> Backend {
#if defined(DEKOPHONY_SHA_X86)
        if (has_x86_sha()) { return {x86_blocks, "x86-sha"}; }
#elif defined(DEKOPHONY_SHA_ARM64)
        if (has_arm_sha2()) { return {arm64_blocks, "arm64-sha2"}; }
#endif
        return {scalar_blocks, "scalar"};
    }();
    return selected;
}

}  // namespace

const char* Sha256::backend_name() { return backend().name; }

void Sha256::reset() {
    state_[0] = 0x6a09e667u;
    state_[1] = 0xbb67ae85u;
    state_[2] = 0x3c6ef372u;
    state_[3] = 0xa54ff53au;
    state_[4] = 0x510e527fu;
    state_[5] = 0x9b05688cu;
    state_[6] = 0x1f83d9abu;
    state_[7] = 0x5be0cd19u;
    bit_count_ = 0;
    buffer_used_ = 0;
    std::memset(buffer_, 0, sizeof(buffer_));
}

void Sha256::update(const void* data, std::size_t size) {
    if (!size) { return; }
    const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
    bit_count_ += static_cast<std::uint64_t>(size) * 8u;
    if (buffer_used_) {
        const std::size_t space = 64u - buffer_used_;
        const std::size_t take = size < space ? size : space;
        std::memcpy(buffer_ + buffer_used_, bytes, take);
        buffer_used_ += take;
        if (buffer_used_ < 64u) { return; }
        backend().blocks(state_, buffer_, 1);
        bytes += take;
        size -= take;
    }
    if (size >= 64u) {
        backend().blocks(state_, bytes, size / 64u);
        bytes += size - size % 64u;
    }
    buffer_used_ = size % 64u;
    if (buffer_used_) { std::memcpy(buffer_, bytes, buffer_used_); }
}

void Sha256::finish(std::uint8_t out[32]) {
    const std::uint64_t total_bits = bit_count_;
    static constexpr std::uint8_t padding[64] = {0x80u};
    update(padding, (buffer_used_ < 56u ? 56u : 120u) - buffer_used_);
    for (unsigned i = 0; i < 8; ++i) {
        buffer_[56 + i] = static_cast<std::uint8_t>(total_bits >> (56u - i * 8u));
    }
    backend().blocks(state_, buffer_, 1);
    buffer_used_ = 0;
    for (unsigned i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<std::uint8_t>((state_[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = static_cast<std::uint8_t>((state_[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = static_cast<std::uint8_t>((state_[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = static_cast<std::uint8_t>(state_[i] & 0xFFu);
    }
}

std::string Sha256::finish_hex() {
    std::uint8_t digest[32];
    finish(digest);
    static const char* kHex = "0123456789abcdef";
    std::string text;
    text.resize(64);
    for (unsigned i = 0; i < 32; ++i) {
        text[i * 2] = kHex[(digest[i] >> 4) & 0x0Fu];
        text[i * 2 + 1] = kHex[digest[i] & 0x0Fu];
    }
    return text;
}

std::string sha256_hex(const void* data, std::size_t size) {
    Sha256 hash;
    hash.update(data, size);
    return hash.finish_hex();
}

bool sha256_hex_matches(const void* data, std::size_t size, const std::string& expected_hex) {
    if (expected_hex.size() != 64) {
        return false;
    }
    std::string actual = sha256_hex(data, size);
    for (std::size_t i = 0; i < 64; ++i) {
        char expected = expected_hex[i];
        if (expected >= 'A' && expected <= 'F') {
            expected = static_cast<char>(expected - 'A' + 'a');
        }
        if (actual[i] != expected) {
            return false;
        }
    }
    return true;
}

}  // namespace dekophony::crypto
