#pragma once

#include <array>
#include <complex>
#include <cstddef>

namespace automaster
{
constexpr std::size_t bandCount = 28;
constexpr double meterFloor = -120.0;

struct Frame
{
    double left = 0.0;
    double right = 0.0;
};

struct Filter
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    double process(double input) noexcept;
    void setCoefficients(const Filter& source) noexcept;
};

double toDecibels(double amplitude) noexcept;
double toGain(double decibels) noexcept;
double bandFrequency(std::size_t band) noexcept;

class LoudnessMeter
{
public:
    void prepare(double sampleRate, int channels) noexcept;
    void reset() noexcept;
    void process(Frame sample) noexcept;
    double shortTerm() const noexcept;
    double integrated() const noexcept;

private:
    static constexpr std::size_t shortBlocks = 30;
    static constexpr std::size_t captureBlocks = 300;
    std::array<Filter, 2> shelf {}, highpass {};
    std::array<double, shortBlocks> recent {};
    std::array<double, captureBlocks> gated {};
    std::size_t position = 0, recentCount = 0, gatedCount = 0;
    int blockFrames = 1, frames = 0, channelCount = 2;
    double blockEnergy = 0.0, shortEnergy = 0.0;
};

class TruePeak
{
public:
    TruePeak() noexcept;
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    double process(Frame sample) noexcept;
    std::size_t delay() const noexcept { return activeTaps / 2; }

private:
    static constexpr std::size_t maxTaps = 64;
    std::array<std::array<double, maxTaps>, 3> kernel {};
    std::array<Frame, maxTaps> history {};
    std::size_t position = 0, activeTaps = maxTaps;
};

struct Measurement
{
    std::array<double, bandCount> spectrum {};
    double loudness = meterFloor;
    double truePeak = meterFloor;
    double crest = 0.0;
    double correlation = 0.0;
    double width = 0.0;
    bool valid = false;
};

class Analyzer
{
public:
    void prepare(double sampleRate, int channels) noexcept;
    void start(int durationSeconds) noexcept;
    void cancel() noexcept;
    bool process(Frame input) noexcept;
    Measurement finish() noexcept;
    double progress() const noexcept;

private:
    static constexpr std::size_t fftSize = 4096;
    using FftBuffer = std::array<std::complex<double>, fftSize>;
    void spectrumFrame() noexcept;
    void transform(FftBuffer& data) noexcept;

    LoudnessMeter loudness;
    TruePeak truePeak;
    std::array<Frame, fftSize> samples {};
    FftBuffer leftFFT {}, rightFFT {};
    std::array<std::complex<double>, fftSize / 2> roots {};
    std::array<double, fftSize> window {};
    std::array<std::size_t, fftSize> reversed {};
    std::array<double, bandCount> spectrumEnergy {};
    double rate = 48000.0;
    int channelCount = 2;
    std::size_t position = 0, captured = 0, requested = 0, spectra = 0;
    double peak = 0.0, leftEnergy = 0.0, rightEnergy = 0.0, crossEnergy = 0.0;
    bool active = false;
};
}
