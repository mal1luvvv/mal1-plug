#pragma once

#include "Analysis.h"

#include <array>
#include <cstdint>
#include <vector>

namespace automaster
{
constexpr std::array<double, 10> eqFrequencies { 40, 63, 100, 160, 250, 500, 1000, 2500, 6000, 12000 };
constexpr double limiterCeiling = -1.0;
constexpr double defaultTarget = -9.0;
constexpr int beatAiMode = 3;

struct Reference
{
    const char* name;
    double tiltPerOctave, loudness, crest, width;
};

const Reference& reference(int index) noexcept;

struct Plan
{
    std::array<double, eqFrequencies.size()> eq {};
    double trim = 0.0, threshold = 0.0, ratio = 1.0, side = 0.0;
    double measuredLoudness = meterFloor, estimatedLoss = 0.0;
    double attackMs = 12.0, releaseMs = 120.0;
    double bassMono = 1.0, loudnessCeiling = 0.0;
    bool valid = false;

    double outputTarget(double requested) const noexcept;
    double makeupDb(double requested, double intensity) const noexcept;
};

Plan makePlan(const Measurement& measured, const Reference& target) noexcept;
Plan makeBeatPlan(const Measurement& measured) noexcept;

class Limiter
{
public:
    void prepare(double sampleRate);
    void reset() noexcept;
    Frame process(Frame wet, Frame dry, double wetAmount, double engagement) noexcept;
    int latency() const noexcept { return static_cast<int>(delay.size()); }
    double reduction() const noexcept { return limitingGain; }

private:
    struct Peak { std::uint64_t time = 0; double value = 0.0; };
    struct Slot { Frame wet, dry; double amount = 0.0, engagement = 0.0; };
    TruePeak detector;
    std::vector<Peak> peaks;
    std::vector<Slot> delay;
    std::vector<double> attack;
    std::uint64_t time = 0;
    std::size_t head = 0, tail = 0, position = 0, attackPosition = 0;
    double gain = 1.0, release = 0.0, gainSum = 0.0, ceiling = 1.0, limitingGain = 1.0;
};

class MasterDsp
{
public:
    void prepare(double sampleRate, int channels);
    void reset() noexcept;
    void configure(const Plan& plan, double target, double intensity, double mix, bool bypass) noexcept;
    void updateLoudness(double inputLUFS, double outputLUFS, double seconds) noexcept;
    Frame process(Frame input) noexcept;
    int latency() const noexcept { return limiter.latency(); }
    double measuredMakeupCorrection() const noexcept { return calibration; }

private:
    void refreshEQ() noexcept;

    std::array<std::array<Filter, 2>, eqFrequencies.size()> equalizer {};
    std::array<Filter, 2> sideHighpass {};
    std::array<double, eqFrequencies.size()> eqGoal {}, eqCurrent {};
    Limiter limiter;
    double rate = 48000.0;
    double trim = 0.0, trimGoal = 0.0, makeup = 0.0, makeupGoal = 0.0;
    double threshold = 0.0, thresholdGoal = 0.0, ratio = 1.0, ratioGoal = 1.0;
    double side = 0.0, sideGoal = 0.0, monoAmount = 0.0, monoGoal = 0.0;
    double mix = 0.0, mixGoal = 0.0, envelope = 0.0, engagement = 0.0;
    double attackCoeff = 0.0, releaseCoeff = 0.0, smoothing = 0.0, eqSmoothing = 0.0;
    double appliedAttack = 12.0, appliedRelease = 120.0;
    double referenceInput = meterFloor, targetLevel = defaultTarget, makeupBaseline = 0.0;
    double calibration = 0.0, measuredSeconds = 0.0;
    int channels = 2, untilRefresh = 0;
    bool start = true, calibrating = false;
};
}
