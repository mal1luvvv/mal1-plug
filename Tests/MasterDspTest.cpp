#include "MasterDsp.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <vector>

namespace
{
using namespace automaster;
constexpr double pi = 3.14159265358979323846;

void check(bool passed, const char* name)
{
    if (!passed)
    {
        std::cerr << "FAIL " << name << '\n';
        std::exit(1);
    }
    std::cout << "PASS " << name << '\n';
}

bool near(double actual, double expected, double tolerance)
{
    if (std::abs(actual - expected) <= tolerance)
        return true;
    std::cerr << "Expected " << expected << " +/- " << tolerance << ", got " << actual << '\n';
    return false;
}

double independentPeak(const std::vector<Frame>& signal)
{
    // Отдельное ядро с окном Блэкмана и 64 отводами для оценки межсэмпловых пиков.
    constexpr int half = 32;
    auto peak = 0.0;
    for (const auto& frame : signal)
        peak = std::max({ peak, std::abs(frame.left), std::abs(frame.right) });
    for (int phase = 1; phase <= 3; ++phase)
    {
        std::array<double, half * 2> kernel {};
        for (int tap = 0; tap < half * 2; ++tap)
        {
            const auto x = static_cast<double>(tap - half + 1) - phase * 0.25;
            const auto angle = pi * x / half;
            kernel[static_cast<std::size_t>(tap)] = std::sin(pi * x) / (pi * x)
                * (0.42 + 0.50 * std::cos(angle) + 0.08 * std::cos(2.0 * angle));
        }
        const auto scale = std::accumulate(kernel.begin(), kernel.end(), 0.0);
        for (int position = half; position < static_cast<int>(signal.size()) - half; ++position)
        {
            Frame value;
            for (int tap = 0; tap < half * 2; ++tap)
            {
                const auto& input = signal[static_cast<std::size_t>(position + tap - half + 1)];
                const auto coefficient = kernel[static_cast<std::size_t>(tap)] / scale;
                value.left += input.left * coefficient;
                value.right += input.right * coefficient;
            }
            peak = std::max({ peak, std::abs(value.left), std::abs(value.right) });
        }
    }
    return peak;
}

Measurement analyze(double rate, int channels, bool antiphase, bool gated)
{
    Analyzer analyzer;
    analyzer.prepare(rate, channels);
    analyzer.start(8);
    bool ready = false;
    const auto frames = static_cast<int>(rate * 8.0);
    for (int frame = 0; frame < frames; ++frame)
    {
        const auto tone = gated && frame >= rate * 3.0
                        ? 0.0 : 0.1 * std::sin(2.0 * pi * 1000.0 * frame / rate);
        ready = analyzer.process({ tone, antiphase ? -tone : tone });
    }
    check(ready && near(analyzer.progress(), 1.0, 0.0), "capture ends after eight seconds");
    return analyzer.finish();
}

void checkAnalysis()
{
    for (const auto rate : { 44100.0, 48000.0, 96000.0 })
    {
        LoudnessMeter meter;
        meter.prepare(rate, 2);
        for (int frame = 0; frame < static_cast<int>(rate * 3.0); ++frame)
        {
            const auto value = 0.1 * std::sin(2.0 * pi * 1000.0 * frame / rate);
            meter.process({ value, value });
        }
        check(near(meter.shortTerm(), -20.0, 0.15), "stereo short-term LUFS at each sample rate");
    }
    const auto stereo = analyze(48000.0, 2, false, false);
    check(stereo.valid && near(stereo.loudness, -20.0, 0.15), "stereo integrated LUFS");
    check(near(stereo.truePeak, -20.0, 0.03), "sine true peak");
    check(near(stereo.crest, 3.01, 0.04), "sine crest factor");
    check(stereo.beat.spectralFrames > 100 && stereo.beat.dynamicFrames == 80
          && near(stereo.beat.crest50, 3.0, 0.1), "beat model measures active frames and typical dynamics");
    check(near(stereo.correlation, 1.0, 0.001) && near(stereo.width, 0.0, 0.001),
          "centered stereo correlation and width");
    const auto strongest = std::max_element(stereo.spectrum.begin(), stereo.spectrum.end());
    check(strongest - stereo.spectrum.begin() == 15, "FFT finds the 1 kHz band");

    const auto mono = analyze(44100.0, 1, false, true);
    check(near(mono.loudness, -23.01, 0.5), "mono loudness with silence excluded by the gates");
    const auto side = analyze(48000.0, 2, true, false);
    check(near(side.correlation, -1.0, 0.001) && near(side.width, 1.0, 0.001)
          && near(side.spectrum[15], stereo.spectrum[15], 0.001),
          "antiphase energy survives spectrum accumulation");

    TruePeak meter;
    auto peak = 0.0;
    for (int frame = 0; frame < 48000; ++frame)
    {
        const auto value = 0.9 * std::sin(2.0 * pi * 12000.0 * frame / 48000.0 + pi / 4.0);
        const auto interpolated = meter.process({ value, value });
        if (frame >= 64)
            peak = std::max(peak, interpolated);
    }
    check(near(peak, 0.9, 0.012), "oversampling detects intersample peak");
}

void checkPlans()
{
    Measurement input;
    input.valid = true;
    input.loudness = -14.0;
    input.truePeak = -2.0;
    input.crest = 16.0;
    input.width = 0.25;
    input.correlation = 0.6;
    for (std::size_t band = 0; band < bandCount; ++band)
        input.spectrum[band] = -24.0 - 2.0 * std::log2(bandFrequency(band) / 1000.0);
    input.spectrum[9] += 12.0;

    const auto pop = makePlan(input, reference(0));
    const auto edm = makePlan(input, reference(1));
    const auto hipHop = makePlan(input, reference(2));
    check(pop.valid && pop.trim < 0 && pop.ratio >= 1.5 && pop.ratio <= 3.0
          && pop.side > 0.0 && pop.side <= 0.2, "plan parameters within bounds");
    check(pop.eq[4] < 0.0, "plan attenuates excess near 250 Hz");
    check(std::all_of(pop.eq.begin(), pop.eq.end(), [](double db)
          { return std::abs(db) <= 6.0 && std::round(db * 2.0) == db * 2.0; }),
          "EQ is quantized to 0.5 dB and bounded to 6 dB");
    check(edm.eq != hipHop.eq && edm.ratio >= hipHop.ratio, "profiles produce different plans");
    check(!makePlan({}, reference(0)).valid, "silent capture produces no plan");
}

void checkBeatPlans()
{
    Measurement input;
    input.valid = true;
    input.loudness = -14.0;
    input.truePeak = -2.0;
    input.crest = 17.0; // Одинаковый общий crest не означает одинаковые ударные.
    input.width = 0.28;
    input.correlation = 0.7;
    input.beat.spectralFrames = 100;
    input.beat.dynamicFrames = 80;
    input.beat.crest50 = 3.0;
    input.beat.crest90 = 4.0;
    for (std::size_t band = 0; band < bandCount; ++band)
    {
        input.spectrum[band] = -24.0 - 0.72 * static_cast<double>(band);
        input.beat.typicalSpectrum[band] = -4.0 - 0.72 * static_cast<double>(band);
    }
    // Устойчивый резонанс около 250 Гц. Разовый пик около 2500 Гц виден только в среднем.
    input.beat.typicalSpectrum[9] += 14.0;
    input.spectrum[9] += 14.0;
    input.spectrum[19] += 18.0;
    const auto smooth = makeBeatPlan(input);

    input.beat.typicalSpectrum[9] -= 14.0;
    input.beat.typicalSpectrum[19] += 14.0;
    input.beat.crest50 = 12.0;
    input.beat.crest90 = 20.0;
    const auto punchy = makeBeatPlan(input);
    check(smooth.valid && punchy.valid && smooth.eq[4] <= -2.0 && punchy.eq[7] <= -2.0
          && smooth.eq[7] == 0.0 && punchy.eq[4] == 0.0,
          "Beat AI finds different persistent resonances and ignores a transient-only peak");
    check(smooth.ratio < 1.15 && punchy.ratio > 1.5 && punchy.attackMs > smooth.attackMs,
          "Beat AI derives compression and attack from measured dynamics");

    input.correlation = -0.5;
    check(makeBeatPlan(input).side == 0.0 && !makeBeatPlan({}).valid,
          "Beat AI preserves phase-unsafe material and skips silence");
}

void checkAdaptiveChain()
{
    const auto capture = [](bool wideBass)
    {
        constexpr int rate = 48000;
        Analyzer analyzer;
        analyzer.prepare(rate, 2);
        analyzer.start(8);
        for (int frame = 0; frame < rate * 8; ++frame)
        {
            const auto time = static_cast<double>(frame) / rate;
            const auto low = 0.1 * std::sin(2.0 * pi * 48.0 * time);
            const auto high = 0.055 * std::sin(2.0 * pi * 2500.0 * time);
            analyzer.process({ low + high, wideBass ? -low + high : low - high });
        }
        return analyzer.finish();
    };
    const auto clean = capture(false);
    const auto phasey = capture(true);
    const auto cleanPlan = makeBeatPlan(clean);
    const auto phaseyPlan = makeBeatPlan(phasey);
    check(clean.beat.chainFeaturesValid && phasey.beat.chainFeaturesValid
          && clean.beat.bassSideShare < 0.02 && phasey.beat.bassSideShare > 0.95
          && cleanPlan.bassMono == 0.0 && phaseyPlan.bassMono > 0.9,
          "Beat AI enables bass centering for out-of-phase lows only");

    MasterDsp dsp;
    dsp.prepare(48000.0, 2);
    const auto sideRms = [&](Plan plan)
    {
        dsp.reset();
        plan.side = 0.0;
        plan.ratio = 1.0;
        plan.eq = {};
        plan.trim = plan.estimatedLoss = 0.0;
        dsp.configure(plan, plan.measuredLoudness, 1.0, 1.0, false);
        double energy = 0.0;
        for (int frame = 0; frame < 48000; ++frame)
        {
            const auto tone = 0.1 * std::sin(2.0 * pi * 48.0 * frame / 48000.0);
            const auto output = dsp.process({ tone, -tone });
            if (frame >= 24000)
                energy += (output.left - output.right) * (output.left - output.right);
        }
        return std::sqrt(energy / 24000.0);
    };
    check(sideRms(phaseyPlan) < 0.1 * sideRms(cleanPlan),
          "measured bass decision changes the render");

    auto percussive = clean;
    percussive.loudness = -20.0;
    percussive.truePeak = -2.0;
    percussive.beat.peak90 = -4.0;
    const auto punchyPlan = makeBeatPlan(percussive);
    percussive.beat.peak90 = -20.0;
    const auto rarePeakPlan = makeBeatPlan(percussive);
    check(punchyPlan.outputTarget(-9.0) < -12.0 && rarePeakPlan.outputTarget(-9.0) == -9.0
          && punchyPlan.makeupDb(-9.0, 1.0) < rarePeakPlan.makeupDb(-9.0, 1.0)
          && punchyPlan.outputTarget(-24.0) == -24.0,
          "frequent attacks reduce boost, rare peaks and lower manual targets stay usable");
    percussive.beat.chainFeaturesValid = false;
    const auto legacy = makeBeatPlan(percussive);
    check(legacy.bassMono == 1.0 && legacy.outputTarget(-9.0) == -9.0,
          "saved legacy beat plans keep previous stereo and loudness behavior");
}

void checkAnalyzedBeats()
{
    const auto analyzeBeat = [](double resonance, bool punchy)
    {
        constexpr int rate = 48000;
        Analyzer analyzer;
        analyzer.prepare(rate, 2);
        analyzer.start(8);
        std::uint32_t noise = 43;
        for (int frame = 0; frame < 8 * rate; ++frame)
        {
            noise = 1664525u * noise + 1013904223u;
            const auto background = 0.07 * (static_cast<double>(noise >> 8) / 8388608.0 - 1.0);
            const auto time = static_cast<double>(frame) / rate;
            const auto pulse = punchy ? 0.22 * std::exp(-0.027 * (frame % (rate / 4)))
                                                   * std::cos(2.0 * pi * 67.0 * time) : 0.0;
            const auto dry = background + pulse + 0.049 * std::sin(2.0 * pi * resonance * time);
            analyzer.process({ dry, 0.9 * dry });
        }
        return analyzer.finish();
    };
    const auto first = makeBeatPlan(analyzeBeat(250.0, false));
    const auto second = makeBeatPlan(analyzeBeat(2500.0, true));
    check(first.valid && second.valid && first.eq[4] < second.eq[4]
          && second.eq[7] < first.eq[7] && second.ratio > first.ratio,
          "real FFT captures produce different EQ and glue settings for two beats");
}

void checkProcessing()
{
    constexpr double rate = 48000.0;
    MasterDsp processor;
    processor.prepare(rate, 2);
    processor.configure({}, defaultTarget, 1.0, 1.0, false);
    check(processor.latency() == 240, "look-ahead latency is five milliseconds");
    bool dryExact = true;
    for (int frame = 0; frame < 1024; ++frame)
    {
        const auto output = processor.process({ frame * 0.001, -frame * 0.0001 });
        const auto source = std::max(0, frame - processor.latency());
        dryExact &= output.left == source * 0.001 && output.right == -source * 0.0001;
    }
    check(dryExact, "unlearned dry signal is sample exact after latency compensation");

    Plan plan;
    plan.valid = true;
    plan.measuredLoudness = -9.0;
    for (const auto dryMode : { 0, 1, 2 })
    {
        processor.reset();
        processor.configure(plan, defaultTarget, dryMode == 0 ? 0.0 : 1.0,
                            dryMode == 1 ? 0.0 : 1.0, dryMode == 2);
        bool exact = true;
        for (int frame = 0; frame < 1024; ++frame)
        {
            const auto output = processor.process({ frame * 0.002, -frame * 0.001 });
            const auto source = std::max(0, frame - processor.latency());
            exact &= output.left == source * 0.002 && output.right == -source * 0.001;
        }
        check(exact, "zero intensity, dry mix or bypass preserves over-range dry samples");
    }

    processor.reset();
    processor.configure({}, defaultTarget, 1.0, 1.0, false);
    for (int frame = 0; frame < 4096; ++frame)
        processor.process({ 1.3, 1.3 });
    auto previous = 1.3;
    double biggestStep = 0.0;
    for (const auto bypass : { false, true })
    {
        processor.configure(plan, defaultTarget, 1.0, 1.0, bypass);
        for (int frame = 0; frame < 48000; ++frame)
        {
            const auto output = processor.process({ 1.3, 1.3 }).left;
            biggestStep = std::max(biggestStep, std::abs(output - previous));
            previous = output;
        }
    }
    check(biggestStep < 0.008 && near(previous, 1.3, 0.00001),
          "leaving and entering bypass fades even on over-range audio");

    for (const auto frequency : { 997.0, 12000.0, 17000.0 })
    {
        processor.reset();
        processor.configure(plan, defaultTarget, 1.0, 1.0, false);
        TruePeak meter;
        double peak = 0.0;
        bool finite = true;
        for (int frame = 0; frame < 48000; ++frame)
        {
            const auto amplitude = frame < 6000 ? 0.5 : 2.0 + 2.0 * (frame % 4000 >= 2000);
            const auto tone = amplitude * std::sin(2.0 * pi * frequency * frame / rate + pi / 4.0);
            const auto output = processor.process({ tone, tone });
            finite &= std::isfinite(output.left) && std::isfinite(output.right);
            peak = std::max(peak, meter.process(output));
        }
        if (toDecibels(peak) > limiterCeiling)
            std::cerr << frequency << " Hz peak: " << toDecibels(peak) << " dBTP\n";
        check(finite && toDecibels(peak) <= limiterCeiling + 1.0e-8, "limiter holds ceiling on changing hot sine");
    }

    processor.reset();
    processor.configure(plan, defaultTarget, 1.0, 1.0, false);
    std::vector<Frame> transientMaster;
    transientMaster.reserve(48000);
    std::uint32_t random = 17;
    for (int frame = 0; frame < 48000; ++frame)
    {
        random = random * 1664525u + 1013904223u;
        const auto noise = static_cast<double>(random >> 8) / 8388608.0 - 1.0;
        const auto frequency = frame < 24000 ? 193.0 : 19100.0;
        const auto tone = std::sin(2.0 * pi * frequency * frame / rate);
        const auto impulse = frame % 701 == 0 ? 3.0 : 0.0;
        transientMaster.push_back(processor.process({ tone + 2.0 * noise + impulse,
                                                      0.6 * tone - noise + impulse }));
    }
    const auto verifiedPeak = toDecibels(independentPeak(transientMaster));
    std::cout << "Independent stress peak " << verifiedPeak << " dBTP\n";
    check(verifiedPeak <= limiterCeiling, "independent intersample check on noise, tones and transients");

    const auto sidePower = [&](double frequency)
    {
        processor.reset();
        processor.configure(plan, defaultTarget, 1.0, 1.0, false);
        double energy = 0.0;
        for (int frame = 0; frame < 12000; ++frame)
        {
            const auto tone = 0.2 * std::sin(2.0 * pi * frequency * frame / rate);
            const auto output = processor.process({ tone, -tone });
            if (frame > 6000)
                energy += output.left * output.left;
        }
        return energy;
    };
    check(sidePower(40.0) < sidePower(1000.0) * 0.001, "low Side is attenuated while high Side remains");

    processor.reset();
    plan.measuredLoudness = -20.0;
    plan.estimatedLoss = 2.0;
    LoudnessMeter input, output;
    input.prepare(rate, 2);
    output.prepare(rate, 2);
    double previousLevel = meterFloor;
    for (int block = 0; block < 300; ++block)
    {
        processor.configure(plan, -14.0, 1.0, 1.0, false);
        for (int frame = 0; frame < 4800; ++frame)
        {
            const auto tone = 0.1 * std::sin(2.0 * pi * 1000.0 * (block * 4800 + frame) / rate);
            input.process({ tone, tone });
            output.process(processor.process({ tone, tone }));
        }
        processor.updateLoudness(input.shortTerm(), output.shortTerm(), 0.1);
        if (block == 29)
            previousLevel = output.shortTerm();
    }
    check(std::abs(output.shortTerm() + 14.0) < std::abs(previousLevel + 14.0)
          && near(output.shortTerm(), -14.0, 0.45), "auto makeup converges on representative material");
    const auto preserved = processor.measuredMakeupCorrection();
    processor.updateLoudness(-35.0, -25.0, 5.0);
    check(processor.measuredMakeupCorrection() == preserved, "quiet passages do not trigger makeup");
}
}

int main()
{
    checkAnalysis();
    checkPlans();
    checkBeatPlans();
    checkAdaptiveChain();
    checkAnalyzedBeats();
    checkProcessing();
}
