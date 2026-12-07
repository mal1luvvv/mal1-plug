#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <type_traits>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
template <typename Sample>
void fillTestSignal(juce::AudioBuffer<Sample>& input, double sampleRate)
{
    constexpr double twoPi = 6.283185307179586;
    const auto fullScale = std::nextafter(Sample{1}, Sample{0});

    input.clear();
    for (int channel = 0; channel < input.getNumChannels(); ++channel)
    {
        // Начальный и конечный участки остаются тихими. Каналы различаются частотой и фазой.
        const auto frequency = channel == 0 ? 53.0 : 997.0;
        const auto phase = channel == 0 ? 0.0 : 0.4;
        for (int frame = 1024; frame < input.getNumSamples() - 1024; ++frame)
        {
            const auto time = static_cast<double>(frame - 1024) / sampleRate;
            const auto tone = 0.25 * std::sin(twoPi * frequency * time + phase);
            const auto harmonic = 0.1 * std::sin(twoPi * (frequency * 3.0) * time);
            input.setSample(channel, frame, static_cast<Sample>(tone + harmonic));
        }

        // Пики по обе стороны границы блока и очень слабый вход в начале буфера.
        input.setSample(channel, 127 + channel, std::numeric_limits<Sample>::min());
        input.setSample(channel, 1023 + channel, fullScale);
        input.setSample(channel, 1024 + channel, -fullScale);
    }
}

template <typename Sample>
bool checkPassthrough(juce::AudioProcessor& processor, int channels, double sampleRate,
                      bool bypassed)
{
    constexpr std::array blockSizes { 1, 127, 256, 640, 257, 1024, 17 };
    constexpr int maxBlockSize = *std::max_element(blockSizes.begin(), blockSizes.end());
    constexpr auto precision = std::is_same_v<Sample, double>
        ? juce::AudioProcessor::doublePrecision
        : juce::AudioProcessor::singlePrecision;

    processor.setProcessingPrecision(precision);
    processor.prepareToPlay(sampleRate, maxBlockSize);
    const auto latency = processor.getLatencySamples();

    const auto totalFrames = static_cast<int>(sampleRate) + latency;
    juce::AudioBuffer<Sample> input(channels, totalFrames);
    fillTestSignal(input, sampleRate);

    juce::MidiBuffer midi;
    juce::AudioBuffer<Sample> block(channels, maxBlockSize);
    std::size_t blockIndex = 0;
    for (int frame = 0; frame < totalFrames;)
    {
        const auto patternSize = blockSizes[blockIndex % blockSizes.size()];
        const auto frameCount = std::min(patternSize, totalFrames - frame);
        block.setSize(channels, frameCount, false, false, true);
        for (int channel = 0; channel < channels; ++channel)
            block.copyFrom(channel, 0, input, channel, frame, frameCount);

        if (bypassed)
            processor.processBlockBypassed(block, midi);
        else
            processor.processBlock(block, midi);

        // Сравниваем с оригиналом после компенсации заявленных пяти миллисекунд.
        for (int channel = 0; channel < channels; ++channel)
            for (int offset = 0; offset < frameCount; ++offset)
        {
            const auto source = frame + offset - latency;
            const auto expected = source < 0 ? Sample{} : input.getSample(channel, source);
            if (std::memcmp(&expected, block.getReadPointer(channel, offset), sizeof(Sample)) != 0)
            {
                std::cerr << "Different samples in channel " << channel
                          << ", frame " << frame + offset << '\n';
                processor.releaseResources();
                return false;
            }
        }
        frame += frameCount;
        ++blockIndex;
    }

    processor.releaseResources();
    return latency == static_cast<int>(std::lround(0.005 * sampleRate));
}
}

int main()
{
    const juce::ScopedJuceInitialiser_GUI juceInitialiser;
    const std::unique_ptr<juce::AudioProcessor> processor(createPluginFilter());

    for (auto channelSet : { juce::AudioChannelSet::mono(), juce::AudioChannelSet::stereo() })
    {
        auto layout = processor->getBusesLayout();
        layout.inputBuses.set(0, channelSet);
        layout.outputBuses.set(0, channelSet);

        if (!processor->setBusesLayout(layout))
        {
            std::cerr << "Could not set " << channelSet.size() << " channel(s).\n";
            return 1;
        }

        for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
        {
            for (const auto bypassed : { false, true })
            {
                if (!checkPassthrough<float>(*processor, channelSet.size(), sampleRate, bypassed)
                    || !checkPassthrough<double>(*processor, channelSet.size(), sampleRate, bypassed))
                {
                    std::cerr << "Passthrough failed at " << sampleRate << " Hz, "
                              << channelSet.size() << " channel(s), bypass=" << bypassed << '\n';
                    return 1;
                }
            }
        }
    }

    std::cout << "24 bit-exact checks passed: mono/stereo, float/double, "
                 "44.1/48/96 kHz, active/bypassed, latency compensated.\n";
    return 0;
}
