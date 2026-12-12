#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
using automaster::Measurement;
constexpr std::array<int, 3> durations { 8, 15, 30 };
constexpr int requestFlag = 1;
constexpr int applyFlag = 2;
constexpr int bankShift = 2;
constexpr int profileShift = 3;
constexpr int durationShift = 5;

juce::Identifier spectrumProperty(std::size_t band)
{
    return juce::Identifier("band" + juce::String(static_cast<int>(band)));
}

juce::Identifier typicalProperty(std::size_t band)
{
    return juce::Identifier("typical" + juce::String(static_cast<int>(band)));
}

automaster::Plan learnPlan(const Measurement& measured, int mode) noexcept
{
    return mode == automaster::beatAiMode ? automaster::makeBeatPlan(measured)
                                         : automaster::makePlan(measured, automaster::reference(mode));
}

void saveMeasurement(juce::ValueTree& node, const Measurement& result)
{
    node.setProperty("loudness", result.loudness, nullptr);
    node.setProperty("truePeak", result.truePeak, nullptr);
    node.setProperty("crest", result.crest, nullptr);
    node.setProperty("correlation", result.correlation, nullptr);
    node.setProperty("width", result.width, nullptr);
    for (std::size_t band = 0; band < result.spectrum.size(); ++band)
        node.setProperty(spectrumProperty(band), result.spectrum[band], nullptr);
    node.setProperty("spectralFrames", static_cast<int>(result.beat.spectralFrames), nullptr);
    node.setProperty("dynamicFrames", static_cast<int>(result.beat.dynamicFrames), nullptr);
    node.setProperty("crest50", result.beat.crest50, nullptr);
    node.setProperty("crest90", result.beat.crest90, nullptr);
    if (result.beat.chainFeaturesValid)
    {
        node.setProperty("peak90", result.beat.peak90, nullptr);
        node.setProperty("bassEnergyShare", result.beat.bassEnergyShare, nullptr);
        node.setProperty("bassSideShare", result.beat.bassSideShare, nullptr);
    }
    if (result.beat.spectralFrames > 0)
        for (std::size_t band = 0; band < result.spectrum.size(); ++band)
            node.setProperty(typicalProperty(band), result.beat.typicalSpectrum[band], nullptr);
}

Measurement restoreMeasurement(const juce::ValueTree& node)
{
    Measurement result;
    if (!node.isValid())
        return result;
    const auto read = [&node](const juce::Identifier& property, double min, double max, double fallback)
    {
        const auto value = static_cast<double>(node.getProperty(property, fallback));
        return std::isfinite(value) ? std::clamp(value, min, max) : fallback;
    };
    result.loudness = read("loudness", automaster::meterFloor, 40.0, automaster::meterFloor);
    result.truePeak = read("truePeak", automaster::meterFloor, 40.0, automaster::meterFloor);
    result.crest = read("crest", 0.0, 100.0, 0.0);
    result.correlation = read("correlation", -1.0, 1.0, 0.0);
    result.width = read("width", 0.0, 1.0, 0.0);
    for (std::size_t band = 0; band < result.spectrum.size(); ++band)
        result.spectrum[band] = read(spectrumProperty(band), automaster::meterFloor, 60.0, automaster::meterFloor);
    if (node.hasProperty(typicalProperty(0)))
        result.beat.spectralFrames = static_cast<std::uint32_t>(read("spectralFrames", 0.0, 100000.0, 0.0));
    result.beat.dynamicFrames = static_cast<std::uint32_t>(read("dynamicFrames", 0.0, 300.0, 0.0));
    result.beat.crest50 = read("crest50", 0.0, 48.0, 0.0);
    result.beat.crest90 = read("crest90", 0.0, 48.0, 0.0);
    result.beat.peak90 = read("peak90", -80.0, 24.0, automaster::meterFloor);
    result.beat.bassEnergyShare = read("bassEnergyShare", 0.0, 1.0, 0.0);
    result.beat.bassSideShare = read("bassSideShare", 0.0, 1.0, 0.0);
    result.beat.chainFeaturesValid = result.beat.peak90 > automaster::meterFloor
        && node.hasProperty("bassEnergyShare") && node.hasProperty("bassSideShare");
    for (std::size_t band = 0; band < result.spectrum.size(); ++band)
        result.beat.typicalSpectrum[band] = read(typicalProperty(band), -72.0, 0.0, -72.0);
    result.valid = result.loudness > -70.0
        && result.truePeak > automaster::meterFloor && node.hasProperty(spectrumProperty(0));
    return result;
}
}

AutoMasterAudioProcessor::AutoMasterAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "AutoMasterState", createLayout())
{
    profileParam = parameters.getRawParameterValue("profile");
    beatAiParam = parameters.getRawParameterValue("beatAi");
    durationParam = parameters.getRawParameterValue("duration");
    targetParam = parameters.getRawParameterValue("target");
    intensityParam = parameters.getRawParameterValue("intensity");
    mixParam = parameters.getRawParameterValue("mix");
    bypassParam = parameters.getRawParameterValue("bypass");
    bankParam = parameters.getRawParameterValue("bank");
    for (auto& publication : published)
        publication.write({});
    startTimerHz(20);
}

AutoMasterAudioProcessor::~AutoMasterAudioProcessor()
{
    stopTimer();
}

juce::AudioProcessorValueTreeState::ParameterLayout AutoMasterAudioProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { "profile", 1 }, "Profile",
        StringArray { automaster::reference(0).name, automaster::reference(1).name, automaster::reference(2).name }, 0));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { "duration", 1 }, "Analysis Time",
        StringArray { "8 s", "15 s", "30 s" }, 1));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "target", 1 }, "Target LUFS",
        NormalisableRange<float>(-16.0f, -6.0f, 0.1f), static_cast<float>(automaster::defaultTarget)));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "intensity", 1 }, "Intensity",
        NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { "mix", 1 }, "Mix",
        NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "bypass", 1 }, "Bypass", false));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "bank", 1 }, "Compare B", false));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "beatAi", 1 }, "Beat AI", true));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { "enRu", 1 }, "Russian interface", false));
    return layout;
}

const juce::String AutoMasterAudioProcessor::getName() const
{
    return AUTOMASTER_PRODUCT_NAME;
}

bool AutoMasterAudioProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto output = layout.getMainOutputChannelSet();
    return layout.getMainInputChannelSet() == output
        && (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo());
}

void AutoMasterAudioProcessor::prepareToPlay(double sampleRate, int)
{
    rate = sampleRate;
    channels = getTotalNumInputChannels();
    master.prepare(rate, channels);
    analyzer.prepare(rate, channels);
    inputMeter.prepare(rate, channels);
    outputMeter.prepare(rate, channels);
    outputPeakMeter.prepare(rate);
    setLatencySamples(master.latency());
    prepared = true;
    reset();
}

void AutoMasterAudioProcessor::releaseResources()
{
    reset();
    prepared = false;
}

void AutoMasterAudioProcessor::reset()
{
    master.reset();
    inputMeter.reset();
    outputMeter.reset();
    outputPeakMeter.reset();
    peakHold = 0.0;
    inputLUFS.store(automaster::meterFloor);
    outputLUFS.store(automaster::meterFloor);
    outputPeak.store(automaster::meterFloor);
    makeupCorrection.store(0.0);
    if (activeTicket != 0)
    {
        analyzer.cancel();
        activeTicket = 0;
        position.store(0.0);
        analysisState.store(0);
    }
}

void AutoMasterAudioProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
{
    render(audio, false);
}

void AutoMasterAudioProcessor::processBlock(juce::AudioBuffer<double>& audio, juce::MidiBuffer&)
{
    render(audio, false);
}

void AutoMasterAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
{
    render(audio, true);
}

void AutoMasterAudioProcessor::processBlockBypassed(juce::AudioBuffer<double>& audio, juce::MidiBuffer&)
{
    render(audio, true);
}

juce::AudioProcessorParameter* AutoMasterAudioProcessor::getBypassParameter() const
{
    return parameters.getParameter("bypass");
}

template <typename Sample>
void AutoMasterAudioProcessor::render(juce::AudioBuffer<Sample>& audio, bool hostBypassed) noexcept
{
    if (!prepared || audio.getNumChannels() < channels || channels < 1 || channels > 2)
        return;
    const juce::ScopedNoDenormals noDenormals;
    const auto currentRevision = modelRevision.load();
    if (activeTicket != 0 && activeRevision != currentRevision)
    {
        analyzer.cancel();
        activeTicket = 0;
        position.store(0.0);
        analysisState.store(0);
    }
    if (const auto nextTicket = ticket.exchange(0); nextTicket != 0)
    {
        activeRevision = ticketRevision.load();
        if (activeRevision == currentRevision)
        {
            activeTicket = nextTicket;
            const auto timeIndex = static_cast<std::size_t>((activeTicket >> durationShift) & 3);
            analyzer.start(durations[timeIndex]);
        }
        else
            analysisState.store(0);
    }

    const auto bank = static_cast<std::size_t>(activeBank());
    published[bank].read(audioPlans[bank]);
    master.configure(audioPlans[bank], targetParam->load(), intensityParam->load() * 0.01,
                     mixParam->load() * 0.01, hostBypassed || bypassParam->load() > 0.5f);

    auto* left = audio.getWritePointer(0);
    auto* right = channels == 2 ? audio.getWritePointer(1) : nullptr;
    double blockPeak = 0.0;
    for (int frame = 0; frame < audio.getNumSamples(); ++frame)
    {
        const auto l = static_cast<double>(left[frame]);
        const auto r = right != nullptr ? static_cast<double>(right[frame]) : l;
        const automaster::Frame input { std::isfinite(l) ? l : 0.0, std::isfinite(r) ? r : 0.0 };
        inputMeter.process(input);
        if (activeTicket != 0 && analyzer.process(input))
        {
            finishedMeasurement = analyzer.finish();
            finishedTicket = activeTicket;
            finishedRevision = activeRevision;
            activeTicket = 0;
            position.store(1.0);
            analysisState.store(2, std::memory_order_release);
        }

        const auto processed = master.process(input);
        outputMeter.process(processed);
        blockPeak = std::max(blockPeak, outputPeakMeter.process(processed));
        left[frame] = static_cast<Sample>(processed.left);
        if (right != nullptr)
            right[frame] = static_cast<Sample>(processed.right);
    }

    if (activeTicket != 0)
        position.store(analyzer.progress());
    const auto elapsed = static_cast<double>(audio.getNumSamples()) / rate;
    peakHold = std::max(blockPeak, peakHold * automaster::toGain(-18.0 * elapsed));
    const auto inputLevel = inputMeter.shortTerm();
    const auto outputLevel = outputMeter.shortTerm();
    master.updateLoudness(inputLevel, outputLevel, elapsed);
    inputLUFS.store(inputLevel);
    outputLUFS.store(outputLevel);
    makeupCorrection.store(master.measuredMakeupCorrection());
    outputPeak.store(automaster::toDecibels(peakHold));
}

int AutoMasterAudioProcessor::activeBank() const noexcept
{
    return bankParam->load() > 0.5f ? 1 : 0;
}

void AutoMasterAudioProcessor::requestAnalysis(bool apply)
{
    const juce::ScopedLock lock(modelLock);
    int idle = 0;
    if (!analysisState.compare_exchange_strong(idle, 1))
        return;
    const auto time = std::clamp(static_cast<int>(durationParam->load()), 0, 2);
    const auto profile = beatAiParam->load() > 0.5f ? automaster::beatAiMode
                                                   : std::clamp(static_cast<int>(profileParam->load()), 0, 2);
    const auto command = requestFlag | (apply ? applyFlag : 0) | (activeBank() << bankShift)
                       | (profile << profileShift) | (time << durationShift);
    position.store(0.0);
    ticketRevision.store(modelRevision.load());
    ticket.store(command);
}

void AutoMasterAudioProcessor::timerCallback()
{
    if (analysisState.load(std::memory_order_acquire) != 2)
        return;

    const juce::ScopedLock lock(modelLock);
    if (finishedRevision == modelRevision.load())
    {
        latest = finishedMeasurement;
        analyzed = true;
        fixed = false;
        if ((finishedTicket & applyFlag) != 0 && latest.valid)
        {
            const auto bank = static_cast<std::size_t>((finishedTicket >> bankShift) & 1);
            const auto profile = (finishedTicket >> profileShift) & 3;
            banks[bank] = { latest, profile, learnPlan(latest, profile) };
            published[bank].write(banks[bank].plan);
            fixed = true;
        }
    }
    analysisState.store(0, std::memory_order_release);
}

AutoMasterAudioProcessor::Display AutoMasterAudioProcessor::display() const
{
    Display result;
    result.bank = activeBank();
    result.inputLUFS = inputLUFS.load();
    result.outputLUFS = outputLUFS.load();
    result.outputPeak = outputPeak.load();
    result.makeupCorrection = makeupCorrection.load();
    result.progress = position.load();
    result.busy = analysisState.load() != 0;

    const juce::ScopedLock lock(modelLock);
    const auto& bank = banks[static_cast<std::size_t>(result.bank)];
    result.latest = latest;
    result.analyzed = analyzed;
    result.fixed = fixed;
    result.learnedProfile = bank.profile;
    result.plan = bank.plan;
    return result;
}

void AutoMasterAudioProcessor::PublishedPlan::write(const automaster::Plan& plan) noexcept
{
    // Каждое поле атомарно. Нечётная ревизия обозначает запись снимка.
    static_assert(std::atomic<double>::is_always_lock_free, "Поддерживается x64 без блокировок в аудиопотоке");
    revision.fetch_add(1);
    for (std::size_t index = 0; index < eqCount; ++index)
        values[index].store(plan.eq[index]);
    const std::array fields { plan.trim, plan.threshold, plan.ratio, plan.side,
                              plan.measuredLoudness, plan.estimatedLoss, plan.attackMs, plan.releaseMs,
                              plan.bassMono, plan.loudnessCeiling,
                              plan.valid ? 1.0 : 0.0 };
    for (std::size_t index = 0; index < fields.size(); ++index)
        values[eqCount + index].store(fields[index]);
    revision.fetch_add(1);
}

void AutoMasterAudioProcessor::PublishedPlan::read(automaster::Plan& previous) const noexcept
{
    const auto before = revision.load();
    if (before % 2 != 0)
        return;
    automaster::Plan plan;
    for (std::size_t index = 0; index < eqCount; ++index)
        plan.eq[index] = values[index].load();
    plan.trim = values[eqCount].load();
    plan.threshold = values[eqCount + 1].load();
    plan.ratio = values[eqCount + 2].load();
    plan.side = values[eqCount + 3].load();
    plan.measuredLoudness = values[eqCount + 4].load();
    plan.estimatedLoss = values[eqCount + 5].load();
    plan.attackMs = values[eqCount + 6].load();
    plan.releaseMs = values[eqCount + 7].load();
    plan.bassMono = values[eqCount + 8].load();
    plan.loudnessCeiling = values[eqCount + 9].load();
    plan.valid = values[eqCount + 10].load() != 0.0;
    if (before == revision.load())
        previous = plan;
}

void AutoMasterAudioProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    const juce::ScopedLock lock(modelLock);
    auto state = parameters.copyState();
    state.setProperty("mal1State", 1, nullptr);
    juce::ValueTree learned("Learned");
    for (std::size_t index = 0; index < banks.size(); ++index)
    {
        const auto& bank = banks[index];
        if (!bank.measurement.valid)
            continue;
        juce::ValueTree node(index == 0 ? "BankA" : "BankB");
        node.setProperty("profile", bank.profile, nullptr);
        saveMeasurement(node, bank.measurement);
        learned.addChild(node, -1, nullptr);
    }
    state.addChild(learned, -1, nullptr);
    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destination);
}

void AutoMasterAudioProcessor::setStateInformation(const void* data, int length)
{
    const auto xml = getXmlFromBinary(data, length);
    if (xml == nullptr || !xml->hasTagName("AutoMasterState"))
        return;
    auto state = juce::ValueTree::fromXml(*xml);
    const auto learned = state.getChildWithName("Learned");
    if (learned.isValid())
        state.removeChild(learned, nullptr);

    const juce::ScopedLock lock(modelLock);
    modelRevision.fetch_add(1);
    parameters.replaceState(state);
    // У старых FLP была только ручная настройка профиля. Сохраняем её при миграции.
    if (!state.hasProperty("mal1State"))
        parameters.getParameter("beatAi")->setValueNotifyingHost(0.0f);
    for (std::size_t index = 0; index < banks.size(); ++index)
    {
        const auto node = learned.getChildWithName(index == 0 ? "BankA" : "BankB");
        const auto profile = std::clamp(static_cast<int>(node.getProperty("profile", 0)), 0, automaster::beatAiMode);
        const auto measured = restoreMeasurement(node);
        banks[index] = { measured, profile, learnPlan(measured, profile) };
        published[index].write(banks[index].plan);
    }
    latest = banks[static_cast<std::size_t>(activeBank())].measurement;
    analyzed = latest.valid;
    fixed = false;
}

juce::AudioProcessorEditor* AutoMasterAudioProcessor::createEditor()
{
    return new AutoMasterEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AutoMasterAudioProcessor();
}
