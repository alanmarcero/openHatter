#include "HatSynth.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <ranges>
#include <numeric>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <cstring>
#include <emmintrin.h>
#define OPENHATTER_SSE2 1
#endif

namespace openhatter::core {

namespace {

[[nodiscard]] constexpr float pi() noexcept {
    return std::numbers::pi_v<float>;
}

// Fast exp(-x) for non-negative envelope and one-pole arguments (< 3.5e-5 relative error).
[[nodiscard]] inline float fastExpNeg(float x) noexcept {
    if (x <= 0.0f) return 1.0f;
    if (x >= 87.0f) return 0.0f;
    const float t = x * 1.44269504f;
    const int k = static_cast<int>(t);
    const float f = t - static_cast<float>(k);
    const float p = 1.0f + f * (-0.6931417f + f * (0.2401536f + f * (-0.0558263f + f * 0.0089893f)));
    const uint32_t scaleBits = static_cast<uint32_t>(127 - k) << 23;
    return std::bit_cast<float>(scaleBits) * p;
}

// 5th-order minimax sin(2 * pi * phase) for phase in [0, 1).
[[nodiscard]] inline float fastSin2Pi(float phase01) noexcept {
    float p = phase01 - std::floor(phase01);
    float sign = 1.0f;
    if (p >= 0.5f) {
        p -= 0.5f;
        sign = -1.0f;
    }
    if (p > 0.25f)
        p = 0.5f - p;
    const float x = p * (2.0f * pi());
    const float x2 = x * x;
    return sign * x * (1.0f + x2 * (-0.1666665f + x2 * 0.0083322f));
}

#if defined(OPENHATTER_SSE2)
[[nodiscard]] inline __m128 load2f(const std::array<float, 2>& pair) noexcept {
    double packed = 0.0;
    std::memcpy(&packed, pair.data(), sizeof(double));
    return _mm_castpd_ps(_mm_set_sd(packed));
}

inline void store2f(std::array<float, 2>& pair, __m128 v) noexcept {
    const double packed = _mm_cvtsd_f64(_mm_castps_pd(v));
    std::memcpy(pair.data(), &packed, sizeof(double));
}

[[nodiscard]] inline __m128 stepSvfHp2(
    __m128 inV, std::array<float, 2>& ic1Pair, std::array<float, 2>& ic2Pair, const SvfCoeffs& c) noexcept {
    __m128 ic1 = load2f(ic1Pair);
    __m128 ic2 = load2f(ic2Pair);
    const __m128 a1 = _mm_set1_ps(c.a1);
    const __m128 a2 = _mm_set1_ps(c.a2);
    const __m128 a3 = _mm_set1_ps(c.a3);
    const __m128 damp = _mm_set1_ps(c.damping);
    const __m128 two = _mm_set1_ps(2.0f);
    const __m128 v3 = _mm_sub_ps(inV, ic2);
    const __m128 v1 = _mm_add_ps(_mm_mul_ps(a1, ic1), _mm_mul_ps(a2, v3));
    const __m128 v2 = _mm_add_ps(ic2, _mm_add_ps(_mm_mul_ps(a2, ic1), _mm_mul_ps(a3, v3)));
    store2f(ic1Pair, _mm_sub_ps(_mm_mul_ps(two, v1), ic1));
    store2f(ic2Pair, _mm_sub_ps(_mm_mul_ps(two, v2), ic2));
    return _mm_sub_ps(_mm_sub_ps(inV, _mm_mul_ps(damp, v1)), v2);
}

[[nodiscard]] inline __m128 stepSvfLp2(
    __m128 inV, std::array<float, 2>& ic1Pair, std::array<float, 2>& ic2Pair, const SvfCoeffs& c) noexcept {
    __m128 ic1 = load2f(ic1Pair);
    __m128 ic2 = load2f(ic2Pair);
    const __m128 a1 = _mm_set1_ps(c.a1);
    const __m128 a2 = _mm_set1_ps(c.a2);
    const __m128 a3 = _mm_set1_ps(c.a3);
    const __m128 two = _mm_set1_ps(2.0f);
    const __m128 v3 = _mm_sub_ps(inV, ic2);
    const __m128 v1 = _mm_add_ps(_mm_mul_ps(a1, ic1), _mm_mul_ps(a2, v3));
    const __m128 v2 = _mm_add_ps(ic2, _mm_add_ps(_mm_mul_ps(a2, ic1), _mm_mul_ps(a3, v3)));
    store2f(ic1Pair, _mm_sub_ps(_mm_mul_ps(two, v1), ic1));
    store2f(ic2Pair, _mm_sub_ps(_mm_mul_ps(two, v2), ic2));
    return v2;
}

// 4-lane SSE2 sin(2 * pi * p) for p in [0, 1).
[[nodiscard]] inline __m128 fastSin2Pi4(__m128 p) noexcept {
    const __m128 half = _mm_set1_ps(0.5f);
    const __m128 quarter = _mm_set1_ps(0.25f);
    const __m128 signBit = _mm_set1_ps(-0.0f);
    const __m128 geHalf = _mm_cmpge_ps(p, half);
    p = _mm_sub_ps(p, _mm_and_ps(geHalf, half));
    const __m128 signMask = _mm_and_ps(geHalf, signBit);
    const __m128 gtQuarter = _mm_cmpgt_ps(p, quarter);
    p = _mm_or_ps(_mm_and_ps(gtQuarter, _mm_sub_ps(half, p)), _mm_andnot_ps(gtQuarter, p));
    const __m128 x = _mm_mul_ps(p, _mm_set1_ps(2.0f * pi()));
    const __m128 x2 = _mm_mul_ps(x, x);
    const __m128 poly = _mm_add_ps(
        _mm_set1_ps(1.0f),
        _mm_mul_ps(x2, _mm_add_ps(_mm_set1_ps(-0.1666665f), _mm_mul_ps(x2, _mm_set1_ps(0.0083322f)))));
    return _mm_xor_ps(_mm_mul_ps(x, poly), signMask);
}
#endif

[[nodiscard]] inline size_t nextPowerOfTwo(size_t value) noexcept {
    size_t p = 64;
    while (p < value)
        p <<= 1;
    return p;
}

// Generate decorrelated bipolar white noise via xorshift64* without short-cycle periodicity.
[[nodiscard]] inline float nextRandom64(uint64_t& state) noexcept {
    const uint64_t fallback = state == 0ULL ? 0x9E3779B97F4A7C15ULL : 0ULL;
    state ^= fallback;
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    const uint64_t word = state * 0x2545F4914F6CDD1DULL;
    return static_cast<float>(static_cast<double>(word >> 40) * (2.0 / 16777216.0) - 1.0);
}

struct SvfOutputs {
    float lowpass = 0.0f;
    float bandpass = 0.0f;
    float highpass = 0.0f;
    float resonator = 0.0f;
};

// Pre-warp cutoff with tan(pi * fc / fs) so high-frequency hat bands stay accurate near Nyquist.
[[nodiscard]] SvfCoeffs computeSvfCoeffs(float freqHz, float quality, double sampleRate) noexcept {
    const float safeRate = static_cast<float>(std::max(1000.0, sampleRate));
    const float nyquistLimit = safeRate * 0.485f;
    const float clampedFreq = std::clamp(freqHz, 12.0f, nyquistLimit);
    const float clampedQuality = std::clamp(quality, 0.25f, 240.0f);
    const float warp = std::tan(pi() * clampedFreq / safeRate);
    const float damping = 1.0f / clampedQuality;
    const float a1 = 1.0f / (1.0f + warp * (warp + damping));
    const float a2 = warp * a1;
    const float a3 = warp * a2;
    const float bandFade = std::clamp((0.475f - freqHz / safeRate) * 16.0f, 0.0f, 1.0f);
    const float unitImpulseScale = bandFade * (1.0f + warp * warp) / std::max(1.0e-5f, 2.0f * warp);
    return {
        .warp = warp,
        .damping = damping,
        .a1 = a1,
        .a2 = a2,
        .a3 = a3,
        .modalScale = unitImpulseScale
    };
}

[[nodiscard]] inline SvfOutputs stepSvf(float input, SvfState& state, const SvfCoeffs& coeffs) noexcept {
    const float v3 = input - state.ic2eq;
    const float v1 = coeffs.a1 * state.ic1eq + coeffs.a2 * v3;
    const float v2 = state.ic2eq + coeffs.a2 * state.ic1eq + coeffs.a3 * v3;
    state.ic1eq = 2.0f * v1 - state.ic1eq;
    state.ic2eq = 2.0f * v2 - state.ic2eq;
    const float highpass = input - coeffs.damping * v1 - v2;
    return {
        .lowpass = v2,
        .bandpass = coeffs.damping * v1,
        .highpass = highpass,
        .resonator = v1 * coeffs.modalScale
    };
}

[[nodiscard]] inline float advancePhase(float& phase, float hz, double sampleRate) noexcept {
    phase += hz / static_cast<float>(std::max(1000.0, sampleRate));
    phase -= std::floor(phase);
    return phase;
}

// Apply a 2-sample polynomial residual across step discontinuities to suppress oscillator aliasing.
[[nodiscard]] inline float polyBlep(float phasePos, float phaseStep) noexcept {
    if (phaseStep <= 1.0e-7f) return 0.0f;
    if (phasePos < phaseStep) {
        const float norm = phasePos / phaseStep;
        return norm + norm - norm * norm - 1.0f;
    }
    if (phasePos > 1.0f - phaseStep) {
        const float norm = (phasePos - 1.0f) / phaseStep;
        return norm * norm + norm + norm + 1.0f;
    }
    return 0.0f;
}

// Read fractional delay taps with 4-point cubic Lagrange interpolation on a power-of-two ring buffer.
[[nodiscard]] inline float readLagrange3Pow2(
    const float* buffer, size_t mask, size_t writeIdx, float delaySamples) noexcept {
    const float maxDelay = static_cast<float>(mask - 3);
    const float clamped = std::clamp(delaySamples, 2.0f, maxDelay);
    const size_t baseDelay = static_cast<size_t>(clamped);
    const float frac = clamped - static_cast<float>(baseDelay);

    const float ym1 = buffer[(writeIdx - (baseDelay - 1)) & mask];
    const float y0 = buffer[(writeIdx - baseDelay) & mask];
    const float y1 = buffer[(writeIdx - (baseDelay + 1)) & mask];
    const float y2 = buffer[(writeIdx - (baseDelay + 2)) & mask];

    const float c0 = y0;
    const float c1 = 0.5f * (y1 - ym1) - (y0 - 2.0f * y1 + y2 - (ym1 - 2.0f * y0 + y1)) * (1.0f / 6.0f);
    const float c2 = 0.5f * (ym1 - 2.0f * y0 + y1);
    const float c3 = (y2 - ym1 + 3.0f * (y0 - y1)) * (1.0f / 6.0f);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

[[nodiscard]] inline float dcBlock(float x, float& x1, float& y1) noexcept {
    const float y = x - x1 + 0.995f * y1;
    x1 = x;
    y1 = y;
    return y;
}

constexpr std::array<float, 14> kBronzeRatios{{
    1.00f, 1.46f, 1.97f, 2.58f, 3.29f, 4.12f, 5.08f,
    6.19f, 7.47f, 8.93f, 10.58f, 12.44f, 14.52f, 16.85f
}};

constexpr std::array<std::array<float, 6>, 2> kMetalDetuneRatios{{
    {{ 0.99783623f, 1.00150298f, 0.99751923f, 1.00127162f, 0.99823992f, 1.00234214f }},
    {{ 1.00216845f, 0.99849927f, 1.00248694f, 0.99873000f, 1.00176318f, 0.99766333f }}
}};

constexpr std::array<std::array<float, 14>, 2> kBronzeDetuneCents{{
    {{ -3.1f, +2.4f, -4.2f, +2.75f, -3.55f, +4.4f, -2.25f, +3.45f, -4.05f, +2.55f, -3.35f, +4.25f, -2.65f, +3.8f }},
    {{ +3.1f, -2.4f, +4.2f, -2.75f, +3.55f, -4.4f, +2.25f, -3.45f, +4.05f, -2.55f, +3.35f, -4.25f, +2.65f, -3.8f }}
}};

constexpr std::array<std::array<float, 4>, 2> kShellDetuneCents{{
    {{ -3.4f, +2.7f, -3.95f, +3.05f }},
    {{ +3.4f, -2.7f, +3.95f, -3.05f }}
}};

} // namespace

// ============================================================================
// GatedStereoReverb
// ============================================================================

void GatedStereoReverb::prepare(double sampleRate) {
    const double safeRate = std::max(1000.0, sampleRate);
    inputDiffusersL_[0].prepare(std::max<size_t>(4, static_cast<size_t>(safeRate * 0.0031)), 0.65f);
    inputDiffusersL_[1].prepare(std::max<size_t>(4, static_cast<size_t>(safeRate * 0.0079)), 0.60f);
    inputDiffusersR_[0].prepare(std::max<size_t>(4, static_cast<size_t>(safeRate * 0.0027)), 0.65f);
    inputDiffusersR_[1].prepare(std::max<size_t>(4, static_cast<size_t>(safeRate * 0.0083)), 0.60f);

    // Prime-ratio base lengths prevent coincident echoes across the 4 FDN loops.
    constexpr std::array<double, 4> kBaseSec = { 0.0193, 0.0241, 0.0307, 0.0379 };
    constexpr std::array<size_t, 4> kPrimeOffsets = { 1, 3, 7, 9 };
    constexpr std::array<float, 4> kLfoRatesHz{{ 0.41f, 0.53f, 0.67f, 0.79f }};
    const float invRate = 1.0f / static_cast<float>(safeRate);
    size_t totalFloats = 0;
    maxRingMask_ = 0;
    for (size_t lineIdx = 0; lineIdx < 4; ++lineIdx) {
        const size_t rawLen = std::max<size_t>(17, static_cast<size_t>(safeRate * kBaseSec[lineIdx]));
        const size_t oddLen = (rawLen | size_t{1}) + kPrimeOffsets[lineIdx] - 1;
        baseDelaySamples_[lineIdx] = static_cast<float>(oddLen);
        const size_t maxNeeded = static_cast<size_t>(static_cast<double>(oddLen) * 1.20 + safeRate * 0.001 + 16.0);
        const size_t lineCap = nextPowerOfTwo(std::max<size_t>(64, maxNeeded));
        lineOffsets_[lineIdx] = totalFloats;
        lineMasks_[lineIdx] = lineCap - 1;
        maxRingMask_ = std::max(maxRingMask_, static_cast<int>(lineCap - 1));
        totalFloats += lineCap;
        lfoSteps_[lineIdx] = kLfoRatesHz[lineIdx] * invRate;
    }
    delayStorage_.assign(totalFloats, 0.0f);
    bufferDirty_ = false;

    hpfAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 220.0 / safeRate));
    lfAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 185.0 / safeRate));
    releaseSamples_ = std::max(1.0f, 15.0f * 0.001f * static_cast<float>(safeRate));
    cachedSize_ = -1.0f;
    cachedDecayMs_ = -1.0f;
    cachedDamp_ = -1.0f;
    cachedRate_ = safeRate;

    reset();
}

void GatedStereoReverb::reset() noexcept {
    if (bufferDirty_) {
        std::ranges::for_each(inputDiffusersL_, [](AllpassDiffuser& diff) { diff.reset(); });
        std::ranges::for_each(inputDiffusersR_, [](AllpassDiffuser& diff) { diff.reset(); });
        std::ranges::fill(delayStorage_, 0.0f);
        bufferDirty_ = false;
    }
    writeIndices_.fill(0);
    hfStates_.fill(0.0f);
    lfStates_.fill(0.0f);
    lfoPhases_ = { 0.0f, 0.25f, 0.50f, 0.75f };
    hpfStateL_ = 0.0f;
    hpfStateR_ = 0.0f;
    sampleCounter_ = 0;
    gateEnvelope_ = 1.0f;
    silentTankCount_ = 0;
    tankSilent_ = true;
}

StereoFrame GatedStereoReverb::process(
    float inLeft,
    float inRight,
    float size,
    float decayMs,
    float damp,
    float gateMs,
    double sampleRate) noexcept {
    if (delayStorage_.empty()) return { inLeft, inRight };

    ++sampleCounter_;
    const float safeRate = static_cast<float>(std::max(1000.0, sampleRate));

    // Apply a smoothstep S-curve over the 15 ms choke window so gated tails close without clicks.
    if (gateMs > 0.0f) {
        const float gateSamples = gateMs * 0.001f * safeRate;
        const float samplesOver = static_cast<float>(sampleCounter_) - gateSamples;
        if (samplesOver > 0.0f) {
            if (samplesOver >= releaseSamples_) {
                gateEnvelope_ = 0.0f;
                return { 0.0f, 0.0f };
            }
            const float rawProgress = samplesOver / releaseSamples_;
            gateEnvelope_ = 1.0f - rawProgress * rawProgress * (3.0f - 2.0f * rawProgress);
        } else {
            gateEnvelope_ = 1.0f;
        }
    } else {
        gateEnvelope_ = 1.0f;
    }

    const bool hasInput = (std::abs(inLeft) + std::abs(inRight)) > 1.0e-9f;
    if (hasInput) {
        tankSilent_ = false;
        silentTankCount_ = 0;
        bufferDirty_ = true;
    } else if (tankSilent_) {
        return { 0.0f, 0.0f };
    }

    if (size != cachedSize_ || decayMs != cachedDecayMs_ || damp != cachedDamp_ || sampleRate != cachedRate_) {
        cachedSize_ = size;
        cachedDecayMs_ = decayMs;
        cachedDamp_ = damp;
        cachedRate_ = sampleRate;

        const float clampedSize = std::clamp(size, 0.1f, 1.0f);
        const float roomScale = 0.72f + 0.45f * clampedSize;
        modDepthSamples_ = (0.16f + 0.22f * clampedSize) * 0.001f * safeRate;
        const float clampedDamp = std::clamp(damp, 0.0f, 1.0f);
        const float hfCutHz = 2400.0f + 9600.0f * (1.0f - clampedDamp);
        hfAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * hfCutHz / safeRate));
        hfDrop_ = 0.14f + 0.72f * clampedDamp;
        const float invDecay = 1.0f / std::max(50.0f, decayMs);
        const float msScale = 1000.0f / safeRate;
        for (size_t lineIdx = 0; lineIdx < 4; ++lineIdx) {
            nominalSamples_[lineIdx] = baseDelaySamples_[lineIdx] * roomScale;
            const float loopMs = nominalSamples_[lineIdx] * msScale;
            loopGains_[lineIdx] = std::clamp(std::pow(0.001f, loopMs * invDecay), 0.12f, 0.96f);
        }
    }

    hpfStateL_ += hpfAlpha_ * (inLeft - hpfStateL_);
    hpfStateR_ += hpfAlpha_ * (inRight - hpfStateR_);
    const float hpL = inLeft - hpfStateL_;
    const float hpR = inRight - hpfStateR_;

    const float diffInL = inputDiffusersL_[1].process(inputDiffusersL_[0].process(hpL));
    const float diffInR = inputDiffusersR_[1].process(inputDiffusersR_[0].process(hpR));

    std::array<float, 4> rawTaps{};
    std::array<float, 4> absorbed{};
    const float hfKeep = 1.0f - hfDrop_;
#if defined(OPENHATTER_SSE2)
    {
        __m128 phaseV = _mm_add_ps(_mm_loadu_ps(lfoPhases_.data()), _mm_loadu_ps(lfoSteps_.data()));
        const __m128 oneV = _mm_set1_ps(1.0f);
        phaseV = _mm_sub_ps(phaseV, _mm_and_ps(_mm_cmpge_ps(phaseV, oneV), oneV));
        _mm_storeu_ps(lfoPhases_.data(), phaseV);

        const __m128 delayV = _mm_add_ps(
            _mm_loadu_ps(nominalSamples_.data()),
            _mm_mul_ps(_mm_set1_ps(modDepthSamples_), fastSin2Pi4(phaseV)));
        std::array<float, 4> readDelays{};
        _mm_storeu_ps(readDelays.data(), delayV);

        for (size_t lineIdx = 0; lineIdx < 4; ++lineIdx) {
            const float* line = delayStorage_.data() + lineOffsets_[lineIdx];
            const size_t mask = lineMasks_[lineIdx];
            const size_t wIdx = writeIndices_[lineIdx];
            const float maxDelay = static_cast<float>(mask - 3);
            const float clamped = std::clamp(readDelays[lineIdx], 2.0f, maxDelay);
            const size_t baseDelay = static_cast<size_t>(clamped);
            const float frac = clamped - static_cast<float>(baseDelay);
            const size_t idx2 = (wIdx - (baseDelay + 2)) & mask;
            float y2, y1, y0, ym1;
            if (idx2 <= mask - 3) {
                y2 = line[idx2];
                y1 = line[idx2 + 1];
                y0 = line[idx2 + 2];
                ym1 = line[idx2 + 3];
            } else {
                rawTaps[lineIdx] = readLagrange3Pow2(line, mask, wIdx, clamped);
                continue;
            }
            const float c0 = y0;
            const float c1 = 0.5f * (y1 - ym1) - (y0 - 2.0f * y1 + y2 - (ym1 - 2.0f * y0 + y1)) * (1.0f / 6.0f);
            const float c2 = 0.5f * (ym1 - 2.0f * y0 + y1);
            const float c3 = (y2 - ym1 + 3.0f * (y0 - y1)) * (1.0f / 6.0f);
            rawTaps[lineIdx] = ((c3 * frac + c2) * frac + c1) * frac + c0;
        }

        const __m128 tapV = _mm_loadu_ps(rawTaps.data());
        __m128 hfV = _mm_loadu_ps(hfStates_.data());
        __m128 lfV = _mm_loadu_ps(lfStates_.data());
        const __m128 gainV = _mm_loadu_ps(loopGains_.data());
        hfV = _mm_add_ps(hfV, _mm_mul_ps(_mm_set1_ps(hfAlpha_), _mm_sub_ps(tapV, hfV)));
        _mm_storeu_ps(hfStates_.data(), hfV);
        const __m128 hfShelvedV = _mm_add_ps(
            _mm_mul_ps(tapV, _mm_set1_ps(hfKeep)),
            _mm_mul_ps(hfV, _mm_set1_ps(hfDrop_)));
        lfV = _mm_add_ps(lfV, _mm_mul_ps(_mm_set1_ps(lfAlpha_), _mm_sub_ps(hfShelvedV, lfV)));
        _mm_storeu_ps(lfStates_.data(), lfV);
        const __m128 absV = _mm_mul_ps(
            _mm_sub_ps(hfShelvedV, _mm_mul_ps(lfV, _mm_set1_ps(0.20f))),
            gainV);
        _mm_storeu_ps(absorbed.data(), absV);
    }
#else
    for (size_t lineIdx = 0; lineIdx < 4; ++lineIdx) {
        float lfoPhase = lfoPhases_[lineIdx] + lfoSteps_[lineIdx];
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
        lfoPhases_[lineIdx] = lfoPhase;

        const float readDelay = nominalSamples_[lineIdx] + modDepthSamples_ * fastSin2Pi(lfoPhase);
        const float tap = readLagrange3Pow2(
            delayStorage_.data() + lineOffsets_[lineIdx], lineMasks_[lineIdx], writeIndices_[lineIdx], readDelay);
        rawTaps[lineIdx] = tap;
        hfStates_[lineIdx] += hfAlpha_ * (tap - hfStates_[lineIdx]);
        const float hfShelved = tap * hfKeep + hfStates_[lineIdx] * hfDrop_;
        lfStates_[lineIdx] += lfAlpha_ * (hfShelved - lfStates_[lineIdx]);
        absorbed[lineIdx] = (hfShelved - lfStates_[lineIdx] * 0.20f) * loopGains_[lineIdx];
    }
#endif

    if (!hasInput) {
        const float tapEnergy = std::abs(rawTaps[0]) + std::abs(rawTaps[1])
            + std::abs(rawTaps[2]) + std::abs(rawTaps[3]);
        if (tapEnergy < 1.0e-7f) {
            if (++silentTankCount_ > maxRingMask_)
                tankSilent_ = true;
        } else {
            silentTankCount_ = 0;
        }
    }

    const float mix0 = 0.5f * (absorbed[0] + absorbed[1] + absorbed[2] + absorbed[3]);
    const float mix1 = 0.5f * (absorbed[0] - absorbed[1] + absorbed[2] - absorbed[3]);
    const float mix2 = 0.5f * (absorbed[0] + absorbed[1] - absorbed[2] - absorbed[3]);
    const float mix3 = 0.5f * (absorbed[0] - absorbed[1] - absorbed[2] + absorbed[3]);

    const float in0 = diffInL * 0.70f;
    const float in1 = diffInR * 0.70f;
    delayStorage_[lineOffsets_[0] + writeIndices_[0]] = in0 + mix0;
    writeIndices_[0] = (writeIndices_[0] + 1) & lineMasks_[0];
    delayStorage_[lineOffsets_[1] + writeIndices_[1]] = in1 + mix1;
    writeIndices_[1] = (writeIndices_[1] + 1) & lineMasks_[1];
    delayStorage_[lineOffsets_[2] + writeIndices_[2]] = in0 + mix2;
    writeIndices_[2] = (writeIndices_[2] + 1) & lineMasks_[2];
    delayStorage_[lineOffsets_[3] + writeIndices_[3]] = in1 + mix3;
    writeIndices_[3] = (writeIndices_[3] + 1) & lineMasks_[3];

    const float outScale = 0.70f * gateEnvelope_;
    return { (rawTaps[0] + rawTaps[2]) * outScale, (rawTaps[1] + rawTaps[3]) * outScale };
}

// ============================================================================
// HatSynth
// ============================================================================

namespace {

[[nodiscard]] float airTailMs(const HatSynthSettings& settings) noexcept {
    const float scale = std::clamp(settings.decayScale, 0.25f, 2.0f);
    return settings.noiseAttackMs + settings.noiseHoldMs + settings.noiseDecayMs * scale;
}

[[nodiscard]] float bodyTailMs(const HatSynthSettings& settings) noexcept {
    if (settings.bodyLevel <= 0.001f) return 0.0f;
    const float scale = std::clamp(settings.decayScale, 0.25f, 2.0f);
    return settings.noiseAttackMs + settings.bodyDecayMs * scale;
}

[[nodiscard]] float dryTailDurationMs(const HatSynthSettings& settings) noexcept {
    return std::max(airTailMs(settings), bodyTailMs(settings));
}

[[nodiscard]] float activeReverbTailMs(const HatSynthSettings& settings, bool oneShotGateApplies) noexcept {
    if (settings.reverbMix <= 0.001f)
        return 0.0f;
    if (oneShotGateApplies && settings.reverbGateMs > 0.0f)
        return std::min(settings.reverbDecayMs, settings.reverbGateMs + 16.0f);
    return std::max(settings.reverbDecayMs, settings.reverbGateMs);
}

[[nodiscard]] float tailDecayEnvelope(float age, float attackMs, float holdMs, float decayMs,
                                      float scale, float curve, double sampleRate) noexcept {
    const float sr = static_cast<float>(sampleRate);
    const float attackSamples = std::max(0.0f, attackMs) * 0.001f * sr;
    if (age < attackSamples && attackSamples > 0.0f) {
        return 0.5f * (1.0f - std::cos(pi() * age / attackSamples));
    }
    const float holdSamples = std::max(0.0f, holdMs) * 0.001f * sr;
    if (age < attackSamples + holdSamples) {
        return 1.0f;
    }
    const float decaySamples = std::max(1.0f, decayMs * scale * 0.001f * sr);
    const float decayAge = age - attackSamples - holdSamples;
    const float progress = std::clamp(decayAge / decaySamples, 0.0f, 1.0f);
    const float linearEnv = 1.0f - progress;
    const float endFade = progress > 0.92f ? std::max(0.0f, (1.0f - progress) * 12.5f) : 1.0f;
    const float expEnv = fastExpNeg(decayAge / std::max(1.0f, decaySamples * 0.20f)) * endFade;
    const float clampedCurve = std::clamp(curve, -1.0f, 1.0f);
    if (clampedCurve < 0.0f) {
        return (1.0f + clampedCurve) * linearEnv - clampedCurve * expEnv;
    }
    const float sustainedEnv = std::sqrt(std::max(0.0f, linearEnv));
    return (1.0f - clampedCurve) * linearEnv + clampedCurve * sustainedEnv;
}

[[nodiscard]] float bandLimitGain(float hz, float sampleRate) noexcept {
    return std::clamp((0.45f - hz / sampleRate) * 18.0f, 0.0f, 1.0f);
}

// Sum of sines, falling as 1/k^rolloff, each faded out before Nyquist.
[[nodiscard]] float bandLimitedPartials(float phase, float hz, float sampleRate, int maxHarmonic,
                                       int step, float rolloff) noexcept {
    float sum = 0.0f;
    float weight = 0.0f;
    for (int k = 1; k <= maxHarmonic; k += step) {
        const float freq = hz * static_cast<float>(k);
        const float gain = bandLimitGain(freq, sampleRate);
        if (gain <= 0.0f) break;
        const float amp = gain / std::pow(static_cast<float>(k), rolloff);
        sum += amp * std::sin(2.0f * pi() * phase * static_cast<float>(k));
        weight += amp;
    }
    return weight > 1.0e-6f ? sum / weight : 0.0f;
}

} // namespace

void HatSynth::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    const double safeRate = std::max(1000.0, sampleRate);
    stickHpAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 2200.0 / safeRate));
    const double stickLpHz = std::min(10500.0, safeRate * 0.42);
    stickLpAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * stickLpHz / safeRate));
    const float srF = static_cast<float>(safeRate);
    const float tiltWarp = std::tan(pi() * std::min(4950.0f, srF * 0.45f) / srF);
    tiltCoeff_ = tiltWarp / (1.0f + tiltWarp);
    bodySubAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 340.0 / safeRate));
    bodyWarmAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 3400.0 / safeRate));
    ringEnv28Mul_ = std::exp(-1.0f / (srF * 0.028f));
    ringEnv20Mul_ = std::exp(-1.0f / (srF * 0.020f));
    splashFastMul_ = std::exp(-1.0f / (srF * 0.023f));
    bellAttackMul_ = std::exp(-1.0f / (srF * 0.0011f));
    rattleRiseMul_ = std::exp(-1.0f / (srF * 0.0046f));
    rattleClashMul_ = std::exp(-1.0f / (srF * 0.0016f));
    beadRiseMul_ = std::exp(-1.0f / (srF * 0.0115f));
    beadClickMul_ = std::exp(-1.0f / (srF * 0.00042f));
    attackEnvMul_ = std::exp(-1.0f / std::max(1.0f, srF * 0.0018f));
    // Keep the noise level per Hz and the pink corners in Hz at every rate. 48 kHz is unchanged.
    noiseScale_ = static_cast<float>(std::sqrt(safeRate / 48000.0));
    // The modes scale their input with the rate, so that a one-sample strike rings the same at all rates.
    // Noise into the modes must not get louder.
    modalNoiseScale_ = static_cast<float>(48000.0 / safeRate);
    constexpr std::array kPinkPoles{ 0.99765, 0.96300, 0.57000 };
    constexpr std::array kPinkGains{ 0.0990460, 0.2965164, 1.0526913 };
    for (size_t i = 0; i < kPinkPoles.size(); ++i) {
        const double pole = std::pow(kPinkPoles[i], 48000.0 / safeRate);
        pinkPoles_[i] = static_cast<float>(pole);
        pinkGains_[i] = static_cast<float>(kPinkGains[i] * (1.0 - pole) / (1.0 - kPinkPoles[i]));
    }
    reverb_.prepare(sampleRate);
    sizzleSplitCoeffs_ = computeSvfCoeffs(3000.0f, 0.5f, sampleRate);
    sizzlePostCoeffs_ = computeSvfCoeffs(4500.0f, 0.7071f, sampleRate);
    // The sizzle drive averages over one 48 kHz sample at every rate.
    sizzleSpan_ = static_cast<size_t>(std::clamp(std::lround(safeRate / 48000.0), 1L, 8L));

    // Coprime delays with orthogonal feedback signs decorrelate L and R shimmer without altering tone.
    constexpr std::array<std::array<double, 2>, 2> kDiffuserSec{{
        {{ 0.00061, 0.00137 }},
        {{ 0.00083, 0.00113 }}
    }};
    constexpr std::array<std::array<float, 2>, 2> kDiffuserGains{{
        {{ +0.30f, -0.26f }},
        {{ -0.30f, +0.26f }}
    }};
    const size_t combCap = nextPowerOfTwo(std::max<size_t>(64, static_cast<size_t>(safeRate * 0.028) + 8));
    combMask_ = combCap - 1;
    std::ranges::for_each(std::views::iota(size_t{0}, channels_.size()), [&](size_t chIdx) {
        std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t stageIdx) {
            const size_t delaySamples = std::max<size_t>(
                3, static_cast<size_t>(safeRate * kDiffuserSec[chIdx][stageIdx]));
            channels_[chIdx].diffusers[stageIdx].prepare(delaySamples, kDiffuserGains[chIdx][stageIdx]);
        });
        channels_[chIdx].combDelay.assign(combCap, 0.0f);
        channels_[chIdx].combDirty = false;
    });
    reset();
}

void HatSynth::reset() noexcept {
    isPlaying_ = false;
    totalSamplesPlayed_ = 0;
    totalDurationSamples_ = 0;
    dryDurationSamples_ = 0;
    chokeStartSample_ = -1;
    chokeFadeSamples_ = 0;
    midiPitchRatio_ = 1.0f;
    fullAdsrActive_ = false;
    activeMidiNote_ = -1;
    activeMidiChannel_ = 0;
    adsrReleaseStartSample_ = -1;
    adsrReleaseSamples_ = 0;
    adsrReleaseStartLevel_ = 0.0f;

    lastNoiseHPF_ = -1.0f;
    lastNoiseLPF_ = -1.0f;
    lastBodyTone_ = -1.0f;
    lastBodyDecayMs_ = -1.0f;
    lastDecayScale_ = -1.0f;
    lastTrackedPitch_ = -1.0f;
    lastKeyTracking_ = -1.0f;
    lastPitchBendSemis_ = -1000.0f;
    cachedTrackedPitch_ = 1.0f;
    lastVelCurve_ = -1.0f;
    cachedHitVelocity_ = 1.0f;
    lastHissDrive_ = -1.0f;
    cachedDriveGain_ = 1.0f;
    cachedDriveNorm_ = 1.0f;
    lastModelType_ = -1;
    lastModelColor_ = -10.0f;
    lastModelDensity_ = -10.0f;
    lastShadeNoiseDecayMs_ = -1.0f;
    lastShakerGrain_ = -1.0f;
    lastEnvNoiseAttackMs_ = -1.0f;
    lastEnvNoiseHoldMs_ = -1.0f;
    lastEnvNoiseDecayMs_ = -1.0f;
    lastEnvBodyDecayMs_ = -1.0f;
    lastEnvDecayScale_ = -1.0f;
    lastAmpDryDuration_ = -1;
    chestPhase_ = 0.0f;
    for (auto& pair : airIc1_) pair.fill(0.0f);
    for (auto& pair : airIc2_) pair.fill(0.0f);
    sizzleSplitIc1_.fill(0.0f);
    sizzleSplitIc2_.fill(0.0f);
    sizzlePostIc1_.fill(0.0f);
    sizzlePostIc2_.fill(0.0f);

    std::ranges::for_each(std::views::iota(size_t{0}, channels_.size()), [this](size_t chIdx) {
        auto& ch = channels_[chIdx];
        ch.hpf1.reset();
        ch.hpf2.reset();
        ch.lpf1.reset();
        ch.lpf2.reset();
        std::ranges::for_each(ch.bodyModes, [](SvfState& mode) { mode.reset(); });
        std::ranges::for_each(ch.bronzeModes, [](SvfState& mode) { mode.reset(); });
        ch.bronzeIc1.fill(0.0f);
        ch.bronzeIc2.fill(0.0f);
        ch.bronzeSettled = true;
        ch.bodyIc1.fill(0.0f);
        ch.bodyIc2.fill(0.0f);
        ch.bodySettled = true;
        ch.metalOversampler.reset();
        ch.sizzleAdaa.reset();
        ch.combAdaa.reset();
        ch.sizzleSplit.reset();
        ch.sizzlePostHp.reset();
        ch.tiltLp = 0.0f;
        ch.bodySubHp = 0.0f;
        ch.bodyWarmLp = 0.0f;
        ch.pinkB0 = ch.pinkB1 = ch.pinkB2 = 0.0f;
        ch.lofiHeld = 0.0f;
        ch.lofiCounter = 0;
        ch.metalPhases.fill(0.0f);
        ch.sizzlePhases.fill(0.0f);
        if (ch.combDirty) {
            std::ranges::fill(ch.combDelay, 0.0f);
            ch.combDirty = false;
        }
        ch.combWrite = 0;
        ch.combFilter = 0.0f;
        std::ranges::for_each(ch.diffusers, [](AllpassDiffuser& diff) { diff.reset(); });
        ch.modelBp.reset();
        ch.modelHp.reset();
        ch.shade = 1.0f;
        ch.shadeLp = 0.0f;
        ch.ringEnv = 1.0f;
        ch.splashFast = 1.0f;
        ch.splashSlow = 1.0f;
        ch.bellAttack = 1.0f;
        ch.rattleRise = 1.0f;
        ch.rattleClash = 0.0f;
        ch.beadRise = 1.0f;
        ch.beadClick = 0.0f;
        ch.grainPhaseA = chIdx == 0 ? 0.11f : 0.63f;
        ch.grainPhaseB = chIdx == 0 ? 0.94f : 1.07f;
        ch.grainEnv = 0.0f;
        ch.stickHp = 0.0f;
        ch.stickLp = 0.0f;
        ch.dcX = 0.0f;
        ch.dcY = 0.0f;
    });

    reverb_.reset();
}

void HatSynth::seedVoice(uint64_t voiceIndex) noexcept {
    if (voiceIndex == 0ULL) return;
    const auto mix = [](uint64_t value) noexcept {
        value += 0x9E3779B97F4A7C15ULL;
        value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ULL;
        value = (value ^ (value >> 27)) * 0x94D049BB133111EBULL;
        return value ^ (value >> 31);
    };
    burstPrng_ = mix(0x9E3779B97F4A7C15ULL ^ (voiceIndex * 3ULL + 1ULL));
    channels_[0].prng = mix(0x853C49E6748FEA9BULL ^ (voiceIndex * 3ULL + 2ULL));
    channels_[1].prng = mix(0xDA3E39CB94B95BDBULL ^ (voiceIndex * 3ULL + 3ULL));
    channels_[0].grainPrng = mix(0x5851F42D4C957F2DULL ^ (voiceIndex * 5ULL + 4ULL));
    channels_[1].grainPrng = mix(0x14057B7EF767814FULL ^ (voiceIndex * 5ULL + 5ULL));
}

float HatSynth::trackedPitchRatio(const HatSynthSettings& settings) const noexcept {
    if (settings.keyTracking == lastKeyTracking_ && settings.pitchBendSemitones == lastPitchBendSemis_)
        return cachedTrackedPitch_;
    const float track = std::clamp(settings.keyTracking, 0.0f, 1.0f);
    const float keyRatio = (track <= 0.0001f || midiPitchRatio_ == 1.0f) ? 1.0f : std::pow(midiPitchRatio_, track);
    const float bendRatio = std::abs(settings.pitchBendSemitones) > 1.0e-4f
        ? std::exp2(std::clamp(settings.pitchBendSemitones, -48.0f, 48.0f) / 12.0f)
        : 1.0f;
    return std::clamp(keyRatio * bendRatio, 0.25f, 4.0f);
}

void HatSynth::trigger(const HatSynthSettings& settings, float velocity) noexcept {
    start(settings, velocity, 1.0f);
}

void HatSynth::triggerMidi(const HatSynthSettings& settings, float velocity, int midiNoteNumber, int midiChannel) noexcept {
    const int note = std::clamp(midiNoteNumber, 0, 127);
    const float noteRatio = midiNoteToHz(note) / midiNoteToHz(kBaseMidiNote);
    start(settings, velocity, noteRatio);
    activeMidiNote_ = note;
    activeMidiChannel_ = std::clamp(midiChannel, 1, 16);
    fullAdsrActive_ = settings.fullAdsrEnabled;
    if (fullAdsrActive_) {
        totalDurationSamples_ = std::numeric_limits<int>::max();
        adsrReleaseStartLevel_ = fullAdsrEnvelopeAt(0, settings);
    }
}

float HatSynth::fullAdsrEnvelopeAt(int sample, const HatSynthSettings& settings) const noexcept {
    if (adsrReleaseStartSample_ >= 0) {
        if (adsrReleaseSamples_ <= 0) return 0.0f;
        const float releaseProgress = static_cast<float>(sample - adsrReleaseStartSample_)
            / static_cast<float>(adsrReleaseSamples_);
        return adsrReleaseStartLevel_ * std::clamp(1.0f - releaseProgress, 0.0f, 1.0f);
    }

    const float attackSamples = std::clamp(settings.ampAttackMs, 0.05f, 20.0f)
        * 0.001f * static_cast<float>(sampleRate_);
    const float decaySamples = std::clamp(settings.ampDecayMs, 1.0f, 600.0f)
        * 0.001f * static_cast<float>(sampleRate_);
    const float sustain = std::clamp(settings.ampSustain, 0.0f, 1.0f);
    if (static_cast<float>(sample) < attackSamples)
        return static_cast<float>(sample) / std::max(1.0f, attackSamples);
    if (static_cast<float>(sample) < attackSamples + decaySamples) {
        const float progress = (static_cast<float>(sample) - attackSamples) / std::max(1.0f, decaySamples);
        return 1.0f + (sustain - 1.0f) * progress;
    }
    return sustain;
}

void HatSynth::noteOff(int midiNoteNumber, int midiChannel, const HatSynthSettings& settings) noexcept {
    if (!fullAdsrActive_ || adsrReleaseStartSample_ >= 0
        || activeMidiNote_ != midiNoteNumber || activeMidiChannel_ != midiChannel)
        return;

    const int releaseStartSample = totalSamplesPlayed_;
    adsrReleaseStartLevel_ = fullAdsrEnvelopeAt(releaseStartSample, settings);
    adsrReleaseStartSample_ = releaseStartSample;
    const float releaseMs = std::clamp(settings.ampReleaseMs, 0.0f, 20000.0f);
    adsrReleaseSamples_ = releaseMs <= 0.0f
        ? 0
        : std::max(1, static_cast<int>(releaseMs * 0.001f * static_cast<float>(sampleRate_)));
    const float dryTailMs = dryTailDurationMs(settings);
    const float effectTailMs = std::max(dryTailMs, activeReverbTailMs(settings, false));
    const int tailSamples = static_cast<int>((effectTailMs + 0.08f) * 0.001f * static_cast<float>(sampleRate_));
    totalDurationSamples_ = std::max(totalSamplesPlayed_ + 1,
        adsrReleaseStartSample_ + adsrReleaseSamples_ + tailSamples);
}

void HatSynth::start(const HatSynthSettings& settings, float velocity, float pitchRatio) noexcept {
    reset();
    midiPitchRatio_ = pitchRatio;
    // Scatter oscillator phase so the partials don't start as one stacked click.
    // Each channel draws from its own PRNG, so L and R never start phase-locked.
    std::ranges::for_each(channels_, [](ChannelState& ch) {
        const auto scramble = [&](auto& phases) {
            std::ranges::for_each(phases, [&](float& phase) { phase = 0.5f * (nextRandom64(ch.prng) + 1.0f); });
        };
        scramble(ch.metalPhases);
        scramble(ch.sizzlePhases);
        ch.shade = 1.0f;
    });
    isPlaying_ = true;
    chokeStartSample_ = -1;
    velocity_ = std::clamp(velocity, 0.0f, 1.0f);

    preChickCount_ = std::clamp(settings.preChickCount, 1, 5);
    maxBurstSampleOffset_ = 0;
    const float spreadSamples = std::max(0.0f, settings.preChickSpreadMs) * 0.001f * static_cast<float>(sampleRate_);
    for (int i = 0; i < preChickCount_; ++i) {
        const float jitterTime = nextRandom64(burstPrng_) * 0.5f * settings.preChickJitter * spreadSamples;
        burstStartSamples_[i] = std::max(0, static_cast<int>(static_cast<float>(i) * spreadSamples + jitterTime));
        maxBurstSampleOffset_ = std::max(maxBurstSampleOffset_, burstStartSamples_[i]);
        const float progression = preChickCount_ > 1
            ? 0.65f + 0.35f * static_cast<float>(i) / static_cast<float>(preChickCount_ - 1)
            : 1.0f;
        const float jitterAmplitude = 1.0f + nextRandom64(burstPrng_) * 0.15f * settings.preChickJitter;
        burstAmplitudes_[i] = std::clamp(settings.preChickLevel * progression * jitterAmplitude, 0.05f, 1.0f);
        const float panDirection = (i % 2 == 0) ? -1.0f : 1.0f;
        const float panFraction = preChickCount_ > 1 ? static_cast<float>(i + 1) / static_cast<float>(preChickCount_) : 0.4f;
        const float pan = std::clamp(panDirection * settings.preChickFlamSpread * panFraction, -1.0f, 1.0f);
        burstPans_[i] = pan;
        burstGainL_[i] = std::sqrt(std::clamp(0.5f * (1.0f - pan), 0.0f, 1.0f));
        burstGainR_[i] = std::sqrt(std::clamp(0.5f * (1.0f + pan), 0.0f, 1.0f));
    }

    mainHitSample_ = preChickCount_ > 1
        ? static_cast<int>(static_cast<float>(preChickCount_ - 1) * spreadSamples)
        : 0;

    const float preRollMs = static_cast<float>(mainHitSample_) * 1000.0f / static_cast<float>(sampleRate_);
    const float dryTailMs = dryTailDurationMs(settings);
    const float effectTailMs = std::max(dryTailMs, activeReverbTailMs(settings, true));
    dryDurationSamples_ = std::max(1, static_cast<int>((preRollMs + dryTailMs + 0.08f) * 0.001f * static_cast<float>(sampleRate_)));
    totalDurationSamples_ = std::max(dryDurationSamples_,
        static_cast<int>((preRollMs + effectTailMs + 0.08f) * 0.001f * static_cast<float>(sampleRate_)));
}

void HatSynth::updateFilterCaches(const HatSynthSettings& settings) noexcept {
    if (std::abs(settings.noiseHPF - lastNoiseHPF_) > 1.0e-3f) {
        lastNoiseHPF_ = settings.noiseHPF;
        nh1Coeffs_ = computeSvfCoeffs(lastNoiseHPF_, 0.5412f, sampleRate_);
        nh2Coeffs_ = computeSvfCoeffs(lastNoiseHPF_, 1.3066f, sampleRate_);
    }
    if (std::abs(settings.noiseLPF - lastNoiseLPF_) > 1.0e-3f) {
        lastNoiseLPF_ = settings.noiseLPF;
        nl1Coeffs_ = computeSvfCoeffs(lastNoiseLPF_, 0.5412f, sampleRate_);
        nl2Coeffs_ = computeSvfCoeffs(lastNoiseLPF_, 1.3066f, sampleRate_);
    }

    const float clampedTone = std::clamp(settings.bodyTone, 0.0f, 1.0f);
    const float clampedScale = std::clamp(settings.decayScale, 0.25f, 2.0f);
    if (settings.keyTracking != lastKeyTracking_ || settings.pitchBendSemitones != lastPitchBendSemis_) {
        cachedTrackedPitch_ = trackedPitchRatio(settings);
        lastKeyTracking_ = settings.keyTracking;
        lastPitchBendSemis_ = settings.pitchBendSemitones;
    }
    const float trackedPitch = cachedTrackedPitch_;
    const bool pitchChanged = std::abs(trackedPitch - lastTrackedPitch_) > 1.0e-4f;

    if (std::abs(clampedTone - lastBodyTone_) > 1.0e-3f
        || std::abs(settings.bodyDecayMs - lastBodyDecayMs_) > 0.05f
        || std::abs(clampedScale - lastDecayScale_) > 1.0e-3f
        || pitchChanged) {
        lastBodyTone_ = clampedTone;
        lastBodyDecayMs_ = settings.bodyDecayMs;
        lastDecayScale_ = clampedScale;

        // A hat shell lives around 0.9–5 kHz. The old 330 Hz base was a tom.
        // High-Q modes store the strike energy. Higher modes die sooner.
        constexpr std::array<float, kShellModeCount> kShellRatios{{ 1.00f, 1.48f, 2.11f, 2.89f }};
        constexpr std::array<float, kShellModeCount> kShellWeights{{ +0.44f, -0.32f, +0.23f, -0.16f }};
        const float shellBaseHz = 880.0f * std::exp2(clampedTone * 1.05f) * trackedPitch;
        const float shellBaseTau = std::clamp(settings.bodyDecayMs * clampedScale * 0.00011f, 0.008f, 0.036f);
        std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t chIdx) {
            std::ranges::for_each(std::views::iota(size_t{0}, kShellModeCount), [&](size_t modeIdx) {
                const float detune = std::exp2(kShellDetuneCents[chIdx][modeIdx] / 1200.0f);
                const float modeHz = shellBaseHz * kShellRatios[modeIdx] * detune;
                const float modeTau = shellBaseTau * std::pow(kShellRatios[modeIdx], -0.55f);
                const float modeQuality = std::clamp(pi() * modeHz * modeTau, 18.0f, 185.0f);
                const auto coeffs = computeSvfCoeffs(modeHz, modeQuality, sampleRate_);
                bodyModeCoeffs_[chIdx][modeIdx] = coeffs;
                bodyA1_[chIdx][modeIdx] = coeffs.a1;
                bodyA2_[chIdx][modeIdx] = coeffs.a2;
                bodyA3_[chIdx][modeIdx] = coeffs.a3;
                bodyScale_[chIdx][modeIdx] = coeffs.modalScale * kShellWeights[modeIdx];
            });
        });
    }

    const int modelType = static_cast<int>(settings.noiseType);
    const float modelColor = std::clamp(settings.hissColor, -1.0f, 1.0f);
    const float modelDensity = std::clamp(settings.hissDensity, 0.0f, 1.0f);
    if (modelType != lastModelType_
        || std::abs(modelColor - lastModelColor_) > 1.0e-3f
        || std::abs(modelDensity - lastModelDensity_) > 1.0e-3f
        || pitchChanged) {
        lastModelType_ = modelType;
        lastModelColor_ = modelColor;
        lastModelDensity_ = modelDensity;
        lastTrackedPitch_ = trackedPitch;

        float bpHz = 6000.0f;
        float bpQ = 0.8f;
        float hpHz = 2500.0f;
        float hpQ = 0.7f;
        switch (settings.noiseType) {
            case NoiseType::CrispWhite:
                bpHz = 7200.0f * std::exp2(modelColor * 0.40f);
                // Broad hat band. A high Q here is a whistle, not a 909.
                bpQ = 0.72f + 0.35f * modelDensity;
                hpHz = std::clamp(bpHz * 0.42f, 1600.0f, 5200.0f);
                hpQ = 0.55f;
                break;
            case NoiseType::PinkSilk:
                bpHz = 4600.0f * std::exp2(modelColor * 0.32f);
                bpQ = 0.75f + 0.55f * modelDensity;
                hpHz = 1800.0f * std::exp2(std::max(0.0f, modelColor) * 0.40f);
                hpQ = 0.55f;
                break;
            case NoiseType::VelvetShimmer:
                hpHz = 3000.0f * std::exp2(modelColor * 0.25f);
                hpQ = 0.60f;
                bpHz = 8500.0f;
                bpQ = 0.70f;
                break;
            case NoiseType::LoFiCrunch:
                hpHz = 2800.0f * std::exp2(modelColor * 0.35f);
                hpQ = 0.70f;
                bpHz = 5200.0f;
                bpQ = 0.80f;
                break;
            case NoiseType::PulseStack: {
                const float filterPitch = std::pow(trackedPitch, 0.65f);
                hpHz = 3600.0f * std::exp2(modelColor * 0.32f) * filterPitch;
                hpQ = 0.72f;
                bpHz = 7400.0f * std::exp2(modelColor * 0.35f) * filterPitch;
                bpQ = 0.90f + 2.4f * modelDensity;
                break;
            }
            case NoiseType::DigitalMetal: {
                const float filterPitch = std::pow(trackedPitch, 0.65f);
                hpHz = 3900.0f * std::exp2(modelColor * 0.30f) * filterPitch;
                hpQ = 0.70f;
                bpHz = 8200.0f * std::exp2(modelColor * 0.25f) * filterPitch;
                bpQ = 1.05f;
                break;
            }
            case NoiseType::AnalogMetal: {
                const float filterPitch = std::pow(trackedPitch, 0.65f);
                hpHz = 3400.0f * std::exp2(modelColor * 0.28f) * filterPitch;
                hpQ = 0.75f;
                bpHz = 7800.0f * std::exp2(modelColor * 0.22f) * filterPitch;
                bpQ = 1.15f;
                break;
            }
            case NoiseType::BronzeCymbal: {
                hpHz = 3400.0f * std::exp2(modelColor * 0.35f) * std::pow(trackedPitch, 0.65f);
                hpQ = 0.60f;
                bpHz = 6200.0f;
                bpQ = 0.70f;

                // Damp upper bronze partials faster via tau_k = tau_0 * r_k^(-0.95).
                const float ring = std::clamp((modelDensity - 0.58f) / 0.30f, 0.0f, 1.0f);
                const float baseTau = 0.024f + 0.38f * ring;
                const float bronzeBaseHz = 780.0f * std::exp2(modelColor * 0.40f) * trackedPitch;
                std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t chIdx) {
                    bronzeA1_[chIdx].fill(0.0f);
                    bronzeA2_[chIdx].fill(0.0f);
                    bronzeA3_[chIdx].fill(0.0f);
                    bronzeScale_[chIdx].fill(0.0f);
                    std::ranges::for_each(std::views::iota(size_t{0}, kBronzeModeCount), [&](size_t modeIdx) {
                        const float detune = std::exp2(kBronzeDetuneCents[chIdx][modeIdx] / 1200.0f);
                        const float modeHz = bronzeBaseHz * kBronzeRatios[modeIdx] * detune;
                        const float modeTau = std::max(
                            0.0035f, baseTau * std::pow(kBronzeRatios[modeIdx], -0.95f));
                        const float modeQuality = std::clamp(pi() * modeHz * modeTau, 8.0f, 240.0f);
                        const auto coeffs = computeSvfCoeffs(modeHz, modeQuality, sampleRate_);
                        bronzeModeCoeffs_[chIdx][modeIdx] = coeffs;
                        bronzeA1_[chIdx][modeIdx] = coeffs.a1;
                        bronzeA2_[chIdx][modeIdx] = coeffs.a2;
                        bronzeA3_[chIdx][modeIdx] = coeffs.a3;
                        bronzeScale_[chIdx][modeIdx] = (modeIdx % 2 == 0) ? coeffs.modalScale : -coeffs.modalScale;
                    });
                });
                break;
            }
            case NoiseType::SupersawSizzle:
                hpHz = 5400.0f * std::exp2(modelColor * 0.28f);
                hpQ = 0.65f;
                bpHz = 8600.0f;
                bpQ = 0.80f;
                break;
            case NoiseType::CombWash:
                hpHz = 2000.0f * std::exp2(modelColor * 0.30f);
                hpQ = 0.70f;
                bpHz = 6400.0f;
                bpQ = 0.60f;
                break;
            case NoiseType::CrashSplash: {
                hpHz = 2200.0f * std::exp2(modelColor * 0.25f) * std::pow(trackedPitch, 0.40f);
                hpQ = 0.64f;
                bpHz = (6500.0f + 1300.0f * modelDensity) * std::exp2(modelColor * 0.26f);
                bpQ = 0.56f + 0.24f * modelDensity;

                const float crashBaseHz = 540.0f * std::exp2(modelColor * 0.35f) * trackedPitch;
                const float baseTau = 0.22f + 0.46f * modelDensity;
                std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t chIdx) {
                    bronzeA1_[chIdx].fill(0.0f);
                    bronzeA2_[chIdx].fill(0.0f);
                    bronzeA3_[chIdx].fill(0.0f);
                    bronzeScale_[chIdx].fill(0.0f);
                    std::ranges::for_each(std::views::iota(size_t{0}, kBronzeModeCount), [&](size_t modeIdx) {
                        const float detune = std::exp2((kBronzeDetuneCents[chIdx][modeIdx] * 1.4f) / 1200.0f);
                        const float modeHz = crashBaseHz * kBronzeRatios[modeIdx] * detune;
                        const float modeTau = std::max(0.008f, baseTau * std::pow(kBronzeRatios[modeIdx], -0.82f));
                        const float modeQuality = std::clamp(pi() * modeHz * modeTau, 10.0f, 235.0f);
                        const auto coeffs = computeSvfCoeffs(modeHz, modeQuality, sampleRate_);
                        bronzeModeCoeffs_[chIdx][modeIdx] = coeffs;
                        bronzeA1_[chIdx][modeIdx] = coeffs.a1;
                        bronzeA2_[chIdx][modeIdx] = coeffs.a2;
                        bronzeA3_[chIdx][modeIdx] = coeffs.a3;
                        bronzeScale_[chIdx][modeIdx] = (modeIdx % 2 == 0) ? coeffs.modalScale : -coeffs.modalScale;
                    });
                });
                break;
            }
            case NoiseType::RideBell: {
                const float domeBaseHz = 920.0f * trackedPitch * std::exp2(modelColor * 0.35f);
                const float bowBaseHz = 720.0f * trackedPitch * std::exp2(modelColor * 0.35f);
                hpHz = std::clamp(2600.0f * std::exp2(modelColor * 0.28f) * std::pow(trackedPitch, 0.45f), 900.0f, 9000.0f);
                hpQ = 0.68f;
                bpHz = std::clamp(6400.0f * std::exp2(modelColor * 0.25f) * std::pow(trackedPitch, 0.35f), 1800.0f, 16000.0f);
                bpQ = 0.85f + 0.45f * modelDensity;

                // Modes 0..4 form the high-Q spun-bronze bell dome cluster; modes 5..13 form the metallic bow shimmer.
                constexpr std::array<float, 5> kRideDomeRatios{{ 1.00f, 1.53f, 2.31f, 3.48f, 4.92f }};
                const float domeTau = 0.38f + 0.54f * modelDensity;
                const float bowTau = 0.08f + 0.22f * modelDensity;
                std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t chIdx) {
                    std::ranges::for_each(std::views::iota(size_t{0}, size_t{5}), [&](size_t modeIdx) {
                        const float detune = std::exp2((kBronzeDetuneCents[chIdx][modeIdx] * 6.5f) / 1200.0f);
                        const float modeHz = domeBaseHz * kRideDomeRatios[modeIdx] * detune;
                        const float modeTau = domeTau * std::pow(kRideDomeRatios[modeIdx], -0.36f);
                        const float modeQuality = std::clamp(pi() * modeHz * modeTau, 60.0f, 240.0f);
                        bronzeModeCoeffs_[chIdx][modeIdx] = computeSvfCoeffs(modeHz, modeQuality, sampleRate_);
                    });
                    std::ranges::for_each(std::views::iota(size_t{5}, kBronzeModeCount), [&](size_t modeIdx) {
                        const float detune = std::exp2((kBronzeDetuneCents[chIdx][modeIdx] * 3.0f) / 1200.0f);
                        const float modeHz = bowBaseHz * kBronzeRatios[modeIdx] * detune;
                        const float modeTau = std::max(0.006f, bowTau * std::pow(kBronzeRatios[modeIdx], -0.80f));
                        const float modeQuality = std::clamp(pi() * modeHz * modeTau, 14.0f, 190.0f);
                        bronzeModeCoeffs_[chIdx][modeIdx] = computeSvfCoeffs(modeHz, modeQuality, sampleRate_);
                    });
                });
                break;
            }
            case NoiseType::Tambourine: {
                hpHz = std::clamp(5200.0f * std::exp2(modelColor * 0.18f), 2200.0f, 11000.0f);
                hpQ = 0.72f;
                bpHz = std::clamp(8150.0f * std::exp2(modelColor * 0.16f), 4000.0f, 14500.0f);
                bpQ = 0.95f + 0.55f * modelDensity;

                // Five paired steel/brass jingle disc resonances across 5.2-11.8 kHz, weighted toward 6.5-9.5 kHz.
                constexpr std::array<float, 10> kJingleHz{{
                    5280.0f, 5490.0f, 6580.0f, 6840.0f, 7460.0f, 7790.0f, 8620.0f, 8990.0f, 10240.0f, 11560.0f
                }};
                const float jinglePitch = std::exp2(modelColor * 0.20f) * std::pow(trackedPitch, 0.30f);
                const float jingleQ = 24.0f + 36.0f * modelDensity;
                std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t chIdx) {
                    std::ranges::for_each(std::views::iota(size_t{0}, kJingleHz.size()), [&](size_t modeIdx) {
                        const float detune = std::exp2((kBronzeDetuneCents[chIdx][modeIdx] * 2.2f) / 1200.0f);
                        const float modeHz = kJingleHz[modeIdx] * jinglePitch * detune;
                        bronzeModeCoeffs_[chIdx][modeIdx] = computeSvfCoeffs(modeHz, jingleQ, sampleRate_);
                    });
                });
                break;
            }
            case NoiseType::CabasaShaker: {
                hpHz = std::clamp(6100.0f * std::exp2(modelColor * 0.18f) * std::pow(trackedPitch, 0.25f), 2500.0f, 12500.0f);
                hpQ = 0.80f;
                bpHz = std::clamp(11200.0f * std::exp2(modelColor * 0.16f) * std::pow(trackedPitch, 0.25f), 4500.0f, 17500.0f);
                bpQ = 0.82f + 0.50f * modelDensity;

                constexpr std::array<float, 4> kBeadHz{{ 6450.0f, 8850.0f, 11600.0f, 14300.0f }};
                const float beadPitch = std::exp2(modelColor * 0.16f) * std::pow(trackedPitch, 0.25f);
                const float beadQ = 5.5f + 5.0f * modelDensity;
                std::ranges::for_each(std::views::iota(size_t{0}, size_t{2}), [&](size_t chIdx) {
                    std::ranges::for_each(std::views::iota(size_t{0}, kBeadHz.size()), [&](size_t modeIdx) {
                        const float detune = std::exp2((kShellDetuneCents[chIdx][modeIdx] * 2.5f) / 1200.0f);
                        const float modeHz = kBeadHz[modeIdx] * beadPitch * detune;
                        bronzeModeCoeffs_[chIdx][modeIdx] = computeSvfCoeffs(modeHz, beadQ, sampleRate_);
                    });
                });
                break;
            }
        }
        modelBpCoeffs_ = computeSvfCoeffs(bpHz, bpQ, sampleRate_);
        modelHpCoeffs_ = computeSvfCoeffs(hpHz, hpQ, sampleRate_);
        const float sr = static_cast<float>(sampleRate_);
        splashSlowMul_ = fastExpNeg(1.0f / (sr * (0.150f + 0.060f * modelDensity)));
        lastShadeNoiseDecayMs_ = -1.0f;
    }

    const float sr = static_cast<float>(sampleRate_);
    if (settings.noiseDecayMs != lastShadeNoiseDecayMs_) {
        lastShadeNoiseDecayMs_ = settings.noiseDecayMs;
        float tau = 0.15f + 0.10f * (1.0f - modelDensity);
        if (settings.noiseType == NoiseType::CrashSplash) {
            tau = std::max(0.85f, settings.noiseDecayMs * 0.00085f);
        } else if (settings.noiseType == NoiseType::RideBell) {
            tau = std::max(0.55f, settings.noiseDecayMs * 0.00075f);
        } else if (settings.noiseType == NoiseType::Tambourine || settings.noiseType == NoiseType::CabasaShaker) {
            tau = 0.95f;
        }
        shadeDecayMul_ = fastExpNeg(1.0f / (sr * tau));
    }

    const float clampedGrain = std::clamp(settings.shakerGrain, 0.0f, 1.0f);
    if (clampedGrain != lastShakerGrain_) {
        lastShakerGrain_ = clampedGrain;
        const float grainTau = 0.0030f + 0.0024f * (1.0f - clampedGrain);
        grainEnvMul_ = fastExpNeg(1.0f / (sr * grainTau));
    }

    if (settings.noiseAttackMs != lastEnvNoiseAttackMs_
        || settings.noiseHoldMs != lastEnvNoiseHoldMs_
        || settings.noiseDecayMs != lastEnvNoiseDecayMs_
        || settings.bodyDecayMs != lastEnvBodyDecayMs_
        || clampedScale != lastEnvDecayScale_) {
        lastEnvNoiseAttackMs_ = settings.noiseAttackMs;
        lastEnvNoiseHoldMs_ = settings.noiseHoldMs;
        lastEnvNoiseDecayMs_ = settings.noiseDecayMs;
        lastEnvBodyDecayMs_ = settings.bodyDecayMs;
        lastEnvDecayScale_ = clampedScale;
        noiseAttackSamples_ = std::max(0.0f, settings.noiseAttackMs) * 0.001f * sr;
        invNoiseAttackSamples_ = noiseAttackSamples_ > 0.0f ? (1.0f / noiseAttackSamples_) : 0.0f;
        const float holdSamples = std::max(0.0f, settings.noiseHoldMs) * 0.001f * sr;
        noiseHoldEndSamples_ = noiseAttackSamples_ + holdSamples;
        const float nDecaySamples = std::max(1.0f, settings.noiseDecayMs * clampedScale * 0.001f * sr);
        invNoiseDecaySamples_ = 1.0f / nDecaySamples;
        invNoiseExpTau_ = 1.0f / std::max(1.0f, nDecaySamples * 0.20f);
        const float bHoldSamples = std::max(0.0f, std::min(settings.noiseHoldMs, 10.0f)) * 0.001f * sr;
        bodyHoldEndSamples_ = noiseAttackSamples_ + bHoldSamples;
        const float bDecaySamples = std::max(1.0f, settings.bodyDecayMs * clampedScale * 0.001f * sr);
        invBodyDecaySamples_ = 1.0f / bDecaySamples;
        invBodyExpTau_ = 1.0f / std::max(1.0f, bDecaySamples * 0.20f);
    }

    if (dryDurationSamples_ != lastAmpDryDuration_
        || settings.ampAttackMs != lastAmpAttackMs_
        || settings.ampDecayMs != lastAmpDecayMs_
        || settings.ampSustain != lastAmpSustain_
        || settings.ampReleaseMs != lastAmpReleaseMs_) {
        lastAmpDryDuration_ = dryDurationSamples_;
        lastAmpAttackMs_ = settings.ampAttackMs;
        lastAmpDecayMs_ = settings.ampDecayMs;
        lastAmpSustain_ = settings.ampSustain;
        lastAmpReleaseMs_ = settings.ampReleaseMs;
        const float dryDuration = static_cast<float>(dryDurationSamples_);
        const float attackSamples = std::clamp(settings.ampAttackMs, 0.05f, 20.0f) * 0.001f * sr;
        const float releaseSamples = std::clamp(settings.ampReleaseMs, 5.0f, kOneShotMaxReleaseMs) * 0.001f * sr;
        ampSafeAttack_ = std::min(attackSamples, dryDuration * 0.30f);
        ampInvAttack_ = 1.0f / std::max(1.0f, ampSafeAttack_);
        const float postAttackDuration = std::max(1.0f, dryDuration - noiseAttackSamples_);
        const float maxOneShotRelease = settings.noiseAttackMs > 40.0f
            ? std::min(dryDuration * 0.35f, postAttackDuration * 0.65f)
            : dryDuration * 0.35f;
        const float safeRelease = std::min(releaseSamples, maxOneShotRelease);
        const float decaySamples = std::clamp(settings.ampDecayMs, 1.0f, 600.0f) * 0.001f * sr;
        const float safeDecay = std::min(decaySamples, std::max(0.0f, dryDuration - ampSafeAttack_ - safeRelease));
        ampDecayEnd_ = ampSafeAttack_ + safeDecay;
        ampInvDecay_ = 1.0f / std::max(1.0f, safeDecay);
        ampSustain_ = std::clamp(settings.ampSustain, 0.0f, 1.0f);
        ampReleaseStart_ = std::max(ampDecayEnd_, dryDuration - safeRelease);
        ampInvRelease_ = 1.0f / std::max(1.0f, dryDuration - ampReleaseStart_);
    }
}

float HatSynth::generateHissChannel(
    ChannelState& ch, int channelIdx, float strikeExcite, const HatSynthSettings& settings) noexcept {
    const float white = nextRandom64(ch.prng) * noiseScale_;
    ch.pinkB0 = pinkPoles_[0] * ch.pinkB0 + white * pinkGains_[0];
    ch.pinkB1 = pinkPoles_[1] * ch.pinkB1 + white * pinkGains_[1];
    ch.pinkB2 = pinkPoles_[2] * ch.pinkB2 + white * pinkGains_[2];
    const float pink = (ch.pinkB0 + ch.pinkB1 + ch.pinkB2 + white * 0.1848f) * 0.35f;

    const float sr = static_cast<float>(sampleRate_);
    const float color = std::clamp(settings.hissColor, -1.0f, 1.0f);
    const float density = std::clamp(settings.hissDensity, 0.0f, 1.0f);
    const float trackedPitch = cachedTrackedPitch_;
    if (!fullAdsrActive_) {
        ch.shade *= shadeDecayMul_;
    }

    switch (settings.noiseType) {
        case NoiseType::CrispWhite: {
            // 909-style: noise through a resonant peak plus a softer highpassed bed.
            const float bp = stepSvf(white, ch.modelBp, modelBpCoeffs_).bandpass;
            const float hp = stepSvf(white, ch.modelHp, modelHpCoeffs_).highpass;
            return bp * 1.05f + hp * 0.42f;
        }
        case NoiseType::PinkSilk: {
            const float bed = 0.72f * pink + 0.28f * white;
            const float bp = stepSvf(bed, ch.modelBp, modelBpCoeffs_).bandpass;
            const float hp = stepSvf(pink, ch.modelHp, modelHpCoeffs_).highpass;
            return bp * 0.72f + hp * 0.28f + pink * 0.06f;
        }
        case NoiseType::VelvetShimmer: {
            // Soft noisy shimmer. Sine partials here read as a bell, not a hat.
            const float air = stepSvf(white, ch.modelHp, modelHpCoeffs_).highpass;
            const float bp = stepSvf(0.55f * white + 0.45f * pink, ch.modelBp, modelBpCoeffs_).bandpass;
            const float rateHz = 3.2f + 4.5f * density;
            const float lfo = 0.78f + 0.22f * fastSin2Pi(advancePhase(ch.sizzlePhases[0], rateHz, sampleRate_));
            return (bp * 0.95f + air * 0.42f) * lfo;
        }
        case NoiseType::LoFiCrunch: {
            const float bright = stepSvf(white, ch.modelHp, modelHpCoeffs_).highpass;
            const int holdSteps = 2 + static_cast<int>(density * 3.0f);
            const float levels = std::max(8.0f, 26.0f - density * 14.0f);
            if (ch.lofiCounter <= 0) {
                ch.lofiHeld = std::round(bright * levels) / levels;
                ch.lofiCounter = holdSteps;
            }
            --ch.lofiCounter;
            const float crushed = ch.lofiHeld + (0.18f + 0.12f * color) * (bright - ch.lofiHeld);
            return detail::fastTanhF(crushed * (1.6f + 0.9f * density)) * 0.58f;
        }
        case NoiseType::PulseStack:
        case NoiseType::DigitalMetal:
        case NoiseType::AnalogMetal: {
            // Six PolyBLEP squares at the 808 metal ratios, ring-modulated in pairs, then highpassed.
            // The matrix runs at 4x so the ring-mod sum tones do not fold back into the hat band.
            constexpr std::array<float, 6> kBaseHz{{ 205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f }};
            constexpr std::array<float, 6> kPulseWidths{{ 0.465f, 0.525f, 0.480f, 0.535f, 0.470f, 0.515f }};
            const float pitchScale = std::exp2(color * 0.42f) * trackedPitch;
            const float oversampledRateF = static_cast<float>(std::max(4000.0, sampleRate_ * 4.0));
            const float invOversampledRate = 1.0f / oversampledRateF;
            const float maxOscHz = oversampledRateF * 0.46f;
            const bool isPulseStack = settings.noiseType == NoiseType::PulseStack;
            const bool isAnalogMetal = settings.noiseType == NoiseType::AnalogMetal;
            const float ringGain = 0.85f + 0.25f * density;
            const float tanhScale = 1.15f + 0.55f * density;

            std::array<float, 6> phaseSteps{};
            for (size_t oscIdx = 0; oscIdx < 6; ++oscIdx) {
                const float oscHz = std::min(
                    kBaseHz[oscIdx] * pitchScale * kMetalDetuneRatios[channelIdx][oscIdx], maxOscHz);
                phaseSteps[oscIdx] = oscHz * invOversampledRate;
            }

            std::array<float, 4> oversampledBlock{};
            for (size_t subIdx = 0; subIdx < 4; ++subIdx) {
                std::array<float, 6> squares{};
                for (size_t oscIdx = 0; oscIdx < 6; ++oscIdx) {
                    const float phaseStep = phaseSteps[oscIdx];
                    float phase = ch.metalPhases[oscIdx] + phaseStep;
                    if (phase >= 1.0f) phase -= 1.0f;
                    ch.metalPhases[oscIdx] = phase;

                    const float pw = isPulseStack ? kPulseWidths[oscIdx] : 0.5f;
                    float fallPhase = phase + (1.0f - pw);
                    if (fallPhase >= 1.0f) fallPhase -= 1.0f;
                    const float baseWave = phase < pw ? 1.0f : -1.0f;
                    const float blepSquare = baseWave + polyBlep(phase, phaseStep) - polyBlep(fallPhase, phaseStep)
                        - (2.0f * pw - 1.0f);
                    squares[oscIdx] = 0.62f * blepSquare;
                }
                const float ringMod = (squares[0] * squares[1] + squares[2] * squares[3] + squares[4] * squares[5])
                    * ringGain;
                float signal = ringMod;
                if (!isAnalogMetal) {
                    const float stack = (squares[0] + squares[1] + squares[2]
                                       + squares[3] + squares[4] + squares[5]) * (1.0f / 6.0f);
                    signal = isPulseStack ? stack : (0.65f * stack + 0.35f * ringMod);
                }
                oversampledBlock[subIdx] = detail::fastTanhF(signal * tanhScale);
            }

            const float shaped = ch.metalOversampler.downsample(oversampledBlock);
            const float hp = stepSvf(shaped, ch.modelHp, modelHpCoeffs_).highpass;
            if (isPulseStack) {
                const float resonant = stepSvf(shaped * 0.72f + white * 0.28f, ch.modelBp, modelBpCoeffs_).bandpass;
                return hp * 1.15f + resonant * 0.55f;
            }
            if (settings.noiseType == NoiseType::DigitalMetal) {
                const float rawMix = std::clamp(hp * 1.15f + white * 0.52f, -1.0f, 1.0f);
                const float quantized = std::round(rawMix * 31.0f) * (1.0f / 31.0f);
                const auto outBand = stepSvf(quantized, ch.modelBp, modelBpCoeffs_);
                return outBand.bandpass * 0.85f + outBand.highpass * 0.45f;
            }
            const float grit = stepSvf(white, ch.modelBp, modelBpCoeffs_).bandpass;
            ch.ringEnv *= ringEnv28Mul_;
            const float follow = 0.55f + 0.45f * std::min(1.0f, std::abs(shaped) * 1.4f);
            return hp * 1.7f * ch.ringEnv + grit * 0.95f * follow;
        }
        case NoiseType::BronzeCymbal: {
            // Density above about 0.6 keeps the partials ringing (ride / bell).
            // Below that they die in a few dozen milliseconds and the tail is noise.
            const float ring = std::clamp((density - 0.58f) / 0.30f, 0.0f, 1.0f);
            const float sustainFeed = fullAdsrActive_ ? (0.008f * ring * white * modalNoiseScale_) : 0.0f;
            const float modalInput = strikeExcite + sustainFeed;
            if (std::abs(modalInput) > 1.0e-9f)
                ch.bronzeSettled = false;
            float modalSum = 0.0f;
            if (!ch.bronzeSettled) {
#if defined(OPENHATTER_SSE2)
                const __m128 inV = _mm_set1_ps(modalInput);
                const __m128 twoV = _mm_set1_ps(2.0f);
                const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
                __m128 sumV = _mm_setzero_ps();
                __m128 energyV = _mm_setzero_ps();
                for (size_t base = 0; base < 16; base += 4) {
                    __m128 ic1 = _mm_loadu_ps(&ch.bronzeIc1[base]);
                    __m128 ic2 = _mm_loadu_ps(&ch.bronzeIc2[base]);
                    const __m128 a1 = _mm_loadu_ps(&bronzeA1_[channelIdx][base]);
                    const __m128 a2 = _mm_loadu_ps(&bronzeA2_[channelIdx][base]);
                    const __m128 a3 = _mm_loadu_ps(&bronzeA3_[channelIdx][base]);
                    const __m128 scale = _mm_loadu_ps(&bronzeScale_[channelIdx][base]);
                    const __m128 v3 = _mm_sub_ps(inV, ic2);
                    const __m128 v1 = _mm_add_ps(_mm_mul_ps(a1, ic1), _mm_mul_ps(a2, v3));
                    const __m128 v2 = _mm_add_ps(ic2, _mm_add_ps(_mm_mul_ps(a2, ic1), _mm_mul_ps(a3, v3)));
                    ic1 = _mm_sub_ps(_mm_mul_ps(twoV, v1), ic1);
                    ic2 = _mm_sub_ps(_mm_mul_ps(twoV, v2), ic2);
                    _mm_storeu_ps(&ch.bronzeIc1[base], ic1);
                    _mm_storeu_ps(&ch.bronzeIc2[base], ic2);
                    sumV = _mm_add_ps(sumV, _mm_mul_ps(v1, scale));
                    energyV = _mm_max_ps(energyV, _mm_add_ps(_mm_and_ps(ic1, absMask), _mm_and_ps(ic2, absMask)));
                }
                const __m128 shuf = _mm_shuffle_ps(sumV, sumV, _MM_SHUFFLE(2, 3, 0, 1));
                const __m128 sums = _mm_add_ps(sumV, shuf);
                modalSum = _mm_cvtss_f32(_mm_add_ss(sums, _mm_movehl_ps(sums, sums)));
                if (std::abs(modalInput) <= 1.0e-9f) {
                    const __m128 eShuf = _mm_shuffle_ps(energyV, energyV, _MM_SHUFFLE(2, 3, 0, 1));
                    const __m128 eMax = _mm_max_ps(energyV, eShuf);
                    const float maxState = _mm_cvtss_f32(_mm_max_ss(eMax, _mm_movehl_ps(eMax, eMax)));
                    const float bellsOutGain = 0.14699368f * (0.24f + 3.20f * ring);
                    if (maxState * bellsOutGain < 1.5e-7f)
                        ch.bronzeSettled = true;
                }
#else
                float maxState = 0.0f;
                for (size_t modeIdx = 0; modeIdx < kBronzeModeCount; ++modeIdx) {
                    const float v3 = modalInput - ch.bronzeIc2[modeIdx];
                    const float v1 = bronzeA1_[channelIdx][modeIdx] * ch.bronzeIc1[modeIdx]
                        + bronzeA2_[channelIdx][modeIdx] * v3;
                    const float v2 = ch.bronzeIc2[modeIdx]
                        + bronzeA2_[channelIdx][modeIdx] * ch.bronzeIc1[modeIdx]
                        + bronzeA3_[channelIdx][modeIdx] * v3;
                    ch.bronzeIc1[modeIdx] = 2.0f * v1 - ch.bronzeIc1[modeIdx];
                    ch.bronzeIc2[modeIdx] = 2.0f * v2 - ch.bronzeIc2[modeIdx];
                    modalSum += v1 * bronzeScale_[channelIdx][modeIdx];
                    maxState = std::max(maxState, std::abs(ch.bronzeIc1[modeIdx]) + std::abs(ch.bronzeIc2[modeIdx]));
                }
                if (std::abs(modalInput) <= 1.0e-9f && maxState < 1.0e-8f)
                    ch.bronzeSettled = true;
#endif
            }
            constexpr float kBellScale = 0.14699368f; // 0.55f / sqrt(14.0f)
            const float bells = modalSum * kBellScale;
            const float wash = stepSvf(0.80f * white + 0.20f * pink, ch.modelHp, modelHpCoeffs_).highpass;
            return bells * (0.24f + 3.20f * ring) + wash * (0.95f - 0.60f * ring);
        }
        case NoiseType::SupersawSizzle: {
            constexpr std::array<float, 5> kHz{{ 1880.0f, 2640.0f, 3520.0f, 4680.0f, 6120.0f }};
            const float pitchScale = std::exp2(color * 0.32f);
            const float spread = channelIdx == 0 ? -1.0f : 1.0f;
            float sum = 0.0f;
            for (size_t idx = 0; idx < kHz.size(); ++idx) {
                const float detune = 1.0f + spread * (0.003f + 0.012f * density) * static_cast<float>(idx + 1) * 0.2f;
                const float hz = kHz[idx] * pitchScale * detune;
                const float phase = advancePhase(ch.sizzlePhases[idx], hz, sampleRate_);
                const float tri = bandLimitedPartials(phase, hz, sr, 5, 2, 2.0f);
                sum += bandLimitGain(hz, sr) * tri * (1.0f - 0.12f * static_cast<float>(idx));
            }
            const float air = stepSvf(white, ch.modelHp, modelHpCoeffs_).highpass;
            ch.ringEnv *= ringEnv20Mul_;
            return sum * 0.22f * ch.ringEnv + air * 0.78f;
        }
        case NoiseType::CombWash: {
            const float input = 0.70f * white + 0.30f * pink;
            if (ch.combDelay.empty()) return input;
            const float baseMs = (channelIdx == 0 ? 4.15f : 5.55f) * (1.12f - 0.38f * color);
            const float primaryDelay = std::max(0.25f, baseMs) * 0.001f * sr;
            const float secondaryDelay = std::max(0.25f, baseMs * 0.67f) * 0.001f * sr;
            const float delayed = 0.64f * readLagrange3Pow2(ch.combDelay.data(), combMask_, ch.combWrite, primaryDelay)
                + 0.36f * readLagrange3Pow2(ch.combDelay.data(), combMask_, ch.combWrite, secondaryDelay);

            const float dampHz = std::clamp(3800.0f + 4400.0f * (1.0f - 0.55f * density) + 1600.0f * color,
                                            1400.0f, sr * 0.42f);
            const float dampAlpha = 1.0f - fastExpNeg(2.0f * pi() * dampHz / sr);
            ch.combFilter += dampAlpha * (delayed - ch.combFilter);
            const float feedback = 0.34f + 0.48f * density;
            ch.combDelay[ch.combWrite] = ch.combAdaa.process(input + ch.combFilter * feedback);
            ch.combWrite = (ch.combWrite + 1) & combMask_;
            ch.combDirty = true;
            const float mixed = 0.16f * input + 1.02f * delayed;
            return stepSvf(mixed, ch.modelHp, modelHpCoeffs_).highpass * 1.10f;
        }
        case NoiseType::CrashSplash: {
            ch.splashFast *= splashFastMul_;
            ch.splashSlow *= splashSlowMul_;
            const float bloom = std::clamp((ch.splashSlow - ch.splashFast) * 1.68f, 0.0f, 1.0f);
            const float tailFloor = 0.44f * (1.0f - ch.splashFast);
            const float washGain = 0.08f + tailFloor + 1.06f * bloom;

            const float modalInput = strikeExcite * 0.72f + (white * (0.008f + 0.034f * bloom)) * modalNoiseScale_;
            if (std::abs(modalInput) > 1.0e-9f)
                ch.bronzeSettled = false;
            float bronzePlate = 0.0f;
            if (!ch.bronzeSettled) {
#if defined(OPENHATTER_SSE2)
                const __m128 inV = _mm_set1_ps(modalInput);
                const __m128 twoV = _mm_set1_ps(2.0f);
                __m128 sumV = _mm_setzero_ps();
                for (size_t base = 0; base < 16; base += 4) {
                    __m128 ic1 = _mm_loadu_ps(&ch.bronzeIc1[base]);
                    __m128 ic2 = _mm_loadu_ps(&ch.bronzeIc2[base]);
                    const __m128 a1 = _mm_loadu_ps(&bronzeA1_[channelIdx][base]);
                    const __m128 a2 = _mm_loadu_ps(&bronzeA2_[channelIdx][base]);
                    const __m128 a3 = _mm_loadu_ps(&bronzeA3_[channelIdx][base]);
                    const __m128 scale = _mm_loadu_ps(&bronzeScale_[channelIdx][base]);
                    const __m128 v3 = _mm_sub_ps(inV, ic2);
                    const __m128 v1 = _mm_add_ps(_mm_mul_ps(a1, ic1), _mm_mul_ps(a2, v3));
                    const __m128 v2 = _mm_add_ps(ic2, _mm_add_ps(_mm_mul_ps(a2, ic1), _mm_mul_ps(a3, v3)));
                    ic1 = _mm_sub_ps(_mm_mul_ps(twoV, v1), ic1);
                    ic2 = _mm_sub_ps(_mm_mul_ps(twoV, v2), ic2);
                    _mm_storeu_ps(&ch.bronzeIc1[base], ic1);
                    _mm_storeu_ps(&ch.bronzeIc2[base], ic2);
                    sumV = _mm_add_ps(sumV, _mm_mul_ps(v1, scale));
                }
                const __m128 shuf = _mm_shuffle_ps(sumV, sumV, _MM_SHUFFLE(2, 3, 0, 1));
                const __m128 sums = _mm_add_ps(sumV, shuf);
                bronzePlate = _mm_cvtss_f32(_mm_add_ss(sums, _mm_movehl_ps(sums, sums)));
#else
                for (size_t modeIdx = 0; modeIdx < kBronzeModeCount; ++modeIdx) {
                    const float v3 = modalInput - ch.bronzeIc2[modeIdx];
                    const float v1 = bronzeA1_[channelIdx][modeIdx] * ch.bronzeIc1[modeIdx]
                        + bronzeA2_[channelIdx][modeIdx] * v3;
                    const float v2 = ch.bronzeIc2[modeIdx]
                        + bronzeA2_[channelIdx][modeIdx] * ch.bronzeIc1[modeIdx]
                        + bronzeA3_[channelIdx][modeIdx] * v3;
                    ch.bronzeIc1[modeIdx] = 2.0f * v1 - ch.bronzeIc1[modeIdx];
                    ch.bronzeIc2[modeIdx] = 2.0f * v2 - ch.bronzeIc2[modeIdx];
                    bronzePlate += v1 * bronzeScale_[channelIdx][modeIdx];
                }
#endif
            }
            bronzePlate *= 0.09086882f; // 0.34f / sqrt(14.0f)

            const float turbulenceIn = 0.78f * white + 0.22f * pink;
            float dispersed = turbulenceIn;
            if (!ch.combDelay.empty()) {
                const float tapMsA = channelIdx == 0 ? 1.73f : 2.19f;
                const float tapMsB = channelIdx == 0 ? 3.89f : 4.43f;
                const float tapA = readLagrange3Pow2(ch.combDelay.data(), combMask_, ch.combWrite, tapMsA * 0.001f * sr);
                const float tapB = readLagrange3Pow2(ch.combDelay.data(), combMask_, ch.combWrite, tapMsB * 0.001f * sr);
                const float recirc = 0.58f * tapA + 0.42f * tapB;
                ch.combFilter += 0.45f * (recirc - ch.combFilter);
                ch.combDelay[ch.combWrite] = ch.combAdaa.process(turbulenceIn + ch.combFilter * (0.20f + 0.16f * density));
                ch.combWrite = (ch.combWrite + 1) & combMask_;
                ch.combDirty = true;
                dispersed = 0.44f * turbulenceIn + 0.78f * recirc;
            }
            const float hpWash = stepSvf(dispersed, ch.modelHp, modelHpCoeffs_).highpass;
            const float bpWash = stepSvf(dispersed, ch.modelBp, modelBpCoeffs_).bandpass;
            return bronzePlate + (bpWash * 0.82f + hpWash * 0.54f) * washGain;
        }
        case NoiseType::RideBell: {
            ch.bellAttack *= bellAttackMul_;
            const float sustainDome = fullAdsrActive_ ? (0.012f * white * modalNoiseScale_) : 0.0f;
            const float domeExcite = (white * ch.bellAttack * 0.46f) * modalNoiseScale_ + sustainDome;
            constexpr std::array<float, 5> domeWeights{{ 1.00f, 0.78f, 0.62f, 0.46f, 0.34f }};
            float domeSum = 0.0f;
            for (size_t modeIdx = 0; modeIdx < 5; ++modeIdx) {
                domeSum += domeWeights[modeIdx]
                    * stepSvf(domeExcite, ch.bronzeModes[modeIdx], bronzeModeCoeffs_[channelIdx][modeIdx]).resonator;
            }

            const float bowExcite = (white * (0.011f + 0.017f * density + 0.22f * ch.bellAttack)) * modalNoiseScale_;
            float bowModes = 0.0f;
            for (size_t modeIdx = 5; modeIdx < kBronzeModeCount; ++modeIdx) {
                const float polarity = (modeIdx % 2 == 0) ? 1.0f : -1.0f;
                bowModes += polarity
                    * stepSvf(bowExcite, ch.bronzeModes[modeIdx], bronzeModeCoeffs_[channelIdx][modeIdx]).resonator;
            }
            const float bowWash = stepSvf(white, ch.modelBp, modelBpCoeffs_).bandpass * 0.26f
                + stepSvf(0.75f * white + 0.25f * pink, ch.modelHp, modelHpCoeffs_).highpass * 0.14f;
            return domeSum * 0.56f + bowModes * 0.22f + bowWash * (0.48f + 0.35f * (1.0f - density));
        }
        case NoiseType::Tambourine: {
            ch.rattleRise *= rattleRiseMul_;
            const float swell = 1.0f - ch.rattleRise;
            const float rateScaleA = channelIdx == 0 ? 0.95f : 1.05f;
            const float rateScaleB = channelIdx == 0 ? 1.04f : 0.96f;
            const float bounceA = 0.5f + 0.5f * fastSin2Pi(
                advancePhase(ch.sizzlePhases[0], (34.0f + 26.0f * density) * rateScaleA, sampleRate_));
            const float bounceB = 0.5f + 0.5f * fastSin2Pi(
                advancePhase(ch.sizzlePhases[1], (59.0f + 38.0f * density) * rateScaleB, sampleRate_));
            ch.rattleClash *= rattleClashMul_;
            const float whiteAbs = std::abs(white);
            const float clashHit = whiteAbs > (0.68f - 0.18f * density) ? whiteAbs : 0.0f;
            ch.rattleClash = std::max(ch.rattleClash, clashHit);
            const float rattleEnv = swell * (0.30f + 0.48f * bounceA * bounceB + 0.58f * ch.rattleClash);

            const float jingleExcite = (white * rattleEnv * 0.11f) * modalNoiseScale_;
            float jingleSum = 0.0f;
            for (size_t modeIdx = 0; modeIdx < 10; ++modeIdx) {
                const bool coreBand = modeIdx >= 2 && modeIdx <= 7;
                const float bandWeight = coreBand ? 1.25f : 0.78f;
                const float polarity = (modeIdx % 2 == 0) ? 1.0f : -1.0f;
                jingleSum += polarity * bandWeight
                    * stepSvf(jingleExcite, ch.bronzeModes[modeIdx], bronzeModeCoeffs_[channelIdx][modeIdx]).resonator;
            }
            const float sheenBp = stepSvf(white, ch.modelBp, modelBpCoeffs_).bandpass;
            const float sheenHp = stepSvf(white, ch.modelHp, modelHpCoeffs_).highpass;
            return jingleSum * 0.52f + (sheenBp * 0.74f + sheenHp * 0.34f) * rattleEnv;
        }
        case NoiseType::CabasaShaker: {
            ch.beadRise *= beadRiseMul_;
            const float linearRise = 1.0f - ch.beadRise;
            const float convexAccel = linearRise * linearRise;
            const float threshold = 0.56f - 0.28f * density;
            const float whiteAbs = std::abs(white);
            const float microImpulse = white * whiteAbs;
            const float sparseBead = white * 0.16f;
            const float beadHit = whiteAbs > threshold ? microImpulse : sparseBead;
            ch.beadClick = ch.beadClick * beadClickMul_ + beadHit * 0.74f;

            const float beadModalIn = ch.beadClick * 0.15f * modalNoiseScale_;
            float beadCylinder = 0.0f;
            for (size_t modeIdx = 0; modeIdx < 4; ++modeIdx) {
                beadCylinder += stepSvf(
                    beadModalIn, ch.bronzeModes[modeIdx], bronzeModeCoeffs_[channelIdx][modeIdx]).resonator;
            }
            const float hpBeads = stepSvf(ch.beadClick, ch.modelHp, modelHpCoeffs_).highpass;
            const float bpBeads = stepSvf(hpBeads, ch.modelBp, modelBpCoeffs_).bandpass;
            return (hpBeads * 0.80f + bpBeads * 0.96f + beadCylinder * 0.30f) * (1.35f * convexAccel);
        }
    }
    return white;
}

float HatSynth::processBodyChannel(
    ChannelState& ch, int channelIdx, float shellImpulse, float transientBed, float thump) noexcept {
    if (std::abs(shellImpulse) > 1.0e-9f)
        ch.bodySettled = false;
    float modes = 0.0f;
    if (!ch.bodySettled) {
#if defined(OPENHATTER_SSE2)
        const __m128 inV = _mm_set1_ps(shellImpulse);
        const __m128 twoV = _mm_set1_ps(2.0f);
        __m128 ic1 = _mm_loadu_ps(ch.bodyIc1.data());
        __m128 ic2 = _mm_loadu_ps(ch.bodyIc2.data());
        const __m128 a1 = _mm_loadu_ps(bodyA1_[channelIdx].data());
        const __m128 a2 = _mm_loadu_ps(bodyA2_[channelIdx].data());
        const __m128 a3 = _mm_loadu_ps(bodyA3_[channelIdx].data());
        const __m128 scale = _mm_loadu_ps(bodyScale_[channelIdx].data());
        const __m128 v3 = _mm_sub_ps(inV, ic2);
        const __m128 v1 = _mm_add_ps(_mm_mul_ps(a1, ic1), _mm_mul_ps(a2, v3));
        const __m128 v2 = _mm_add_ps(ic2, _mm_add_ps(_mm_mul_ps(a2, ic1), _mm_mul_ps(a3, v3)));
        ic1 = _mm_sub_ps(_mm_mul_ps(twoV, v1), ic1);
        ic2 = _mm_sub_ps(_mm_mul_ps(twoV, v2), ic2);
        _mm_storeu_ps(ch.bodyIc1.data(), ic1);
        _mm_storeu_ps(ch.bodyIc2.data(), ic2);
        const __m128 prod = _mm_mul_ps(v1, scale);
        const __m128 shuf = _mm_shuffle_ps(prod, prod, _MM_SHUFFLE(2, 3, 0, 1));
        const __m128 sums = _mm_add_ps(prod, shuf);
        modes = _mm_cvtss_f32(_mm_add_ss(sums, _mm_movehl_ps(sums, sums)));
        if (std::abs(shellImpulse) <= 1.0e-9f) {
            const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
            const __m128 energyV = _mm_add_ps(_mm_and_ps(ic1, absMask), _mm_and_ps(ic2, absMask));
            const __m128 eShuf = _mm_shuffle_ps(energyV, energyV, _MM_SHUFFLE(2, 3, 0, 1));
            const __m128 eMax = _mm_max_ps(energyV, eShuf);
            if (_mm_cvtss_f32(_mm_max_ss(eMax, _mm_movehl_ps(eMax, eMax))) < 1.0e-8f)
                ch.bodySettled = true;
        }
#else
        float maxState = 0.0f;
        for (size_t modeIdx = 0; modeIdx < kShellModeCount; ++modeIdx) {
            const float v3 = shellImpulse - ch.bodyIc2[modeIdx];
            const float v1 = bodyA1_[channelIdx][modeIdx] * ch.bodyIc1[modeIdx]
                + bodyA2_[channelIdx][modeIdx] * v3;
            const float v2 = ch.bodyIc2[modeIdx]
                + bodyA2_[channelIdx][modeIdx] * ch.bodyIc1[modeIdx]
                + bodyA3_[channelIdx][modeIdx] * v3;
            ch.bodyIc1[modeIdx] = 2.0f * v1 - ch.bodyIc1[modeIdx];
            ch.bodyIc2[modeIdx] = 2.0f * v2 - ch.bodyIc2[modeIdx];
            modes += v1 * bodyScale_[channelIdx][modeIdx];
            maxState = std::max(maxState, std::abs(ch.bodyIc1[modeIdx]) + std::abs(ch.bodyIc2[modeIdx]));
        }
        if (std::abs(shellImpulse) <= 1.0e-9f && maxState < 1.0e-8f)
            ch.bodySettled = true;
#endif
    }
    ch.bodySubHp += bodySubAlpha_ * (transientBed - ch.bodySubHp);
    const float chest = transientBed - ch.bodySubHp;
    ch.bodyWarmLp += bodyWarmAlpha_ * (chest - ch.bodyWarmLp);
    return modes * 1.45f + ch.bodyWarmLp * 0.42f + thump * 0.22f;
}

float HatSynth::generateNoiseSample(NoiseType type) noexcept {
    HatSynthSettings singleSettings;
    singleSettings.noiseType = type;
    return generateHissChannel(channels_[0], 0, 0.0f, singleSettings);
}

float HatSynth::generateChickSample(ChickType type, float freqHz, int ageSamples, float level) noexcept {
    if (ageSamples < 0) return 0.0f;
    const float t = static_cast<float>(ageSamples) / static_cast<float>(sampleRate_);
    // Fade each partial across the top tenth of the band before it can fold back.
    // Above 48 kHz, use the 48 kHz band, so a high note sounds the same at every rate.
    const float sampleRate = static_cast<float>(std::min(sampleRate_, 48000.0));
    const auto bandGain = [sampleRate](float hz) {
        return std::clamp((0.5f - hz / sampleRate) * 20.0f, 0.0f, 1.0f);
    };
    const auto partial = [&](float ratio) {
        const float hz = freqHz * ratio;
        const float gain = bandGain(hz);
        return gain > 0.0f ? gain * fastSin2Pi(hz * t) : 0.0f;
    };
    switch (type) {
        case ChickType::CrispStick: {
            if (t > 0.008f) return 0.0f;
            const float env = fastExpNeg(t * (1.0f / 0.0014f));
            // The broadband spike has to be gone before 0.2 ms; the tone is the stick.
            const float click = std::max(0.0f, 1.0f - t * 7200.0f);
            return (click * 0.42f
                + (partial(1.0f) * 0.52f + partial(1.51f) * 0.30f + partial(2.29f) * 0.16f + partial(3.17f) * 0.08f) * env)
                * level;
        }
        case ChickType::PedalFoot: {
            if (t > 0.020f) return 0.0f;
            const float env = fastExpNeg(t * (1.0f / 0.0036f));
            return (partial(0.47f) * 0.62f + partial(0.81f) * 0.42f + partial(1.23f) * 0.26f + partial(1.84f) * 0.12f)
                * env * level * 1.15f;
        }
        case ChickType::LaserTick: {
            if (t > 0.010f) return 0.0f;
            constexpr float sweepTime = 0.0015f;
            const float env = fastExpNeg(t * (1.0f / sweepTime));
            const float gain = bandGain(freqHz * (1.0f + 2.8f * env));
            if (gain <= 0.0f) return 0.0f;
            // Integrate the exponential frequency sweep to keep its pitch above the landing note.
            const float cycles = freqHz * (t + 2.8f * sweepTime * (1.0f - env));
            return fastSin2Pi(cycles) * gain * env * level * 1.25f;
        }
    }
    return 0.0f;
}

float HatSynth::getEnvelopeProgress() const noexcept {
    if (!isPlaying_ || totalDurationSamples_ <= 0) return 1.0f;
    return std::clamp(static_cast<float>(totalSamplesPlayed_) / static_cast<float>(totalDurationSamples_), 0.0f, 1.0f);
}

StereoFrame HatSynth::processSample(const HatSynthSettings& settings) noexcept {
    return processSampleLayers(settings).output;
}

void HatSynth::choke() noexcept {
    if (!isPlaying_ || chokeStartSample_ >= 0)
        return;
    chokeStartSample_ = totalSamplesPlayed_;
    chokeFadeSamples_ = std::max(1, static_cast<int>(sampleRate_ * 0.005));
}

namespace {

[[nodiscard]] float oneShotAmplitudeEnvelope(int currentSample, int dryDurationSamples, double sampleRate,
                                            const HatSynthSettings& settings) noexcept {
    const float dryDuration = static_cast<float>(dryDurationSamples);
    const float sr = static_cast<float>(sampleRate);
    const float attackSamples = std::clamp(settings.ampAttackMs, 0.05f, 20.0f) * 0.001f * sr;
    const float releaseSamples = std::clamp(settings.ampReleaseMs, 5.0f, kOneShotMaxReleaseMs) * 0.001f * sr;
    const float safeAttack = std::min(attackSamples, dryDuration * 0.30f);
    const float safeRelease = std::min(releaseSamples, dryDuration * 0.35f);
    const float decaySamples = std::clamp(settings.ampDecayMs, 1.0f, 600.0f) * 0.001f * sr;
    const float safeDecay = std::min(decaySamples, std::max(0.0f, dryDuration - safeAttack - safeRelease));
    const float sustain = std::clamp(settings.ampSustain, 0.0f, 1.0f);
    const float releaseStart = std::max(safeAttack + safeDecay, dryDuration - safeRelease);
    const float pos = static_cast<float>(currentSample);

    if (pos < safeAttack) {
        return pos / std::max(1.0f, safeAttack);
    }
    if (pos < safeAttack + safeDecay) {
        const float phase = (pos - safeAttack) / std::max(1.0f, safeDecay);
        return 1.0f + (sustain - 1.0f) * phase;
    }
    if (pos < releaseStart) {
        return sustain;
    }
    return sustain * std::max(0.0f, dryDuration - pos) / std::max(1.0f, dryDuration - releaseStart);
}

} // namespace

HatSynthLayers HatSynth::processSampleLayers(const HatSynthSettings& settings, bool cachesReady) noexcept {
    if (!isPlaying_) return {};

    const int currentSample = totalSamplesPlayed_++;
    if (totalSamplesPlayed_ >= totalDurationSamples_) {
        isPlaying_ = false;
        return {};
    }

    // Once a one-shot hat's dry duration ends, oneShotAmplitudeEnvelope is strictly 0;
    // skip the entire dry synthesis chain and only ring out the gated reverb tank.
    if (!fullAdsrActive_ && currentSample >= dryDurationSamples_) {
        HatSynthLayers layers{};
        if (settings.reverbMix > 0.001f) {
            const auto reverbOut = reverb_.process(0.0f, 0.0f, settings.reverbSize, settings.reverbDecayMs,
                                                   settings.reverbDamp, settings.reverbGateMs, sampleRate_);
            layers.reverb = { reverbOut.left * settings.reverbMix, reverbOut.right * settings.reverbMix };
            layers.output = layers.reverb;
        }
        if (chokeStartSample_ >= 0) {
            const int chokeAge = currentSample - chokeStartSample_;
            const float chokeGain = std::clamp(
                1.0f - static_cast<float>(chokeAge) / static_cast<float>(chokeFadeSamples_), 0.0f, 1.0f);
            layers.reverb.left *= chokeGain;
            layers.reverb.right *= chokeGain;
            layers.output = layers.reverb;
            if (chokeAge >= chokeFadeSamples_) {
                isPlaying_ = false;
                reverb_.reset();
                chokeStartSample_ = -1;
                return {};
            }
        }
        return layers;
    }

    if (!cachesReady)
        updateFilterCaches(settings);

    std::array<float, 2> preChickGain{};
    std::array<float, 2> preChickTick{};
    std::array<float, 2> bounceImpulses{};
    const float decayScale = std::clamp(settings.decayScale, 0.25f, 2.0f);
    const float sr = static_cast<float>(sampleRate_);
    const float burstDecaySamples = std::max(1.0f, settings.preChickDecayMs * decayScale * 0.001f * sr);
    const float maxBurstAge = burstDecaySamples * 4.0f;
    const float mainAge = static_cast<float>(currentSample - mainHitSample_);
    const float trackedPitch = cachedTrackedPitch_;

    if (static_cast<float>(currentSample - maxBurstSampleOffset_) < maxBurstAge) {
        const float invBurstDecay = 1.0f / burstDecaySamples;
        const float chickFreq = settings.chickFreqHz * midiPitchRatio_;
        for (int i = 0; i < preChickCount_; ++i) {
            const int age = currentSample - burstStartSamples_[i];
            if (age < 0 || static_cast<float>(age) >= maxBurstAge) continue;
            const float amp = burstAmplitudes_[i];
            const float envelope = fastExpNeg(static_cast<float>(age) * invBurstDecay) * amp;
            const float gainL = burstGainL_[i];
            const float gainR = burstGainR_[i];
            preChickGain[0] += envelope * gainL;
            preChickGain[1] += envelope * gainR;
            if (age == 0) {
                const float bounceStrike = amp * 0.35f;
                bounceImpulses[0] += bounceStrike * gainL;
                bounceImpulses[1] += bounceStrike * gainR;
            }
            const float tick = generateChickSample(settings.chickType, chickFreq, age, amp * 0.55f);
            preChickTick[0] += tick * gainL;
            preChickTick[1] += tick * gainR;
        }
    }

    float noiseEnvelope = 0.0f;
    float bodyEnvelope = 0.0f;
    float chick = 0.0f;
    float chestThump = 0.0f;
    const float bodyMix = std::clamp(settings.bodyLevel, 0.0f, 1.0f);
    const float riserBlend = std::clamp((settings.noiseAttackMs - 40.0f) / 50.0f, 0.0f, 1.0f);
    if (mainAge >= 0.0f) {
        const auto evalCachedTailEnv = [&](float holdEnd, float invDecay, float invExpTau, float curve) noexcept {
            if (mainAge < noiseAttackSamples_ && noiseAttackSamples_ > 0.0f) {
                const float u = mainAge * invNoiseAttackSamples_;
                const float cosEnv = 0.5f - 0.5f * fastSin2Pi(0.5f * u + 0.25f);
                if (riserBlend <= 0.0f) return cosEnv;
                const float convexExp = 2.0f + 1.15f * std::max(0.0f, -std::clamp(curve, -1.0f, 1.0f));
                const float riserEnv = std::pow(std::clamp(u, 0.0f, 1.0f), convexExp);
                return cosEnv + riserBlend * (riserEnv - cosEnv);
            }
            if (mainAge < holdEnd) {
                return 1.0f;
            }
            const float decayAge = mainAge - holdEnd;
            const float progress = std::clamp(decayAge * invDecay, 0.0f, 1.0f);
            const float linearEnv = 1.0f - progress;
            const float endFade = progress > 0.92f ? std::max(0.0f, (1.0f - progress) * 12.5f) : 1.0f;
            const float expEnv = fastExpNeg(decayAge * invExpTau) * endFade;
            const float clampedCurve = std::clamp(curve, -1.0f, 1.0f);
            if (clampedCurve < 0.0f) {
                return (1.0f + clampedCurve) * linearEnv - clampedCurve * expEnv;
            }
            return (1.0f - clampedCurve) * linearEnv + clampedCurve * std::sqrt(std::max(0.0f, linearEnv));
        };
        noiseEnvelope = fullAdsrActive_
            ? 1.0f
            : evalCachedTailEnv(noiseHoldEndSamples_, invNoiseDecaySamples_, invNoiseExpTau_, settings.noiseCurve);
        if (bodyMix > 0.001f) {
            bodyEnvelope = fullAdsrActive_
                ? 1.0f
                : evalCachedTailEnv(bodyHoldEndSamples_, invBodyDecaySamples_, invBodyExpTau_, -0.35f);
        }
        if (settings.chickLevel > 0.0f) {
            const float startChick = (1.0f - riserBlend) > 0.001f
                ? generateChickSample(settings.chickType, settings.chickFreqHz * midiPitchRatio_,
                                      static_cast<int>(mainAge), settings.chickLevel * (1.0f - riserBlend))
                : 0.0f;
            const int crestAge = static_cast<int>(mainAge - noiseAttackSamples_);
            const float crestChick = (riserBlend > 0.001f && crestAge >= 0)
                ? generateChickSample(settings.chickType, settings.chickFreqHz * midiPitchRatio_,
                                      crestAge, settings.chickLevel * riserBlend * 0.85f)
                : 0.0f;
            chick = startChick + crestChick;
        }
        const float crestOffsetAge = riserBlend > 0.5f ? std::max(0.0f, mainAge - noiseAttackSamples_) : mainAge;
        const float thumpTime = crestOffsetAge / sr;
        if (thumpTime < 0.009f && bodyMix > 0.001f && (riserBlend <= 0.5f || mainAge >= noiseAttackSamples_)) {
            const float thumpEnv = fastExpNeg(thumpTime * (1.0f / 0.0024f));
            const float thumpHz = (740.0f + 640.0f * std::clamp(settings.bodyTone, 0.0f, 1.0f)) * trackedPitch;
            chestThump = fastSin2Pi(advancePhase(chestPhase_, thumpHz, sampleRate_)) * thumpEnv;
        }
    }

    const float strikeAge = riserBlend > 0.5f ? (mainAge - noiseAttackSamples_) : mainAge;
    const float attackEnvelope = (strikeAge >= 0.0f && strikeAge < sr * 0.025f)
        ? fastExpNeg(strikeAge / std::max(1.0f, sr * 0.0018f))
        : 0.0f;
    const int crestSample = mainHitSample_ + static_cast<int>(std::lround(noiseAttackSamples_));
    const float mainStrike = (currentSample == mainHitSample_ ? (1.0f - riserBlend) : 0.0f)
        + (riserBlend > 0.001f && currentSample == crestSample ? riserBlend : 0.0f);
    const float attackLevel = std::clamp(settings.chickLevel, 0.0f, 1.0f) * 1.15f;
    const float hissColor = std::clamp(settings.hissColor, -1.0f, 1.0f);
    const float tiltCoeff = tiltCoeff_;
    const float drive = std::clamp(settings.hissDrive, 0.0f, 1.0f);
    if (drive != lastHissDrive_) {
        lastHissDrive_ = drive;
        cachedDriveGain_ = 1.0f + 2.35f * drive;
        cachedDriveNorm_ = 1.0f / std::tanh(cachedDriveGain_);
    }
    const float driveGain = cachedDriveGain_;
    const float driveNorm = cachedDriveNorm_;
    const float shakerGrain = std::clamp(settings.shakerGrain, 0.0f, 1.0f);
    const float hissDensity = std::clamp(settings.hissDensity, 0.0f, 1.0f);
    const float twoPiOverSr = (2.0f * pi()) / sr;
    const float maxDarkCut = sr * 0.45f;

    const float rawShadeNow = std::clamp(channels_[0].shade, 0.0f, 1.0f);
    float shadeNow = rawShadeNow;
    float riserModalFeed = 0.0f;
    if (riserBlend > 0.001f && mainAge >= 0.0f && noiseAttackSamples_ > 0.0f) {
        if (mainAge < noiseAttackSamples_) {
            const float u = std::clamp(mainAge * invNoiseAttackSamples_, 0.0f, 1.0f);
            const float upwardShade = 0.16f + 0.84f * u * u;
            shadeNow = rawShadeNow + riserBlend * (upwardShade - rawShadeNow);
            riserModalFeed = riserBlend * (0.012f + 0.048f * u * u) * modalNoiseScale_;
        } else {
            shadeNow = rawShadeNow + riserBlend * (1.0f - rawShadeNow)
                * fastExpNeg((mainAge - noiseAttackSamples_) / std::max(1.0f, sr * 0.18f));
        }
    }
    const float sharedDarkCutoff = std::min(1700.0f + 16000.0f * shadeNow, maxDarkCut);
    const float sharedDarkAlpha = 1.0f - fastExpNeg(sharedDarkCutoff * twoPiOverSr);

    std::array<float, 2> noiseSwellPair{};
    std::array<float, 2> stickNoisePair{};
    std::array<float, 2> strikeExcitePair{};
    std::array<float, 2> airPair{};
    std::array<float, 2> unscaledChickPair{};

    for (size_t chIdx = 0; chIdx < 2; ++chIdx) {
        auto& ch = channels_[chIdx];
        float stickNoise = nextRandom64(ch.prng) * noiseScale_;
        ch.stickHp += stickHpAlpha_ * (stickNoise - ch.stickHp);
        stickNoise -= ch.stickHp;
        ch.stickLp += stickLpAlpha_ * (stickNoise - ch.stickLp);
        stickNoise = ch.stickLp;
        stickNoisePair[chIdx] = stickNoise;
        const float strikeExcite = mainStrike + bounceImpulses[chIdx] * (1.0f - riserBlend)
            + stickNoise * (attackEnvelope * 0.055f * modalNoiseScale_ + riserModalFeed);
        strikeExcitePair[chIdx] = strikeExcite;
        const float rawTone = generateHissChannel(ch, static_cast<int>(chIdx), strikeExcite, settings);
        ch.shadeLp += sharedDarkAlpha * (rawTone - ch.shadeLp);
        noiseSwellPair[chIdx] = ch.shadeLp * (preChickGain[chIdx] * 0.28f + noiseEnvelope * settings.noiseLevel);
    }

    std::array<float, 2> filteredAirPair{};
#if defined(OPENHATTER_SSE2)
    {
        __m128 airV = load2f(noiseSwellPair);
        airV = stepSvfHp2(airV, airIc1_[0], airIc2_[0], nh1Coeffs_);
        airV = stepSvfHp2(airV, airIc1_[1], airIc2_[1], nh2Coeffs_);
        airV = stepSvfLp2(airV, airIc1_[2], airIc2_[2], nl1Coeffs_);
        airV = stepSvfLp2(airV, airIc1_[3], airIc2_[3], nl2Coeffs_);
        store2f(filteredAirPair, airV);
    }
#else
    for (size_t chIdx = 0; chIdx < 2; ++chIdx) {
        auto& ch = channels_[chIdx];
        float air = stepSvf(noiseSwellPair[chIdx], ch.hpf1, nh1Coeffs_).highpass;
        air = stepSvf(air, ch.hpf2, nh2Coeffs_).highpass;
        air = stepSvf(air, ch.lpf1, nl1Coeffs_).lowpass;
        filteredAirPair[chIdx] = stepSvf(air, ch.lpf2, nl2Coeffs_).lowpass;
    }
#endif

    std::array<float, 2> postGrainAirPair{};
    for (size_t chIdx = 0; chIdx < 2; ++chIdx) {
        auto& ch = channels_[chIdx];
        float air = filteredAirPair[chIdx];
        const float tiltV = (air - ch.tiltLp) * tiltCoeff;
        const float tiltLow = tiltV + ch.tiltLp;
        ch.tiltLp = tiltLow + tiltV;
        const float airHigh = air - tiltLow;
        air = hissColor >= 0.0f
            ? air + airHigh * (0.45f * hissColor)
            : airHigh * (1.0f + 0.45f * hissColor) + tiltLow * (1.0f - 0.35f * hissColor);

        air = ch.diffusers[1].process(ch.diffusers[0].process(air));

        if (shakerGrain > 0.001f) {
            const float stereoSpread = chIdx == 0 ? 0.92f : 1.08f;
            const float baseRateHz = (28.0f + 68.0f * shakerGrain + 19.0f * hissDensity) * stereoSpread;
            const float jitterScale = std::clamp(ch.grainPhaseB, 0.65f, 1.45f);
            ch.grainPhaseA += (baseRateHz * jitterScale) / sr;
            if (ch.grainPhaseA >= 1.0f) {
                ch.grainPhaseA -= std::floor(ch.grainPhaseA);
                const float ampRand = 0.5f * (nextRandom64(ch.grainPrng) + 1.0f);
                const float rateRand = 0.5f * (nextRandom64(ch.grainPrng) + 1.0f);
                ch.grainEnv = std::max(ch.grainEnv, 0.45f + 0.75f * ampRand);
                ch.grainPhaseB = 0.68f + 0.68f * rateRand;
            }
            ch.grainEnv *= grainEnvMul_;
            const float ripple = 0.5f - 0.5f * fastSin2Pi(ch.grainPhaseA + 0.25f);
            const float grainShape = std::clamp(0.32f * ripple + 0.92f * ch.grainEnv, 0.0f, 1.50f);
            air *= (1.0f - 0.90f * shakerGrain) + (1.22f * shakerGrain) * grainShape;
        }
        postGrainAirPair[chIdx] = air;
    }

    std::array<float, 2> shapedAirPair = postGrainAirPair;
    if (drive > 0.001f) {
#if defined(OPENHATTER_SSE2)
        const __m128 airV = load2f(postGrainAirPair);
        const __m128 airLowV = stepSvfLp2(airV, sizzleSplitIc1_, sizzleSplitIc2_, sizzleSplitCoeffs_);
        std::array<float, 2> airLowPair{};
        std::array<float, 2> sizzleDrivePair{};
        store2f(airLowPair, airLowV);
        store2f(sizzleDrivePair, _mm_mul_ps(_mm_sub_ps(airV, airLowV), _mm_set1_ps(driveGain)));
        std::array<float, 2> shapedSizzlePair{
            channels_[0].sizzleAdaa.process(sizzleDrivePair[0], sizzleSpan_) * driveNorm,
            channels_[1].sizzleAdaa.process(sizzleDrivePair[1], sizzleSpan_) * driveNorm
        };
        const __m128 drivenV = stepSvfHp2(load2f(shapedSizzlePair), sizzlePostIc1_, sizzlePostIc2_, sizzlePostCoeffs_);
        store2f(shapedAirPair, _mm_add_ps(airLowV, drivenV));
#else
        for (size_t chIdx = 0; chIdx < 2; ++chIdx) {
            auto& ch = channels_[chIdx];
            const float air = postGrainAirPair[chIdx];
            const float airLow = stepSvf(air, ch.sizzleSplit, sizzleSplitCoeffs_).lowpass;
            const float sizzle = air - airLow;
            const float shaped = ch.sizzleAdaa.process(sizzle * driveGain, sizzleSpan_) * driveNorm;
            const float drivenSizzle = stepSvf(shaped, ch.sizzlePostHp, sizzlePostCoeffs_).highpass;
            shapedAirPair[chIdx] = airLow + drivenSizzle;
        }
#endif
    }

    for (size_t chIdx = 0; chIdx < 2; ++chIdx) {
        auto& ch = channels_[chIdx];
        const float stickNoise = stickNoisePair[chIdx];
        float bronzeBody = 0.0f;
        if (bodyMix > 0.001f) {
            const bool bodyExciteZero = bodyEnvelope <= 0.0f && attackEnvelope <= 0.0f && preChickGain[chIdx] <= 0.0f
                && strikeExcitePair[chIdx] == 0.0f;
            if (!bodyExciteZero || !ch.bodySettled || (std::abs(ch.bodySubHp) + std::abs(ch.bodyWarmLp) >= 1.0e-7f)) {
                const float warmPink = (ch.pinkB0 + ch.pinkB1) * 0.35f;
                const float shellStrike = strikeExcitePair[chIdx] * 0.72f
                    + warmPink * bodyEnvelope * 0.004f * modalNoiseScale_;
                const float transientBed = (warmPink + stickNoise * 0.45f)
                    * (attackEnvelope * 0.85f + preChickGain[chIdx] * 0.25f);
                const float thump = bodyEnvelope > 0.0f ? chestThump : 0.0f;
                bronzeBody = processBodyChannel(ch, static_cast<int>(chIdx), shellStrike, transientBed, thump) * bodyMix;
            }
        }

        airPair[chIdx] = dcBlock(shapedAirPair[chIdx] + bronzeBody, ch.dcX, ch.dcY);
        unscaledChickPair[chIdx] = chick + preChickTick[chIdx] + stickNoise * attackEnvelope * attackLevel;
    }

    if (settings.noiseStereoWidth != 1.0f) {
        const float mid = (airPair[0] + airPair[1]) * 0.5f;
        const float side = (airPair[0] - airPair[1]) * 0.5f * settings.noiseStereoWidth;
        airPair[0] = mid + side;
        airPair[1] = mid - side;
    }

    const float clampedVelCurve = std::clamp(settings.velocityCurve, 0.25f, 4.0f);
    if (clampedVelCurve != lastVelCurve_) {
        lastVelCurve_ = clampedVelCurve;
        cachedHitVelocity_ = velocity_ == 1.0f ? 1.0f : std::pow(velocity_, clampedVelCurve);
    }
    const float hitVelocity = cachedHitVelocity_;
    const float airVelocity = hitVelocity;
    const float chickVelocity = hitVelocity;
    const float reverbVelocity = hitVelocity;
    const float unscaledAirL = airPair[0];
    const float unscaledAirR = airPair[1];
    const float airL = unscaledAirL * airVelocity;
    const float airR = unscaledAirR * airVelocity;

    float amplitudeEnvelope = 0.0f;
    if (fullAdsrActive_) {
        amplitudeEnvelope = fullAdsrEnvelopeAt(currentSample, settings);
    } else {
        const float pos = static_cast<float>(currentSample);
        if (pos < ampSafeAttack_) {
            amplitudeEnvelope = pos * ampInvAttack_;
        } else if (pos < ampDecayEnd_) {
            amplitudeEnvelope = 1.0f + (ampSustain_ - 1.0f) * ((pos - ampSafeAttack_) * ampInvDecay_);
        } else if (pos < ampReleaseStart_) {
            amplitudeEnvelope = ampSustain_;
        } else {
            amplitudeEnvelope = ampSustain_
                * std::max(0.0f, static_cast<float>(dryDurationSamples_) - pos) * ampInvRelease_;
        }
    }

    const float chickL = unscaledChickPair[0] * chickVelocity;
    const float chickR = unscaledChickPair[1] * chickVelocity;
    const float reverbSendL = (unscaledAirL + unscaledChickPair[0]) * reverbVelocity * amplitudeEnvelope;
    const float reverbSendR = (unscaledAirR + unscaledChickPair[1]) * reverbVelocity * amplitudeEnvelope;
    StereoFrame reverbOut{0.0f, 0.0f};
    if (settings.reverbMix > 0.001f) {
        reverbOut = reverb_.process(reverbSendL, reverbSendR, settings.reverbSize, settings.reverbDecayMs,
                                    settings.reverbDamp, settings.reverbGateMs, sampleRate_);
    }
    const float dryMix = 1.0f - settings.reverbMix * 0.40f;
    HatSynthLayers layers {
        .air = { airL * amplitudeEnvelope * dryMix, airR * amplitudeEnvelope * dryMix },
        .chick = { chickL * amplitudeEnvelope * dryMix, chickR * amplitudeEnvelope * dryMix },
        .reverb = { reverbOut.left * settings.reverbMix,
                    reverbOut.right * settings.reverbMix }
    };
    layers.output = {
        layers.air.left + layers.chick.left + layers.reverb.left,
        layers.air.right + layers.chick.right + layers.reverb.right
    };

    if (chokeStartSample_ >= 0) {
        const int chokeAge = currentSample - chokeStartSample_;
        const float chokeGain = std::clamp(1.0f - static_cast<float>(chokeAge) / static_cast<float>(chokeFadeSamples_),
                                           0.0f, 1.0f);
        const auto applyChokeGain = [chokeGain](StereoFrame& frame) {
            frame.left *= chokeGain;
            frame.right *= chokeGain;
        };
        applyChokeGain(layers.air);
        applyChokeGain(layers.chick);
        applyChokeGain(layers.reverb);
        applyChokeGain(layers.output);
        if (chokeAge >= chokeFadeSamples_) {
            isPlaying_ = false;
            reverb_.reset();
            chokeStartSample_ = -1;
            return {};
        }
    }
    return layers;
}

void HatSynth::renderBlock(
    std::vector<float>& leftOut,
    std::vector<float>& rightOut,
    const HatSynthSettings& settings,
    float velocity) noexcept {
    trigger(settings, velocity);
    leftOut.resize(totalDurationSamples_);
    rightOut.resize(totalDurationSamples_);
    std::ranges::for_each(std::views::iota(0, totalDurationSamples_), [&](int i) {
        const auto frame = processSample(settings);
        leftOut[static_cast<size_t>(i)] = frame.left;
        rightOut[static_cast<size_t>(i)] = frame.right;
    });
}

void HatSynth::renderMidiBlock(
    std::vector<float>& leftOut,
    std::vector<float>& rightOut,
    const HatSynthSettings& settings,
    float velocity,
    int midiNoteNumber) noexcept {
    auto oneShotSettings = settings;
    oneShotSettings.fullAdsrEnabled = false;
    triggerMidi(oneShotSettings, velocity, midiNoteNumber);
    leftOut.resize(totalDurationSamples_);
    rightOut.resize(totalDurationSamples_);
    std::ranges::for_each(std::views::iota(0, totalDurationSamples_), [&](int i) {
        const auto frame = processSample(settings);
        leftOut[static_cast<size_t>(i)] = frame.left;
        rightOut[static_cast<size_t>(i)] = frame.right;
    });
}

int HatSynth::renderMidiBlock(
    std::span<float> leftOut,
    std::span<float> rightOut,
    const HatSynthSettings& settings,
    float velocity,
    int midiNoteNumber) noexcept {
    auto oneShotSettings = settings;
    oneShotSettings.fullAdsrEnabled = false;
    triggerMidi(oneShotSettings, velocity, midiNoteNumber);
    const int renderCount = std::min({ totalDurationSamples_, static_cast<int>(leftOut.size()),
                                       static_cast<int>(rightOut.size()) });
    std::ranges::for_each(std::views::iota(0, renderCount), [&](int i) {
        const auto frame = processSample(settings);
        leftOut[static_cast<size_t>(i)] = frame.left;
        rightOut[static_cast<size_t>(i)] = frame.right;
    });
    return renderCount;
}

} // namespace openhatter::core
