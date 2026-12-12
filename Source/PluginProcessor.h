#pragma once

#include "MasterDsp.h"

#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include <cstdint>

class AutoMasterAudioProcessor final : public juce::AudioProcessor, private juce::Timer
{
public:
    struct Display
    {
        automaster::Measurement latest;
        automaster::Plan plan;
        double inputLUFS = automaster::meterFloor;
        double outputLUFS = automaster::meterFloor;
        double outputPeak = automaster::meterFloor;
        double makeupCorrection = 0.0;
        double progress = 0.0;
        int bank = 0, learnedProfile = 0;
        bool busy = false, analyzed = false, fixed = false;
    };

    AutoMasterAudioProcessor();
    ~AutoMasterAudioProcessor() override;

    const juce::String getName() const override;
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool supportsDoublePrecisionProcessing() const override { return true; }
    double getTailLengthSeconds() const override { return 0.15; }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override;

    void prepareToPlay(double sampleRate, int maxBlockSize) override;
    void releaseResources() override;
    void reset() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    juce::AudioProcessorParameter* getBypassParameter() const override;

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    void requestAnalysis(bool apply);
    Display display() const;
    juce::AudioProcessorValueTreeState& controls() noexcept { return parameters; }

private:
    struct Bank
    {
        automaster::Measurement measurement;
        int profile = 0;
        automaster::Plan plan;
    };

    struct PublishedPlan
    {
        static constexpr auto eqCount = automaster::eqFrequencies.size();
        std::atomic<std::uint64_t> revision { 0 };
        std::array<std::atomic<double>, eqCount + 11> values {};
        void write(const automaster::Plan&) noexcept;
        void read(automaster::Plan&) const noexcept;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    template <typename Sample>
    void render(juce::AudioBuffer<Sample>&, bool hostBypassed) noexcept;
    void timerCallback() override;
    int activeBank() const noexcept;

    juce::AudioProcessorValueTreeState parameters;
    std::atomic<float>* profileParam = nullptr;
    std::atomic<float>* beatAiParam = nullptr;
    std::atomic<float>* durationParam = nullptr;
    std::atomic<float>* targetParam = nullptr;
    std::atomic<float>* intensityParam = nullptr;
    std::atomic<float>* mixParam = nullptr;
    std::atomic<float>* bypassParam = nullptr;
    std::atomic<float>* bankParam = nullptr;

    mutable juce::CriticalSection modelLock;
    std::array<Bank, 2> banks {};
    std::array<PublishedPlan, 2> published {};
    std::array<automaster::Plan, 2> audioPlans {};
    automaster::Measurement latest;
    bool analyzed = false;
    bool fixed = false;
    std::atomic<unsigned> modelRevision { 0 };

    int activeTicket = 0, finishedTicket = 0;
    unsigned activeRevision = 0, finishedRevision = 0;
    std::atomic<int> ticket { 0 };
    std::atomic<unsigned> ticketRevision { 0 };
    std::atomic<int> analysisState { 0 };
    automaster::Measurement finishedMeasurement;
    std::atomic<double> position { 0.0 };

    automaster::MasterDsp master;
    automaster::Analyzer analyzer;
    automaster::LoudnessMeter inputMeter, outputMeter;
    automaster::TruePeak outputPeakMeter;
    std::atomic<double> inputLUFS { automaster::meterFloor };
    std::atomic<double> outputLUFS { automaster::meterFloor };
    std::atomic<double> outputPeak { automaster::meterFloor };
    std::atomic<double> makeupCorrection { 0.0 };
    double rate = 48000.0, peakHold = 0.0;
    int channels = 2;
    bool prepared = false;
};
