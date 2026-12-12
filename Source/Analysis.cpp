#include "Analysis.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace automaster
{
namespace
{
constexpr double pi = 3.14159265358979323846;
constexpr double meanSquareToLUFS = -0.691;

double energyLoudness(double energy) noexcept
{
    return energy > 0.0 ? std::max(meterFloor, meanSquareToLUFS + 10.0 * std::log10(energy))
                        : meterFloor;
}

double sinc(double x) noexcept
{
    return std::abs(x) < 1.0e-12 ? 1.0 : std::sin(pi * x) / (pi * x);
}

Filter kShelf(double rate) noexcept
{
    // Частоты и коэффициенты K-взвешивания BS.1770, пересчёт билинейным преобразованием.
    constexpr double q = 0.7071752369554196;
    const auto k = std::tan(pi * 1681.974450955533 / rate);
    const auto vh = toGain(3.999843853973347);
    const auto vb = std::pow(vh, 0.4996667741545416);
    const auto a0 = 1.0 + k / q + k * k;
    return { (vh + vb * k / q + k * k) / a0,
             2.0 * (k * k - vh) / a0,
             (vh - vb * k / q + k * k) / a0,
             2.0 * (k * k - 1.0) / a0,
             (1.0 - k / q + k * k) / a0 };
}

Filter kHighPass(double rate) noexcept
{
    constexpr double q = 0.5003270373238773;
    const auto k = std::tan(pi * 38.13547087602444 / rate);
    const auto a0 = 1.0 + k / q + k * k;
    return { 1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0,
             (1.0 - k / q + k * k) / a0 };
}
}

double Filter::process(double input) noexcept
{
    const auto output = b0 * input + z1;
    z1 = b1 * input - a1 * output + z2;
    z2 = b2 * input - a2 * output;
    return output;
}

void Filter::setCoefficients(const Filter& source) noexcept
{
    b0 = source.b0; b1 = source.b1; b2 = source.b2;
    a1 = source.a1; a2 = source.a2;
}

double toDecibels(double amplitude) noexcept
{
    return amplitude > 0.0 ? std::max(meterFloor, 20.0 * std::log10(amplitude)) : meterFloor;
}

double toGain(double decibels) noexcept
{
    return std::pow(10.0, decibels / 20.0);
}

double bandFrequency(std::size_t band) noexcept
{
    return 1000.0 * std::exp2((static_cast<double>(band) - 15.0) / 3.0);
}

void LoudnessMeter::prepare(double sampleRate, int channels) noexcept
{
    blockFrames = std::max(1, static_cast<int>(std::lround(sampleRate * 0.1)));
    channelCount = channels;
    shelf.fill(kShelf(sampleRate));
    highpass.fill(kHighPass(sampleRate));
    reset();
}

void LoudnessMeter::reset() noexcept
{
    for (auto& filter : shelf) filter.z1 = filter.z2 = 0.0;
    for (auto& filter : highpass) filter.z1 = filter.z2 = 0.0;
    recent.fill(0.0);
    position = recentCount = gatedCount = 0;
    frames = 0;
    blockEnergy = shortEnergy = 0.0;
}

void LoudnessMeter::process(Frame sample) noexcept
{
    const auto left = highpass[0].process(shelf[0].process(sample.left));
    const auto right = channelCount == 2 ? highpass[1].process(shelf[1].process(sample.right)) : 0.0;
    blockEnergy += left * left + right * right;
    if (++frames < blockFrames)
        return;

    const auto energy = blockEnergy / static_cast<double>(blockFrames);
    shortEnergy += energy - recent[position];
    recent[position] = energy;
    position = (position + 1) % recent.size();
    recentCount = std::min(recentCount + 1, recent.size());
    if (recentCount >= 4 && gatedCount < gated.size())
    {
        double sum = 0.0;
        for (std::size_t ago = 1; ago <= 4; ++ago)
            sum += recent[(position + recent.size() - ago) % recent.size()];
        gated[gatedCount++] = sum * 0.25;
    }

    frames = 0;
    blockEnergy = 0.0;
}

double LoudnessMeter::shortTerm() const noexcept
{
    return recentCount == recent.size() ? energyLoudness(shortEnergy / shortBlocks) : meterFloor;
}

double LoudnessMeter::integrated() const noexcept
{
    // BS.1770: абсолютный порог −70 LUFS, затем относительный −10 LU.
    const auto absoluteGate = std::pow(10.0, (-70.0 - meanSquareToLUFS) / 10.0);
    const auto averageAbove = [this](double gate)
    {
        double sum = 0.0;
        std::size_t count = 0;
        for (std::size_t block = 0; block < gatedCount; ++block)
            if (gated[block] > gate)
            {
                sum += gated[block];
                ++count;
            }
        return count == 0 ? 0.0 : sum / static_cast<double>(count);
    };
    const auto relativeGate = averageAbove(absoluteGate) * 0.1;
    return energyLoudness(averageAbove(std::max(absoluteGate, relativeGate)));
}

TruePeak::TruePeak() noexcept
{
    prepare(48000.0);
}

void TruePeak::prepare(double sampleRate) noexcept
{
    activeTaps = sampleRate >= 32000.0 ? maxTaps : (sampleRate >= 16000.0 ? 32 : 16);
    const auto radius = static_cast<double>(delay());
    // ASSUMPTION: 4× оценка истинного пика с оконной sinc-интерполяцией.
    // TODO: упрощение (отклонение от эталонной реализации BS.1770 требует тестовых сигналов ITU).
    for (std::size_t phase = 0; phase < kernel.size(); ++phase)
    {
        const auto fraction = static_cast<double>(phase + 1) * 0.25;
        auto& coefficients = kernel[phase];
        coefficients.fill(0.0);
        for (std::size_t tap = 0; tap < activeTaps; ++tap)
        {
            const auto distance = static_cast<double>(tap) - (radius - 1.0 + fraction);
            coefficients[tap] = sinc(distance) * (0.5 + 0.5 * std::cos(pi * distance / radius));
        }
        const auto dcGain = std::accumulate(coefficients.begin(), coefficients.end(), 0.0);
        for (auto& coefficient : coefficients)
            coefficient /= dcGain;
    }
    reset();
}

void TruePeak::reset() noexcept
{
    history.fill({});
    position = 0;
}

double TruePeak::process(Frame sample) noexcept
{
    history[position] = sample;
    const auto mask = activeTaps - 1;
    position = (position + 1) & mask;
    auto peak = std::max(std::abs(sample.left), std::abs(sample.right));
    for (const auto& coefficients : kernel)
    {
        Frame interpolated;
        for (std::size_t tap = 0; tap < activeTaps; ++tap)
        {
            const auto& input = history[(position + tap) & mask];
            interpolated.left += coefficients[tap] * input.left;
            interpolated.right += coefficients[tap] * input.right;
        }
        peak = std::max({ peak, std::abs(interpolated.left), std::abs(interpolated.right) });
    }
    return peak;
}

void Analyzer::prepare(double sampleRate, int channels) noexcept
{
    rate = sampleRate;
    dynamicsWindow = std::max(1, static_cast<int>(std::lround(0.1 * rate)));
    const auto angle = 2.0 * pi * bassCrossoverHz / rate;
    const auto cosine = std::cos(angle);
    const auto alpha = std::sin(angle) / std::sqrt(2.0);
    const auto a0 = 1.0 + alpha;
    const auto b0 = (1.0 - cosine) / (2.0 * a0);
    bassFilters.fill({ b0, 2.0 * b0, b0, -2.0 * cosine / a0, (1.0 - alpha) / a0 });
    channelCount = channels;
    loudness.prepare(rate, channels);
    truePeak.prepare(rate);
    for (std::size_t index = 0; index < fftSize; ++index)
    {
        window[index] = 0.5 - 0.5 * std::cos(2.0 * pi * static_cast<double>(index) / (fftSize - 1));
        std::size_t bits = index;
        std::size_t reverse = 0;
        for (auto size = fftSize; size > 1; size /= 2)
        {
            reverse = (reverse << 1) | (bits & 1);
            bits >>= 1;
        }
        reversed[index] = reverse;
    }
    for (std::size_t bin = 0; bin < roots.size(); ++bin)
        roots[bin] = std::polar(1.0, -2.0 * pi * static_cast<double>(bin) / fftSize);
    cancel();
}

void Analyzer::start(int durationSeconds) noexcept
{
    requested = static_cast<std::size_t>(rate * std::clamp(durationSeconds, 8, 30));
    position = captured = spectra = 0;
    peak = leftEnergy = rightEnergy = crossEnergy = 0.0;
    spectrumEnergy.fill(0.0);
    for (auto& histogram : bandHistogram)
        histogram.fill(0);
    crestHistogram.fill(0);
    levelHistogram.fill(0);
    for (auto& filter : bassFilters)
        filter.z1 = filter.z2 = 0.0;
    bassEnergy = bassSideEnergy = 0.0;
    spectralFrames = dynamicFrames = 0;
    dynamicsPosition = 0;
    windowPeak = windowEnergy = 0.0;
    loudness.reset();
    truePeak.reset();
    active = true;
}

void Analyzer::cancel() noexcept
{
    active = false;
    captured = requested = 0;
}

bool Analyzer::process(Frame input) noexcept
{
    if (!active)
        return false;
    if (channelCount == 1)
        input.right = input.left;

    loudness.process(input);
    peak = std::max(peak, truePeak.process(input));
    const auto leftPower = input.left * input.left;
    const auto rightPower = input.right * input.right;
    leftEnergy += leftPower;
    rightEnergy += rightPower;
    crossEnergy += input.left * input.right;
    // Учитываем фазу именно низа. Широкий верх не является причиной сужать бас.
    const auto lowLeft = bassFilters[0].process(input.left);
    const auto lowRight = bassFilters[1].process(input.right);
    bassEnergy += lowLeft * lowLeft + lowRight * lowRight;
    const auto lowDifference = lowLeft - lowRight;
    bassSideEnergy += 0.5 * lowDifference * lowDifference;
    windowEnergy += 0.5 * (leftPower + rightPower);
    windowPeak = std::max({ windowPeak, std::abs(input.left), std::abs(input.right) });
    if (++dynamicsPosition == dynamicsWindow)
    {
        const auto rms = std::sqrt(windowEnergy / dynamicsWindow);
        if (toDecibels(rms) > -65.0)
        {
            const auto crestBin = static_cast<std::size_t>(std::lround(
                std::clamp(toDecibels(windowPeak / rms), 0.0, 48.0)));
            ++crestHistogram[crestBin];
            const auto peakBin = std::lround(std::clamp(toDecibels(windowPeak), -80.0, 24.0)) + 80;
            ++levelHistogram[static_cast<std::size_t>(peakBin)];
            ++dynamicFrames;
        }
        dynamicsPosition = 0;
        windowPeak = windowEnergy = 0.0;
    }
    samples[position] = input;
    position = (position + 1) % fftSize;
    ++captured;
    if (captured >= fftSize && captured % (fftSize / 2) == 0)
        spectrumFrame();
    return captured == requested;
}

Measurement Analyzer::finish() noexcept
{
    active = false;
    Measurement result;
    result.spectrum.fill(meterFloor);
    if (captured == 0)
        return result;

    for (std::size_t frame = 0; frame < truePeak.delay(); ++frame)
        peak = std::max(peak, truePeak.process({}));
    result.loudness = loudness.integrated();
    result.truePeak = toDecibels(peak);
    const auto energy = leftEnergy + rightEnergy;
    if (energy > 0.0)
    {
        const auto rms = std::sqrt(energy / (2.0 * static_cast<double>(captured)));
        result.crest = std::max(0.0, toDecibels(peak / rms));
        result.width = std::sqrt(std::clamp((energy - 2.0 * crossEnergy) / (2.0 * energy), 0.0, 1.0));
    }
    if (leftEnergy > 0.0 && rightEnergy > 0.0)
        result.correlation = std::clamp(crossEnergy / std::sqrt(leftEnergy * rightEnergy), -1.0, 1.0);
    if (spectra != 0)
        for (std::size_t band = 0; band < bandCount; ++band)
        {
            const auto power = spectrumEnergy[band] / static_cast<double>(spectra);
            if (power > 0.0)
                result.spectrum[band] = std::max(meterFloor, 10.0 * std::log10(power));
        }
    const auto percentile = [](const auto& histogram, std::uint32_t count, unsigned percent)
    {
        const auto rank = (count * percent + 99) / 100;
        std::uint32_t cumulative = 0;
        for (std::size_t bin = 0; bin < histogram.size(); ++bin)
        {
            cumulative += histogram[bin];
            if (cumulative >= rank)
                return static_cast<double>(bin);
        }
        return static_cast<double>(histogram.size() - 1);
    };
    result.beat.spectralFrames = spectralFrames;
    result.beat.dynamicFrames = dynamicFrames;
    if (spectralFrames > 0)
        for (std::size_t band = 0; band < bandCount; ++band)
            result.beat.typicalSpectrum[band] = percentile(bandHistogram[band], spectralFrames, 50) - 72.0;
    if (dynamicFrames > 0)
    {
        result.beat.crest50 = percentile(crestHistogram, dynamicFrames, 50);
        result.beat.crest90 = percentile(crestHistogram, dynamicFrames, 90);
        result.beat.peak90 = percentile(levelHistogram, dynamicFrames, 90) - 80.0;
    }
    if (energy > 0.0 && dynamicFrames >= 8)
    {
        result.beat.bassEnergyShare = std::clamp(bassEnergy / energy, 0.0, 1.0);
        if (bassEnergy > 0.0)
            result.beat.bassSideShare = std::clamp(bassSideEnergy / bassEnergy, 0.0, 1.0);
        result.beat.chainFeaturesValid = true;
    }
    result.valid = result.loudness > -70.0 && spectra != 0;
    return result;
}

double Analyzer::progress() const noexcept
{
    return requested > 0 ? static_cast<double>(captured) / static_cast<double>(requested) : 0.0;
}

void Analyzer::transform(FftBuffer& data) noexcept
{
    for (std::size_t length = 2; length <= fftSize; length *= 2)
        for (std::size_t offset = 0; offset < fftSize; offset += length)
            for (std::size_t index = 0; index < length / 2; ++index)
            {
                const auto a = data[offset + index];
                const auto b = roots[index * (fftSize / length)] * data[offset + index + length / 2];
                data[offset + index] = a + b;
                data[offset + index + length / 2] = a - b;
            }
}

void Analyzer::spectrumFrame() noexcept
{
    for (std::size_t index = 0; index < fftSize; ++index)
    {
        const auto input = samples[(position + index) % fftSize];
        leftFFT[reversed[index]] = input.left * window[index];
        rightFFT[reversed[index]] = input.right * window[index];
    }
    transform(leftFFT);
    transform(rightFFT);
    const auto hzPerBin = rate / fftSize;
    const auto halfBand = std::exp2(1.0 / 6.0);
    std::array<double, bandCount> frameEnergy {};
    // Суммируем мощности каналов, поэтому противофазный сигнал виден в спектре.
    for (std::size_t band = 0; band < bandCount; ++band)
    {
        const auto low = bandFrequency(band) / (halfBand * hzPerBin);
        const auto high = bandFrequency(band) * halfBand / hzPerBin;
        const auto first = std::max(1, static_cast<int>(std::floor(low - 0.5)));
        const auto last = std::min(static_cast<int>(fftSize / 2) - 1,
                                   static_cast<int>(std::ceil(high + 0.5)));
        for (int bin = first; bin <= last; ++bin)
        {
            const auto weight = std::max(0.0, std::min(high, bin + 0.5) - std::max(low, bin - 0.5));
            const auto index = static_cast<std::size_t>(bin);
            frameEnergy[band] += weight * (std::norm(leftFFT[index]) + std::norm(rightFFT[index]))
                               / (static_cast<double>(fftSize) * static_cast<double>(fftSize));
        }
        spectrumEnergy[band] += frameEnergy[band];
    }
    // Нормируем каждый активный кадр отдельно: единичный громкий удар не задаёт тональный баланс.
    const auto framePeak = *std::max_element(frameEnergy.begin(), frameEnergy.end());
    if (framePeak > 1.0e-9)
    {
        ++spectralFrames;
        for (std::size_t band = 0; band < bandCount; ++band)
        {
            const auto relative = 10.0 * std::log10(std::max(frameEnergy[band] / framePeak, 1.0e-8));
            const auto bin = static_cast<std::size_t>(std::lround(std::clamp(relative, -72.0, 0.0))) + 72;
            ++bandHistogram[band][bin];
        }
    }
    ++spectra;
}
}
