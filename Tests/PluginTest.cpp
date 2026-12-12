#include "PluginProcessor.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace
{
constexpr double rate = 48000.0;
constexpr int blockFrames = 256;
constexpr double twoPi = 6.283185307179586;

void check(bool passed, const char* name)
{
    if (!passed)
    {
        std::cerr << "FAIL " << name << '\n';
        std::exit(1);
    }
    std::cout << "PASS " << name << '\n';
}

void change(AutoMasterAudioProcessor& plugin, const char* id, float value)
{
    auto* parameter = plugin.controls().getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void play(AutoMasterAudioProcessor& plugin, int seconds, float amplitude)
{
    juce::AudioBuffer<float> audio(2, blockFrames);
    juce::MidiBuffer midi;
    for (int offset = 0; offset < rate * seconds; offset += blockFrames)
    {
        for (int frame = 0; frame < blockFrames; ++frame)
        {
            const auto value = amplitude * static_cast<float>(
                std::sin(twoPi * 1000.0 * (offset + frame) / rate));
            audio.setSample(0, frame, value);
            audio.setSample(1, frame, value);
        }
        plugin.processBlock(audio, midi);
    }
}

void completeAnalysis(AutoMasterAudioProcessor& plugin, bool fix, float amplitude)
{
    plugin.requestAnalysis(fix);
    play(plugin, 8, amplitude);
    for (int retry = 0; retry < 20 && plugin.display().busy; ++retry)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        juce::Timer::callPendingTimersSynchronously();
    }
    const auto report = plugin.display();
    check(!report.busy && report.analyzed, "processor publishes completed analysis");
}

bool controlsFit(const juce::AudioProcessorEditor& editor)
{
    constexpr std::array ids { "beat-ai", "profile", "duration", "target", "intensity", "mix",
                               "analyze", "analyze-fix", "compare", "bypass", "language", "changes" };
    std::array<juce::Rectangle<int>, ids.size()> bounds {};
    for (std::size_t index = 0; index < ids.size(); ++index)
    {
        const auto* control = editor.findChildWithID(ids[index]);
        if (control == nullptr || !control->isVisible()
            || control->getExplicitFocusOrder() != static_cast<int>(index + 1))
            return false;
        const auto area = control->getBounds();
        if (area.getWidth() < 24 || area.getHeight() < 24 || !editor.getLocalBounds().contains(area))
            return false;
        for (std::size_t previous = 0; previous < index; ++previous)
            if (area.intersects(bounds[previous]))
                return false;
        bounds[index] = area;
    }
    return true;
}

void saveEditorImage(juce::AudioProcessorEditor& editor, const juce::File& destination)
{
    const auto snapshot = editor.createComponentSnapshot(editor.getLocalBounds());
    const auto stream = destination.createOutputStream();
    check(stream != nullptr && stream->setPosition(0) && stream->truncate().wasOk()
          && juce::PNGImageFormat().writeImageToStream(snapshot, *stream),
          "native editor preview saved");
}
}

int main()
{
    const juce::ScopedJuceInitialiser_GUI juceInitialiser;
    AutoMasterAudioProcessor plugin;
    check(plugin.getName() == "MAL1 MASTER", "host sees the MAL1 MASTER product name");
    plugin.prepareToPlay(rate, blockFrames);
    change(plugin, "duration", 0);
    completeAnalysis(plugin, false, 0.1f);
    check(plugin.display().latest.valid && !plugin.display().plan.valid,
          "Analyze leaves the audio plan dry");
    completeAnalysis(plugin, true, 0.1f);
    check(plugin.display().plan.valid && plugin.display().fixed
          && plugin.display().learnedProfile == automaster::beatAiMode
          && plugin.display().latest.beat.spectralFrames > 0, "default mode learns a beat-specific plan in bank A");
    const auto learnedBeat = plugin.display().plan;

    play(plugin, 6, 0.1f);
    const auto active = plugin.display();
    check(std::abs(active.outputLUFS - automaster::defaultTarget) < 1.5
          && active.outputPeak <= automaster::limiterCeiling,
          "learned settings reach target on reference tone and respect ceiling");

    change(plugin, "bank", 1);
    check(!plugin.display().plan.valid, "bank B is initially dry");
    change(plugin, "profile", 1);
    change(plugin, "beatAi", 0);
    change(plugin, "target", -8.0f);
    completeAnalysis(plugin, true, 0.18f);
    check(plugin.display().learnedProfile == 1, "bank B stores its own profile");
    change(plugin, "enRu", 1);

    juce::MemoryBlock state;
    plugin.getStateInformation(state);
    AutoMasterAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(restored.display().bank == 1 && restored.display().plan.valid
          && restored.display().learnedProfile == 1
          && restored.controls().getRawParameterValue("enRu")->load() > 0.5f
          && std::abs(restored.controls().getRawParameterValue("target")->load() + 8.0f) < 0.01f,
          "state restores active bank, learned profile, target and Russian language");

    change(restored, "bank", 0);
    check(restored.display().plan.valid && restored.display().learnedProfile == automaster::beatAiMode
          && restored.display().plan.eq == learnedBeat.eq
          && restored.display().plan.attackMs == learnedBeat.attackMs
          && restored.display().plan.releaseMs == learnedBeat.releaseMs
          && restored.display().plan.bassMono == learnedBeat.bassMono
          && restored.display().plan.loudnessCeiling == learnedBeat.loudnessCeiling,
          "state restores separate beat model in bank A");
    const auto oldLevel = restored.display().plan.measuredLoudness;
    restored.setStateInformation(nullptr, 0);
    check(restored.display().plan.measuredLoudness == oldLevel,
          "invalid saved state preserves existing settings");

    auto legacy = std::make_unique<AutoMasterAudioProcessor>();
    juce::XmlElement legacyXml("AutoMasterState");
    auto* legacyProfile = legacyXml.createNewChildElement("PARAM");
    legacyProfile->setAttribute("id", "profile");
    legacyProfile->setAttribute("value", 2);
    juce::MemoryBlock legacyState;
    juce::AudioProcessor::copyXmlToBinary(legacyXml, legacyState);
    legacy->setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    check(legacy->controls().getRawParameterValue("beatAi")->load() < 0.5f
          && legacy->controls().getRawParameterValue("profile")->load() == 2.0f,
          "legacy sessions keep their manual profile");

    std::unique_ptr<juce::AudioProcessorEditor> editor(restored.createEditor());
    check(editor != nullptr && editor->getWidth() > 0, "editor opens");
    const auto* localizedAction = dynamic_cast<const juce::TextButton*>(editor->findChildWithID("analyze"));
    check(localizedAction != nullptr
          && localizedAction->getButtonText() == juce::String::fromUTF8(u8"Анализ"),
          "restored Russian language updates editor buttons");
    change(restored, "enRu", 0);
    for (int retry = 0; retry < 15 && localizedAction->getButtonText() != "Analyze"; ++retry)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        juce::Timer::callPendingTimersSynchronously();
    }
    check(localizedAction->getButtonText() == "Analyze", "language can switch back to English live");
    const auto previewPath = juce::SystemStats::getEnvironmentVariable("AUTOMASTER_UI_PREVIEW_DIR", {});
    for (const auto& size : { juce::Point<int>(820, 610), juce::Point<int>(1012, 680), juce::Point<int>(1440, 930) })
    {
        editor->setSize(size.x, size.y);
        check(controlsFit(*editor), "editor controls fit without overlapping and retain keyboard order");
    }
    if (previewPath.isNotEmpty())
    {
        const juce::File destination(previewPath);
        check(destination.createDirectory().wasOk(), "preview directory is available");
        const auto idleProcessor = std::make_unique<AutoMasterAudioProcessor>();
        const std::unique_ptr<juce::AudioProcessorEditor> idleEditor(idleProcessor->createEditor());
        saveEditorImage(*idleEditor, destination.getChildFile("01-idle.png"));
        restored.prepareToPlay(rate, blockFrames);
        play(restored, 4, 0.1f);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        juce::Timer::callPendingTimersSynchronously();
        editor->setSize(1012, 680);
        saveEditorImage(*editor, destination.getChildFile("02-analyzed-test-tone.png"));
        editor->setSize(820, 610);
        saveEditorImage(*editor, destination.getChildFile("03-compact-test-tone.png"));
        change(restored, "enRu", 1);
        change(restored, "beatAi", 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        juce::Timer::callPendingTimersSynchronously();
        editor->setSize(1012, 680);
        saveEditorImage(*editor, destination.getChildFile("04-russian-beat-ai.png"));
    }
}
