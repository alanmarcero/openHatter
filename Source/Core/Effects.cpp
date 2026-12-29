#include "Effects.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <ranges>

namespace openhatter::core {

namespace {

[[nodiscard]] constexpr float pi() noexcept { return std::numbers::pi_v<float>; }
[[nodiscard]] inline float dbToLin(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
[[nodiscard]] inline float linToDb(float lin) noexcept { return 20.0f * std::log10(std::max(lin, 1.0e-6f)); }
[[nodiscard]] inline float finiteOrZero(float value) noexcept { return std::isfinite(value) ? value : 0.0f; }

} // namespace

void DistortionShaper::reset() noexcept {
    oversampler_.reset();
    preEmphasisState_ = 0.0f;
    deEmphasisState_ = 0.0f;
    toneFilterState_ = 0.0f;
    exciterHpState_ = 0.0f;
    wetDelay_.fill(0.0f);
    wetWrite_ = 0;
    silentSamples_ = 64;
}

void DistortionShaper::updateCoeffs(float drive, float tone, double baseRate) noexcept {
    cachedDrive_ = drive;
    cachedTone_ = tone;
    cachedRate_ = baseRate;

    const double osRate = baseRate * 4.0;
    preGain_ = std::exp2(drive * 4.0f);
    shelfBoost_ = 1.0f + 0.85f * drive;
    invShelfBoost_ = 1.0f / shelfBoost_;

    const float pivotHz = std::min(3200.0f, static_cast<float>(baseRate * 0.42));
    const float preCoeff = std::tan(pi() * pivotHz / static_cast<float>(baseRate));
    preG_ = preCoeff / (1.0f + preCoeff);
    const float deCoeff = preCoeff * invShelfBoost_;
    deG_ = deCoeff / (1.0f + deCoeff);

    hpAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * 3200.0 / osRate));
    const float driveExcess = preGain_ - 1.0f;
    trim_ = 1.0f / std::sqrt(1.0f + 0.08f * driveExcess * driveExcess);

    tapeBias_ = 0.10f * drive;
    tapeBiasTanh_ = detail::fastTanhF(1.25f * tapeBias_);

    if (std::abs(tone) > 0.001f) {
        const float cutoff = std::min(1450.0f * std::exp2(tone * 2.8f), static_cast<float>(baseRate * 0.45));
        toneAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * pi() * cutoff / baseRate));
        tiltScale_ = tone < 0.0f ? (1.0f + tone) : (1.0f + 2.2f * tone);
    } else {
        toneAlpha_ = 0.0f;
        tiltScale_ = 1.0f;
    }

    const float lag = std::min(30.0f, static_cast<float>(4.1 * std::max(0.0, baseRate / 48000.0 - 1.0)));
    lagWhole_ = static_cast<size_t>(lag);
    lagFrac_ = lag - static_cast<float>(lagWhole_);
}

float DistortionShaper::processSample(float input, DistortionType type, float drive,
                                      float tone, double sampleRate) noexcept {
    input = finiteOrZero(input);
    drive = std::clamp(finiteOrZero(drive), 0.0f, 1.0f);
    tone = std::clamp(finiteOrZero(tone), -1.0f, 1.0f);
    if (drive < 0.001f && std::abs(tone) < 0.001f)
        return input;

    if (std::abs(input) <= 1.0e-12f) {
        if (silentSamples_ >= 64) {
            return 0.0f;
        }
        if (std::abs(preEmphasisState_) + std::abs(deEmphasisState_)
            + std::abs(toneFilterState_) + std::abs(exciterHpState_) < 1.0e-9f) {
            ++silentSamples_;
            if (silentSamples_ >= 64) {
                reset();
                return 0.0f;
            }
        }
    } else {
        silentSamples_ = 0;
    }

    const double baseRate = std::max(1000.0, sampleRate);
    if (drive != cachedDrive_ || tone != cachedTone_ || baseRate != cachedRate_)
        updateCoeffs(drive, tone, baseRate);

    // Reciprocal TPT high-shelf pair boosts upper sheen into the waveshaper and cuts HF hash after.
    const float preStep = preG_ * (input - preEmphasisState_);
    const float preLp = preStep + preEmphasisState_;
    preEmphasisState_ = preLp + preStep;
    const float preEmphasized = preLp + shelfBoost_ * (input - preLp);

    auto osSamples = oversampler_.upsample(preEmphasized);
    const float foldScale = 0.18f + 0.28f * drive;
    const float foldHighScale = 0.65f + 1.15f * drive;
    for (float& sample : osSamples) {
        const float driven = std::clamp(sample * preGain_, -12.0f, 12.0f);
        switch (type) {
            case DistortionType::Tape:
                sample = detail::fastTanhF(1.25f * (driven + tapeBias_)) - tapeBiasTanh_;
                break;
            case DistortionType::Tube: {
                const float d2 = driven * driven;
                sample = detail::fastTanhF(1.1f * driven) + (0.12f * d2 / (1.0f + d2));
                break;
            }
            case DistortionType::HardClip:
                sample = std::clamp(driven, -0.92f, 0.92f);
                break;
            case DistortionType::Wavefold: {
                exciterHpState_ += hpAlpha_ * (driven - exciterHpState_);
                const float highBand = driven - exciterHpState_;
                const float foldPhase = 0.85f * pi() * detail::fastTanhF(driven * foldScale);
                sample = 0.68f * std::sin(foldPhase) + 0.32f * detail::fastTanhF(highBand * foldHighScale);
                break;
            }
        }
    }

    const float trimmed = oversampler_.downsample(osSamples) * trim_;

    const float deStep = deG_ * (trimmed - deEmphasisState_);
    const float deLp = deStep + deEmphasisState_;
    deEmphasisState_ = deLp + deStep;
    float output = deLp + (trimmed - deLp) * invShelfBoost_;

    if (toneAlpha_ > 0.0f) {
        toneFilterState_ += toneAlpha_ * (output - toneFilterState_);
        output = toneFilterState_ + (output - toneFilterState_) * tiltScale_;
    }

    constexpr size_t kMask = 31u;
    wetDelay_[wetWrite_] = finiteOrZero(output);
    const float newer = wetDelay_[(wetWrite_ - lagWhole_) & kMask];
    const float older = wetDelay_[(wetWrite_ - lagWhole_ - 1) & kMask];
    wetWrite_ = (wetWrite_ + 1) & kMask;
    return newer + lagFrac_ * (older - newer);
}

void StereoCompressor::prepare(double sampleRate) {
    sampleRate_ = std::max(1000.0, sampleRate);
    cachedAttackMs_ = -1.0f;
    cachedReleaseMs_ = -1.0f;
    cachedMakeupDb_ = -100.0f;
    reset();
}

void StereoCompressor::reset() noexcept { envelopeDb_ = -100.0f; }

void StereoCompressor::process(float& left, float& right, const CompressorSettings& settings) noexcept {
    left = finiteOrZero(left);
    right = finiteOrZero(right);

    if (settings.attackMs != cachedAttackMs_) {
        cachedAttackMs_ = settings.attackMs;
        const float attack = std::max(0.1f, cachedAttackMs_) * 0.001f;
        attackCoeff_ = std::exp(-1.0f / (attack * static_cast<float>(sampleRate_)));
    }
    if (settings.releaseMs != cachedReleaseMs_) {
        cachedReleaseMs_ = settings.releaseMs;
        const float release = std::max(1.0f, cachedReleaseMs_) * 0.001f;
        releaseCoeff_ = std::exp(-1.0f / (release * static_cast<float>(sampleRate_)));
    }
    const float makeup = std::clamp(settings.makeupDb, 0.0f, 24.0f);
    if (makeup != cachedMakeupDb_) {
        cachedMakeupDb_ = makeup;
        makeupLin_ = dbToLin(makeup);
    }

    const float peak = std::max(std::abs(left), std::abs(right));
    const float mix = std::clamp(settings.mix, 0.0f, 1.0f);
    if (peak <= 1.0e-6f && envelopeDb_ <= -99.9f) {
        envelopeDb_ = -120.0f;
        if (peak == 0.0f)
            return;
        const float staticGain = 1.0f + (makeupLin_ - 1.0f) * mix;
        left *= staticGain;
        right *= staticGain;
        return;
    }

    const float dryL = left;
    const float dryR = right;
    const float detectorDb = linToDb(peak);
    const float coefficient = detectorDb > envelopeDb_ ? attackCoeff_ : releaseCoeff_;
    envelopeDb_ = detectorDb + coefficient * (envelopeDb_ - detectorDb);

    const float threshold = std::clamp(settings.thresholdDb, -60.0f, 0.0f);
    const float ratio = std::clamp(settings.ratio, 1.0f, 20.0f);
    constexpr float kneeDb = 6.0f;
    const float over = envelopeDb_ - threshold;
    float reductionDb = 0.0f;
    if (over > -kneeDb * 0.5f && ratio > 1.0f) {
        const float slope = 1.0f - 1.0f / ratio;
        if (over >= kneeDb * 0.5f)
            reductionDb = -slope * over;
        else {
            const float knee = over + kneeDb * 0.5f;
            reductionDb = -slope * knee * knee / (2.0f * kneeDb);
        }
    }
    const float gain = reductionDb == 0.0f ? makeupLin_ : (dbToLin(reductionDb) * makeupLin_);
    left = dryL + (dryL * gain - dryL) * mix;
    right = dryR + (dryR * gain - dryR) * mix;
}

void ThreeBandEq::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(8000.0, sampleRate);
    glideCoeff_ = 1.0f - std::exp(-1.0f / (0.020f * static_cast<float>(sampleRate_)));
    reset();
}

void ThreeBandEq::reset() noexcept {
    std::ranges::for_each(bands_, [](Band& band) {
        band.z1L = band.z2L = band.z1R = band.z2R = 0.0;
        band.b0 = 1.0;
        band.b1 = band.b2 = band.a1 = band.a2 = 0.0;
        band.lastTargetHz = -1.0f;
        band.initialized = false;
        band.settled = false;
        band.isUnity = true;
    });
}

void ThreeBandEq::updateBand(Band& band, BandType type, float minHz, float maxHz,
                             float targetHz, float targetDb) noexcept {
    const float clampedHz = std::clamp(std::isfinite(targetHz) ? targetHz : minHz,
                                       minHz, std::min(maxHz, static_cast<float>(sampleRate_ * 0.45)));
    const float clampedDb = std::clamp(std::isfinite(targetDb) ? targetDb : 0.0f, -12.0f, 12.0f);
    if (clampedHz != band.lastTargetHz) {
        band.lastTargetHz = clampedHz;
        band.lastTargetLogFreq = std::log(clampedHz);
        band.settled = false;
    }
    const float targetLogFreq = band.lastTargetLogFreq;
    if (!band.initialized) {
        band.smoothedLogFreq = targetLogFreq;
        band.smoothedDb = clampedDb;
        band.initialized = true;
        band.settled = false;
    } else if (band.settled && std::abs(clampedDb - band.smoothedDb) <= 1.0e-5f) {
        return;
    } else {
        band.settled = false;
        band.smoothedLogFreq += glideCoeff_ * (targetLogFreq - band.smoothedLogFreq);
        band.smoothedDb += glideCoeff_ * (clampedDb - band.smoothedDb);
        if (std::abs(targetLogFreq - band.smoothedLogFreq) <= 1.0e-5f
            && std::abs(clampedDb - band.smoothedDb) <= 1.0e-4f) {
            band.smoothedLogFreq = targetLogFreq;
            band.smoothedDb = clampedDb;
            band.settled = true;
        }
    }

    if (std::abs(band.smoothedDb) < 0.005f) {
        band.b0 = 1.0;
        band.b1 = band.b2 = band.a1 = band.a2 = 0.0;
        band.isUnity = true;
        return;
    }
    band.isUnity = false;

    const double freq = static_cast<double>(std::exp(band.smoothedLogFreq));
    const double omega = 2.0 * std::numbers::pi * std::clamp(freq / sampleRate_, 1.0e-5, 0.45);
    const double sn = std::sin(omega);
    const double cs = std::cos(omega);
    const double amp = std::pow(10.0, static_cast<double>(band.smoothedDb) / 40.0);

    if (type == BandType::peak) {
        const double alpha = sn / (2.0 * 0.9);
        const double invA0 = 1.0 / (1.0 + alpha / amp);
        band.b0 = (1.0 + alpha * amp) * invA0;
        band.b1 = (-2.0 * cs) * invA0;
        band.b2 = (1.0 - alpha * amp) * invA0;
        band.a1 = band.b1;
        band.a2 = (1.0 - alpha / amp) * invA0;
        return;
    }

    const double alpha = sn * (0.5 * std::numbers::sqrt2);
    const double twoRootAmpAlpha = 2.0 * std::sqrt(amp) * alpha;
    if (type == BandType::lowShelf) {
        const double invA0 = 1.0 / ((amp + 1.0) + (amp - 1.0) * cs + twoRootAmpAlpha);
        band.b0 = (amp * ((amp + 1.0) - (amp - 1.0) * cs + twoRootAmpAlpha)) * invA0;
        band.b1 = (2.0 * amp * ((amp - 1.0) - (amp + 1.0) * cs)) * invA0;
        band.b2 = (amp * ((amp + 1.0) - (amp - 1.0) * cs - twoRootAmpAlpha)) * invA0;
        band.a1 = (-2.0 * ((amp - 1.0) + (amp + 1.0) * cs)) * invA0;
        band.a2 = ((amp + 1.0) + (amp - 1.0) * cs - twoRootAmpAlpha) * invA0;
        return;
    }

    const double invA0 = 1.0 / ((amp + 1.0) - (amp - 1.0) * cs + twoRootAmpAlpha);
    band.b0 = (amp * ((amp + 1.0) + (amp - 1.0) * cs + twoRootAmpAlpha)) * invA0;
    band.b1 = (-2.0 * amp * ((amp - 1.0) + (amp + 1.0) * cs)) * invA0;
    band.b2 = (amp * ((amp + 1.0) + (amp - 1.0) * cs - twoRootAmpAlpha)) * invA0;
    band.a1 = (2.0 * ((amp - 1.0) - (amp + 1.0) * cs)) * invA0;
    band.a2 = ((amp + 1.0) - (amp - 1.0) * cs - twoRootAmpAlpha) * invA0;
}

void ThreeBandEq::filterBand(Band& band, float& left, float& right) noexcept {
    if (band.isUnity && band.z1L == 0.0 && band.z2L == 0.0 && band.z1R == 0.0 && band.z2R == 0.0)
        return;

    const double xL = static_cast<double>(left);
    const double yL = band.b0 * xL + band.z1L;
    band.z1L = band.b1 * xL - band.a1 * yL + band.z2L;
    band.z2L = band.b2 * xL - band.a2 * yL;
    left = std::isfinite(yL) ? static_cast<float>(yL) : 0.0f;

    const double xR = static_cast<double>(right);
    const double yR = band.b0 * xR + band.z1R;
    band.z1R = band.b1 * xR - band.a1 * yR + band.z2R;
    band.z2R = band.b2 * xR - band.a2 * yR;
    right = std::isfinite(yR) ? static_cast<float>(yR) : 0.0f;
}

void ThreeBandEq::process(float& left, float& right, const ThreeBandEqSettings& settings) noexcept {
    updateBand(bands_[0], BandType::lowShelf, 25.0f, 400.0f, settings.lowFreqHz, settings.lowGainDb);
    updateBand(bands_[1], BandType::peak, 200.0f, 6000.0f, settings.midFreqHz, settings.midGainDb);
    updateBand(bands_[2], BandType::highShelf, 1760.0f, 18000.0f, settings.highFreqHz, settings.highGainDb);
    filterBand(bands_[0], left, right);
    filterBand(bands_[1], left, right);
    filterBand(bands_[2], left, right);
}

void BrickwallLimiter::prepare(double sampleRate) {
    sampleRate_ = std::max(1000.0, sampleRate);
    cachedCeilingDb_ = -100.0f;
    cachedReleaseMs_ = -1.0f;
    reset();
}

void BrickwallLimiter::reset() noexcept { gain_ = 1.0f; }

void BrickwallLimiter::process(float& left, float& right, const LimiterSettings& settings) noexcept {
    left = finiteOrZero(left);
    right = finiteOrZero(right);
    if (!settings.enabled)
        return;

    const float clampedCeil = std::clamp(settings.ceilingDb, -24.0f, 0.0f);
    if (clampedCeil != cachedCeilingDb_) {
        cachedCeilingDb_ = clampedCeil;
        ceiling_ = dbToLin(clampedCeil);
    }
    const float peak = std::max(std::abs(left), std::abs(right));
    if (peak <= ceiling_ && gain_ >= 0.999999f) {
        gain_ = 1.0f;
        return;
    }

    const float requestedGain = peak > ceiling_ && peak > 1.0e-8f ? ceiling_ / peak : 1.0f;
    if (requestedGain < gain_) {
        gain_ = requestedGain;
    } else {
        if (settings.releaseMs != cachedReleaseMs_) {
            cachedReleaseMs_ = settings.releaseMs;
            const float release = std::max(1.0f, cachedReleaseMs_) * 0.001f;
            releaseCoeff_ = std::exp(-1.0f / (release * static_cast<float>(sampleRate_)));
        }
        gain_ = 1.0f + releaseCoeff_ * (gain_ - 1.0f);
    }
    left *= gain_;
    right *= gain_;
    const float postPeak = std::max(std::abs(left), std::abs(right));
    if (postPeak > ceiling_ && postPeak > 1.0e-8f) {
        const float finalGain = ceiling_ / postPeak;
        left *= finalGain;
        right *= finalGain;
    }
}

bool shouldTriggerReverse(ReverseSyncMode mode, bool manualCue,
                          double ppqPosition, double beatsPerBar) noexcept {
    if (mode == ReverseSyncMode::Off)
        return manualCue;
    if (mode == ReverseSyncMode::Beat4Auto) {
        const double barBeats = std::max(1.0, beatsPerBar);
        const double beatInBar = std::fmod(std::max(0.0, ppqPosition), barBeats);
        return beatInBar >= barBeats - 1.0 - 0.05;
    }
    return true;
}

double reverseTargetPpq(ReverseSyncMode mode, double ppqPosition, double beatsPerBar) noexcept {
    const double barBeats = std::max(1.0, beatsPerBar);
    switch (mode) {
        case ReverseSyncMode::Beat4Auto:
            return (std::floor(ppqPosition / barBeats) + 1.0) * barBeats;
        case ReverseSyncMode::BeatEnd:
            return std::floor(ppqPosition) + 1.0;
        case ReverseSyncMode::HalfBeat:
            return (std::floor(ppqPosition * 2.0) + 1.0) / 2.0;
        case ReverseSyncMode::QuarterBeat:
            return (std::floor(ppqPosition * 4.0) + 1.0) / 4.0;
        case ReverseSyncMode::Off:
        default:
            return ppqPosition + 1.0;
    }
}

int computeSyncedReverseSamples(ReverseSyncMode mode, double ppqPosition, double bpm,
                                double beatsPerBar, double sampleRate) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0)
        return 32;
    if (mode == ReverseSyncMode::Off || !std::isfinite(bpm) || bpm <= 0.0)
        return std::max(32, static_cast<int>(sampleRate * 0.45));
    const double targetPpq = reverseTargetPpq(mode, ppqPosition, beatsPerBar);
    const double beatsUntilTarget = std::max(0.01, targetPpq - ppqPosition);
    const double secondsUntilTarget = beatsUntilTarget * (60.0 / bpm);
    return std::max(32, static_cast<int>(secondsUntilTarget * sampleRate));
}

} // namespace openhatter::core
