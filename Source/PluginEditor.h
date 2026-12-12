#pragma once

#include "PluginProcessor.h"

#include <memory>

class AutoMasterEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AutoMasterEditor(AutoMasterAudioProcessor&);
    ~AutoMasterEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateLanguage();
    juce::String tr(const char* english, const char* russian) const;
    void drawSpectrum(juce::Graphics&) const;
    void drawLevels(juce::Graphics&) const;
    juce::String changeList(const AutoMasterAudioProcessor::Display&) const;

    AutoMasterAudioProcessor& owner;
    std::unique_ptr<juce::LookAndFeel_V4> deskLook;
    AutoMasterAudioProcessor::Display displayState;
    bool russian = false;
    double progress = 0.0;
    juce::Rectangle<int> header, spectrumPanel, spectrumArea, measurementArea, setupPanel, changesPanel;
    std::array<juce::Rectangle<int>, 3> levelCards;

    juce::Label title, status, profileLabel, timeLabel, targetLabel, intensityLabel, mixLabel;
    juce::Label appliedProfile;
    std::array<juce::Label, 3> levelValues;
    std::array<juce::Label, 5> measurementValues;
    juce::TextButton analyze { "Analyze" }, fix { "Analyze & Fix" };
    juce::ComboBox profile, duration;
    juce::Slider target, intensity, mix;
    juce::ToggleButton bypass { "Bypass" }, compare { "A/B" }, beatAi { "Beat AI" }, language { "EN/RU" };
    juce::ProgressBar progressBar { progress };
    juce::TextEditor changes;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> profileBinding, durationBinding;
    juce::AudioProcessorValueTreeState::SliderAttachment targetBinding, intensityBinding, mixBinding;
    juce::AudioProcessorValueTreeState::ButtonAttachment bypassBinding, compareBinding, beatAiBinding, languageBinding;
};
