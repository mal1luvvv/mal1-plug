#include "MasterDsp.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace automaster
{
namespace
{
constexpr double pi = 3.14159265358979323846;
constexpr int eqInterval = 32;
constexpr double knee = 6.0;

// ASSUMPTION: Жанровые профили — воспроизводимые инженерные пресеты, не статистика чужих мастеров.
// Наклон задаётся в полосах 1/3 октавы относительно розового шума (0 дБ/октаву).
// Поп мягко ослабляет верх, EDM оставляет его светлее, Hip-Hop допускает больший перевес низа.
// Цели по громкости лежат в заданном диапазоне −16…−6 LUFS, ширина — доля RMS-компоненты Side.
constexpr std::array<Reference, 3> references {{
    { "Modern Pop", -0.75, -9.0, 10.0, 0.38 },
    { "EDM",        -0.25, -8.0,  8.0, 0.44 },
    { "Hip-Hop",    -1.25, -10.0, 11.0, 0.30 }
}};

double smoothingAmount(double milliseconds, double rate) noexcept
{
    return -std::expm1(-1000.0 / (milliseconds * rate));
}

Filter peakFilter(double frequency, double db, double rate) noexcept
{
    const auto angle = 2.0 * pi * std::min(frequency, rate * 0.45) / rate;
    // Умеренная добротность перекрывает широкие полосы без узких резонансов.
    constexpr double q = 1.05;
    const auto alpha = std::sin(angle) / (2.0 * q);
    const auto a = toGain(db * 0.5);
    const auto b1 = -2.0 * std::cos(angle);
    const auto a0 = 1.0 + alpha / a;
    return { (1.0 + alpha * a) / a0, b1 / a0, (1.0 - alpha * a) / a0,
             b1 / a0, (1.0 - alpha / a) / a0 };
}

Filter sideHighPass(double rate) noexcept
{
    // Два фильтра Баттерворта дают спад Side четвёртого порядка ниже 120 Гц.
    const auto angle = 2.0 * pi * 120.0 / rate;
    const auto cosine = std::cos(angle);
    const auto alpha = std::sin(angle) / std::sqrt(2.0);
    const auto a0 = 1.0 + alpha;
    return { (1.0 + cosine) / (2.0 * a0), -(1.0 + cosine) / a0,
             (1.0 + cosine) / (2.0 * a0), -2.0 * cosine / a0, (1.0 - alpha) / a0 };
}

double compressorReduction(double excess, double ratio) noexcept
{
    const auto slope = 1.0 - 1.0 / ratio;
    if (excess <= -knee * 0.5)
        return 0.0;
    if (excess >= knee * 0.5)
        return excess * slope;
    const auto intoKnee = excess + knee * 0.5;
    return slope * intoKnee * intoKnee / (2.0 * knee);
}

Frame crossfade(Frame dry, Frame wet, double mix) noexcept
{
    return { dry.left + mix * (wet.left - dry.left),
             dry.right + mix * (wet.right - dry.right) };
}
}

const Reference& reference(int index) noexcept
{
    return references[static_cast<std::size_t>(std::clamp(index, 0, 2))];
}

Plan makePlan(const Measurement& measured, const Reference& target) noexcept
{
    Plan plan;
    if (!measured.valid || !std::isfinite(measured.loudness) || !std::isfinite(measured.truePeak)
        || !std::isfinite(measured.crest) || !std::isfinite(measured.width)
        || !std::isfinite(measured.correlation)
        || !std::all_of(measured.spectrum.begin(), measured.spectrum.end(),
                        [](double db) { return std::isfinite(db); }))
        return plan;

    const auto strongest = *std::max_element(measured.spectrum.begin(), measured.spectrum.end());
    std::array<double, bandCount> tiltDifference {};
    std::array<double, bandCount> active {};
    std::size_t activeCount = 0;
    for (std::size_t band = 0; band < bandCount; ++band)
    {
        const auto tilt = target.tiltPerOctave * std::log2(bandFrequency(band) / 1000.0);
        tiltDifference[band] = measured.spectrum[band] - tilt;
        if (measured.spectrum[band] >= strongest - 30.0)
            active[activeCount++] = tiltDifference[band];
    }

    // Для разреженного сигнала коррекция спектрального баланса ненадёжна.
    if (activeCount >= 6)
    {
        auto middle = active.begin() + static_cast<std::ptrdiff_t>(activeCount / 2);
        std::nth_element(active.begin(), middle, active.begin() + static_cast<std::ptrdiff_t>(activeCount));
        const auto anchor = *middle;
        for (std::size_t slot = 0; slot < eqFrequencies.size(); ++slot)
        {
            double weightedDifference = 0.0, weightSum = 0.0;
            for (std::size_t band = 0; band < bandCount; ++band)
            {
                const auto distance = std::abs(std::log2(bandFrequency(band) / eqFrequencies[slot]));
                if (distance > 0.6 || measured.spectrum[band] < strongest - 30.0)
                    continue;
                const auto weight = 1.0 - distance / 0.6;
                weightedDifference += (anchor - tiltDifference[band]) * weight;
                weightSum += weight;
            }
            if (weightSum > 0.15)
            {
                const auto correction = 0.45 * weightedDifference / weightSum;
                plan.eq[slot] = std::round(std::clamp(correction, -6.0, 6.0) * 2.0) * 0.5;
            }
        }
    }

    // Даём компрессору рабочий запас, затем оцениваем потери для limiter makeup.
    plan.trim = std::clamp(-6.0 - measured.truePeak, -12.0, 0.0);
    const auto excessCrest = std::max(0.0, measured.crest - target.crest);
    plan.ratio = std::clamp(1.5 + excessCrest * 0.20, 1.5, 3.0);
    plan.threshold = std::clamp(measured.truePeak + plan.trim - excessCrest * 0.65, -48.0, 0.0);
    plan.side = measured.correlation >= 0.0 ? std::clamp(target.width - measured.width, 0.0, 0.20) : 0.0;
    plan.measuredLoudness = measured.loudness;
    plan.estimatedLoss = std::clamp(excessCrest * 0.15
                       - std::accumulate(plan.eq.begin(), plan.eq.end(), 0.0) / eqFrequencies.size(), -3.0, 5.0);
    plan.valid = true;
    return plan;
}

void Limiter::prepare(double sampleRate)
{
    const auto latency = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.005 * sampleRate)));
    detector.prepare(sampleRate);
    const auto interpolationSpan = detector.delay() * 2;
    delay.resize(latency);
    peaks.resize(latency + interpolationSpan + 3);
    attack.resize(std::max<std::size_t>(1, latency > interpolationSpan
                                            ? (latency - interpolationSpan) / 2 : 1));
    release = smoothingAmount(100.0, sampleRate);
    // ASSUMPTION: 0.35 дБ запаса учитывают интерполяцию и изменение усиления между фазами.
    ceiling = toGain(limiterCeiling - 0.35);
    reset();
}

void Limiter::reset() noexcept
{
    detector.reset();
    time = head = tail = position = attackPosition = 0;
    gain = limitingGain = 1.0;
    gainSum = static_cast<double>(attack.size());
    std::fill(attack.begin(), attack.end(), 1.0);
    std::fill(delay.begin(), delay.end(), Slot{});
}

Frame Limiter::process(Frame wet, Frame dry, double wetAmount, double engagement) noexcept
{
    if (delay.empty())
        return dry;
    const auto delayed = delay[position];
    delay[position] = { wet, dry, wetAmount, engagement };
    position = (position + 1) % delay.size();

    const auto predicted = detector.process(crossfade(dry, wet, wetAmount));
    const auto window = delay.size() + detector.delay() * 2;
    while (head != tail && time - peaks[head].time >= window)
        head = (head + 1) % peaks.size();
    while (head != tail)
    {
        const auto previous = (tail + peaks.size() - 1) % peaks.size();
        if (peaks[previous].value > predicted)
            break;
        tail = previous;
    }
    peaks[tail] = { time++, predicted };
    tail = (tail + 1) % peaks.size();

    const auto peak = peaks[head].value;
    const auto requested = peak > ceiling ? ceiling / peak : 1.0;
    gain = std::min(requested, gain + release * (1.0 - gain));
    gainSum += gain - attack[attackPosition];
    attack[attackPosition] = gain;
    attackPosition = (attackPosition + 1) % attack.size();
    const auto applied = std::clamp(gainSum / static_cast<double>(attack.size()), 0.0, 1.0);
    limitingGain = applied;
    if (delayed.engagement == 0.0)
        return delayed.dry;

    const auto output = crossfade(delayed.dry, delayed.wet, delayed.amount);
    const auto gainAfterFade = 1.0 + delayed.engagement * (applied - 1.0);
    return { output.left * gainAfterFade, output.right * gainAfterFade };
}

void MasterDsp::prepare(double sampleRate, int channelCount)
{
    rate = sampleRate;
    channels = channelCount;
    limiter.prepare(rate);
    attackCoeff = smoothingAmount(12.0, rate);
    releaseCoeff = smoothingAmount(120.0, rate);
    smoothing = smoothingAmount(20.0, rate);
    eqSmoothing = smoothingAmount(30.0, rate / eqInterval);
    reset();
}

void MasterDsp::reset() noexcept
{
    for (auto& pair : equalizer)
        pair.fill({});
    sideHighpass.fill(sideHighPass(rate));
    eqGoal.fill(0.0);
    eqCurrent.fill(0.0);
    trim = trimGoal = makeup = makeupGoal = 0.0;
    threshold = thresholdGoal = side = sideGoal = monoAmount = monoGoal = 0.0;
    ratio = ratioGoal = 1.0;
    mix = mixGoal = envelope = engagement = 0.0;
    untilRefresh = 0;
    referenceInput = meterFloor;
    targetLevel = defaultTarget;
    makeupBaseline = calibration = measuredSeconds = 0.0;
    calibrating = false;
    start = true;
    limiter.reset();
}

void MasterDsp::configure(const Plan& plan, double target, double intensity, double wet, bool bypass) noexcept
{
    const auto amount = plan.valid ? std::clamp(intensity, 0.0, 1.0) : 0.0;
    const auto oldEQ = eqGoal;
    const auto nextRatio = 1.0 + (plan.ratio - 1.0) * amount;
    const auto nextSide = plan.side * amount;
    const auto nextMix = bypass || amount == 0.0 ? 0.0 : std::clamp(wet, 0.0, 1.0);
    const auto nextBaseline = amount * std::clamp(target - plan.measuredLoudness - plan.trim
                                                 + plan.estimatedLoss, -24.0, 24.0);
    const auto nextCalibration = nextMix >= 0.999 && amount >= 0.95;
    for (std::size_t band = 0; band < eqGoal.size(); ++band)
        eqGoal[band] = std::round(plan.eq[band] * amount * 2.0) * 0.5;
    if (referenceInput != plan.measuredLoudness || targetLevel != target || eqGoal != oldEQ
        || makeupBaseline != nextBaseline || ratioGoal != nextRatio || sideGoal != nextSide
        || calibrating != nextCalibration)
        calibration = measuredSeconds = 0.0;
    referenceInput = plan.measuredLoudness;
    targetLevel = target;
    makeupBaseline = nextBaseline;
    calibrating = nextCalibration;
    trimGoal = plan.trim * amount;
    thresholdGoal = plan.threshold;
    ratioGoal = nextRatio;
    sideGoal = nextSide;
    monoGoal = amount;
    makeupGoal = makeupBaseline + calibration;
    mixGoal = nextMix;
    if (start)
    {
        trim = trimGoal; makeup = makeupGoal;
        threshold = thresholdGoal; ratio = ratioGoal;
        side = sideGoal; monoAmount = monoGoal;
        mix = mixGoal;
        engagement = mixGoal > 0.0 ? 1.0 : 0.0;
        eqCurrent = eqGoal;
        refreshEQ();
        start = false;
    }
}

void MasterDsp::updateLoudness(double inputLUFS, double outputLUFS, double seconds) noexcept
{
    const auto inputDifference = inputLUFS - referenceInput;
    if (!calibrating || std::abs(inputDifference) > 3.0
        || outputLUFS <= -70.0 || !std::isfinite(outputLUFS) || !std::isfinite(inputLUFS))
    {
        measuredSeconds = 0.0;
        return;
    }
    measuredSeconds += seconds;
    if (measuredSeconds < 3.0)
        return;

    // Учитываем изменения уровня входа, чтобы компенсация не поднимала тихие части.
    const auto error = targetLevel + inputDifference - outputLUFS;
    if (error > 0.0 && limiter.reduction() < toGain(-2.0))
        return;
    // Медленная калибровка только на материале, близком к обучающему отрывку.
    const auto step = std::clamp(error * 0.08, -0.3, 0.3) * seconds;
    calibration = std::clamp(calibration + step, -3.0, 3.0);
    makeupGoal = makeupBaseline + calibration;
}

void MasterDsp::refreshEQ() noexcept
{
    for (std::size_t band = 0; band < eqCurrent.size(); ++band)
    {
        eqCurrent[band] += eqSmoothing * (eqGoal[band] - eqCurrent[band]);
        const auto coefficients = eqFrequencies[band] < rate * 0.45
                                ? peakFilter(eqFrequencies[band], eqCurrent[band], rate) : Filter{};
        for (auto& filter : equalizer[band])
            filter.setCoefficients(coefficients);
    }
}

Frame MasterDsp::process(Frame input) noexcept
{
    if (channels == 1)
        input.right = input.left;
    trim += smoothing * (trimGoal - trim);
    makeup += smoothing * (makeupGoal - makeup);
    threshold += smoothing * (thresholdGoal - threshold);
    ratio += smoothing * (ratioGoal - ratio);
    side += smoothing * (sideGoal - side);
    monoAmount += smoothing * (monoGoal - monoAmount);
    mix += smoothing * (mixGoal - mix);
    if (std::abs(mixGoal - mix) < 1.0e-7)
        mix = mixGoal;
    const auto engagementGoal = mixGoal > 0.0 ? 1.0 : 0.0;
    engagement += smoothing * (engagementGoal - engagement);
    if (std::abs(engagementGoal - engagement) < 1.0e-7)
        engagement = engagementGoal;

    if (untilRefresh-- <= 0)
    {
        refreshEQ();
        untilRefresh = eqInterval - 1;
    }
    const auto inputGain = toGain(trim);
    Frame wet { input.left * inputGain, input.right * inputGain };
    for (auto& pair : equalizer)
    {
        wet.left = pair[0].process(wet.left);
        wet.right = pair[1].process(wet.right);
    }

    const auto peak = std::max(std::abs(wet.left), std::abs(wet.right));
    envelope += (peak > envelope ? attackCoeff : releaseCoeff) * (peak - envelope);
    const auto reduction = compressorReduction(toDecibels(envelope) - threshold, ratio);
    const auto compressed = toGain(-reduction);
    wet.left *= compressed;
    wet.right *= compressed;

    if (channels == 2)
    {
        const auto mid = (wet.left + wet.right) * 0.5;
        const auto sideInput = (wet.left - wet.right) * 0.5;
        const auto high = sideHighpass[1].process(sideHighpass[0].process(sideInput));
        const auto adjustedSide = sideInput + monoAmount * (high - sideInput) + high * side;
        wet = { mid + adjustedSide, mid - adjustedSide };
    }
    const auto limiterMakeup = toGain(makeup);
    wet.left *= limiterMakeup;
    wet.right *= limiterMakeup;
    return limiter.process(wet, input, mix, engagement);
}
}
