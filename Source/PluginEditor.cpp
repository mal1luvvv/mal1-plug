#include "PluginEditor.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace
{
const juce::Colour canvas { 0xff15131c };
const juce::Colour surface { 0xff201c2b };
const juce::Colour well { 0xff171420 };
const juce::Colour field { 0xff2b2538 };
const juce::Colour rim { 0xff463d57 };
const juce::Colour grid { 0xff342d43 };
const juce::Colour ink { 0xfff5effd };
const juce::Colour muted { 0xffbfb2d0 };
const juce::Colour mint { 0xffc7b2ff };
const juce::Colour mintDim { 0xff5a4580 };
const juce::Colour amber { 0xfff4bc82 };
const juce::Colour alert { 0xffffa694 };

constexpr std::array<const char*, 3> levelTitles { "Input", "Output", "True peak" };
constexpr std::array<const char*, 5> captureTitles { "Loudness", "Peak in", "Crest", "Correlation", "Width" };
constexpr std::array<const char*, 3> levelTitlesRu { u8"Вход", u8"Выход", u8"Ист. пик" };
constexpr std::array<const char*, 5> captureTitlesRu { u8"Громкость", u8"Пик входа", u8"Крест", u8"Корреляция", u8"Ширина" };
constexpr std::array<const char*, 3> levelUnits { "LUFS-S", "LUFS-S", "dBTP" };
constexpr std::array<const char*, 5> captureUnits { "LUFS-I", "dBTP", "dB", "", "%" };

juce::Font font(float height, bool bold = false)
{
    return juce::Font(height, bold ? juce::Font::bold : juce::Font::plain);
}

juce::Font numberFont(float height)
{
    return juce::Font(juce::Font::getDefaultMonospacedFontName(), height, juce::Font::plain);
}

void text(juce::Graphics& graphics, const juce::String& value, juce::Rectangle<int> bounds,
          juce::Colour colour, juce::Font typeface,
          juce::Justification alignment = juce::Justification::centredLeft)
{
    graphics.setFont(typeface);
    graphics.setColour(colour);
    graphics.drawText(value, bounds, alignment, true);
}

void plate(juce::Graphics& graphics, juce::Rectangle<float> bounds,
           juce::Colour fill, juce::Colour edge, float radius = 8.0f)
{
    graphics.setColour(fill);
    graphics.fillRoundedRectangle(bounds, radius);
    graphics.setColour(edge);
    graphics.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
}

bool hasLevel(double value) noexcept
{
    return std::isfinite(value) && value > automaster::meterFloor;
}

juce::String level(double db, const char* units)
{
    return (hasLevel(db) ? juce::String(db, 1) : juce::String("--")) + " " + units;
}

juce::String signedDb(double db)
{
    return juce::String(db > 0.0 ? "+" : "") + juce::String(db, 1) + " dB";
}

juce::String frequencyText(double frequency, bool russian)
{
    if (frequency < 1000.0)
        return juce::String(static_cast<int>(std::lround(frequency)))
             + juce::String::fromUTF8(russian ? u8" Гц" : " Hz");
    const auto khz = frequency / 1000.0;
    return juce::String(khz, std::abs(khz - std::round(khz)) < 0.01 ? 0 : 1)
         + juce::String::fromUTF8(russian ? u8" кГц" : " kHz");
}

class DeskLook final : public juce::LookAndFeel_V4
{
public:
    DeskLook()
    {
        setColour(juce::ComboBox::textColourId, ink);
        setColour(juce::PopupMenu::backgroundColourId, field);
        setColour(juce::PopupMenu::textColourId, ink);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, mint);
        setColour(juce::PopupMenu::highlightedTextColourId, canvas);
        setColour(juce::Slider::textBoxTextColourId, ink);
        setColour(juce::Slider::textBoxBackgroundColourId, well);
        setColour(juce::Slider::textBoxOutlineColourId, rim);
        setColour(juce::CaretComponent::caretColourId, mint);
        setColour(juce::ScrollBar::thumbColourId, muted);
    }

    void drawButtonBackground(juce::Graphics& graphics, juce::Button& button, const juce::Colour&,
                              bool highlighted, bool down) override
    {
        const auto primary = button.getComponentID() == "analyze-fix";
        const auto active = button.isEnabled();
        auto fill = primary && active ? mint : field;
        if (active && (down || highlighted))
            fill = down ? fill.darker(0.17f) : fill.brighter(0.13f);
        const auto edge = button.hasKeyboardFocus(true) ? ink : primary && active ? fill : rim;
        plate(graphics, button.getLocalBounds().toFloat().reduced(1.0f), fill, edge, 7.0f);
    }

    void drawButtonText(juce::Graphics& graphics, juce::TextButton& button, bool, bool) override
    {
        const auto primary = button.getComponentID() == "analyze-fix";
        const auto colour = !button.isEnabled() ? muted : primary ? canvas : ink;
        text(graphics, button.getButtonText(), button.getLocalBounds().reduced(5, 0), colour,
             font(15.0f, true), juce::Justification::centred);
    }

    void drawToggleButton(juce::Graphics& graphics, juce::ToggleButton& button,
                          bool highlighted, bool down) override
    {
        auto bounds = button.getLocalBounds().reduced(1);
        const auto selected = button.getToggleState();
        const auto focused = button.hasKeyboardFocus(true);
        const auto hoveredFill = highlighted || down ? field : well;
        plate(graphics, bounds.toFloat(), hoveredFill, focused ? ink : rim, 8.0f);
        const auto isLanguage = button.getComponentID() == "language";
        if (button.getComponentID() == "compare" || isLanguage)
        {
            bounds.reduce(4, 4);
            auto a = bounds.removeFromLeft(bounds.getWidth() / 2);
            a.removeFromRight(2);
            bounds.removeFromLeft(2);
            graphics.setColour(mintDim);
            graphics.fillRoundedRectangle((selected ? bounds : a).toFloat(), 5.0f);
            text(graphics, isLanguage ? "EN" : "A", a, selected ? muted : ink, font(13.0f, true), juce::Justification::centred);
            text(graphics, isLanguage ? "RU" : "B", bounds, selected ? ink : muted, font(13.0f, true), juce::Justification::centred);
            return;
        }

        auto label = bounds.reduced(12, 0);
        auto indicator = label.removeFromLeft(13);
        const auto isAi = button.getComponentID() == "beat-ai";
        const auto indicatorColour = isAi ? (selected ? mint : muted) : (selected ? amber : mint);
        graphics.setColour(indicatorColour);
        graphics.fillEllipse(static_cast<float>(indicator.getX()), static_cast<float>(indicator.getCentreY()) - 3.0f,
                             6.0f, 6.0f);
        text(graphics, button.getButtonText(), label, selected ? indicatorColour : ink, font(13.5f, true));
    }

    void drawComboBox(juce::Graphics& graphics, int width, int height, bool down,
                      int, int, int, int, juce::ComboBox& box) override
    {
        const auto bounds = juce::Rectangle<float>(0, 0, static_cast<float>(width), static_cast<float>(height)).reduced(1.0f);
        plate(graphics, bounds, down ? field.brighter(0.08f) : field, box.hasKeyboardFocus(true) ? mint : rim, 6.0f);
        const auto x = bounds.getRight() - 13.0f;
        const auto y = bounds.getCentreY();
        juce::Path chevron;
        chevron.startNewSubPath(x - 4.0f, y - 2.0f);
        chevron.lineTo(x, y + 2.0f);
        chevron.lineTo(x + 4.0f, y - 2.0f);
        graphics.setColour(muted);
        graphics.strokePath(chevron, juce::PathStrokeType(1.4f));
    }

    juce::Font getComboBoxFont(juce::ComboBox&) override { return font(14.0f, true); }

    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override
    {
        label.setFont(getComboBoxFont(box));
        label.setBounds(8, 0, box.getWidth() - 30, box.getHeight());
    }

    juce::Label* createSliderTextBox(juce::Slider& slider) override
    {
        auto* label = juce::LookAndFeel_V4::createSliderTextBox(slider);
        label->setFont(numberFont(14.0f));
        return label;
    }

    void drawLinearSlider(juce::Graphics& graphics, int x, int y, int width, int height,
                          float sliderPosition, float minPosition, float maxPosition,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override
    {
        if (style != juce::Slider::LinearHorizontal)
        {
            juce::LookAndFeel_V4::drawLinearSlider(graphics, x, y, width, height,
                                                   sliderPosition, minPosition, maxPosition, style, slider);
            return;
        }

        const auto start = static_cast<float>(x);
        const auto end = static_cast<float>(x + width);
        const auto position = std::clamp(sliderPosition, start, end);
        const auto middle = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
        graphics.setColour(rim);
        graphics.fillRoundedRectangle(start, middle - 2.0f, end - start, 4.0f, 2.0f);
        graphics.setColour(mintDim);
        graphics.fillRoundedRectangle(start, middle - 2.0f, position - start, 4.0f, 2.0f);
        graphics.setColour(slider.isMouseOverOrDragging() ? ink : mint);
        graphics.fillEllipse(position - 5.5f, middle - 5.5f, 11.0f, 11.0f);
        if (slider.hasKeyboardFocus(true))
        {
            graphics.setColour(ink);
            graphics.drawEllipse(position - 8.0f, middle - 8.0f, 16.0f, 16.0f, 1.0f);
        }
    }

    void drawProgressBar(juce::Graphics& graphics, juce::ProgressBar&, int width, int height,
                         double value, const juce::String&) override
    {
        const auto bounds = juce::Rectangle<float>(0, 0, static_cast<float>(width), static_cast<float>(height));
        graphics.setColour(rim);
        graphics.fillRoundedRectangle(bounds, 2.0f);
        graphics.setColour(mint);
        graphics.fillRoundedRectangle(bounds.withWidth(bounds.getWidth() * static_cast<float>(std::clamp(value, 0.0, 1.0))), 2.0f);
    }
};
}

AutoMasterEditor::AutoMasterEditor(AutoMasterAudioProcessor& processor)
    : AudioProcessorEditor(processor), owner(processor), deskLook(std::make_unique<DeskLook>()),
      targetBinding(owner.controls(), "target", target),
      intensityBinding(owner.controls(), "intensity", intensity),
      mixBinding(owner.controls(), "mix", mix),
      bypassBinding(owner.controls(), "bypass", bypass),
      compareBinding(owner.controls(), "bank", compare),
      beatAiBinding(owner.controls(), "beatAi", beatAi),
      languageBinding(owner.controls(), "enRu", language)
{
    setOpaque(true);
    setLookAndFeel(deskLook.get());
    const auto setupLabel = [this](juce::Label& label, const juce::String& value, float height, juce::Colour colour)
    {
        label.setText(value, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, colour);
        label.setFont(font(height));
        label.setBorderSize(juce::BorderSize<int>());
        addAndMakeVisible(label);
    };
    setupLabel(title, AUTOMASTER_PRODUCT_NAME, 32.0f, ink);
    auto brandFont = font(32.0f, true);
    brandFont.setExtraKerningFactor(0.06f);
    title.setFont(brandFont);
    setupLabel(profileLabel, "Reference profile", 12.5f, muted);
    setupLabel(timeLabel, "Analysis time", 12.5f, muted);
    setupLabel(targetLabel, "Target LUFS", 13.5f, ink);
    setupLabel(intensityLabel, "Intensity %", 13.5f, ink);
    setupLabel(mixLabel, "Wet mix %", 13.5f, ink);
    setupLabel(status, {}, 12.5f, muted);
    setupLabel(appliedProfile, {}, 12.0f, muted);
    appliedProfile.setJustificationType(juce::Justification::centredRight);

    for (std::size_t index = 0; index < levelValues.size(); ++index)
    {
        auto& label = levelValues[index];
        setupLabel(label, "--", 29.0f, ink);
        label.setTitle(juce::String(levelTitles[index]) + " " + levelUnits[index]);
        label.setFont(numberFont(29.0f));
    }
    for (std::size_t index = 0; index < measurementValues.size(); ++index)
    {
        auto& label = measurementValues[index];
        setupLabel(label, "--", 16.0f, ink);
        label.setTitle(juce::String("Captured ") + captureTitles[index] + " " + captureUnits[index]);
        label.setFont(numberFont(16.0f));
    }

    for (int index = 0; index < 3; ++index)
        profile.addItem(automaster::reference(index).name, index + 1);
    duration.addItem("8 s", 1);
    duration.addItem("15 s", 2);
    duration.addItem("30 s", 3);
    profileBinding = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        owner.controls(), "profile", profile);
    durationBinding = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        owner.controls(), "duration", duration);

    for (auto* slider : { &target, &intensity, &mix })
    {
        slider->setSliderStyle(juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 26);
    }

    int focusOrder = 0;
    const auto addControl = [this, &focusOrder](juce::Component& component, const char* id, const char* name)
    {
        component.setComponentID(id);
        component.setTitle(name);
        component.setWantsKeyboardFocus(true);
        component.setExplicitFocusOrder(++focusOrder);
        addAndMakeVisible(component);
    };
    addControl(beatAi, "beat-ai", "Adapt mastering to the analyzed beat");
    addControl(profile, "profile", "Reference profile");
    addControl(duration, "duration", "Analysis time");
    addControl(target, "target", "Target loudness in LUFS");
    addControl(intensity, "intensity", "Intensity percent");
    addControl(mix, "mix", "Wet mix percent");
    addControl(analyze, "analyze", "Analyze input");
    addControl(fix, "analyze-fix", "Analyze and apply mastering");
    addControl(compare, "compare", "Compare bank A or B");
    addControl(bypass, "bypass", "Bypass processing");
    addControl(language, "language", "Switch between English and Russian");
    progressBar.setPercentageDisplay(false);
    addChildComponent(progressBar);
    analyze.onClick = [this] { owner.requestAnalysis(false); timerCallback(); };
    fix.onClick = [this] { owner.requestAnalysis(true); timerCallback(); };
    language.onClick = [this] { updateLanguage(); timerCallback(); };

    changes.setMultiLine(true);
    changes.setReadOnly(true);
    changes.setCaretVisible(false);
    changes.setFont(numberFont(12.5f));
    changes.setIndents(8, 5);
    changes.setColour(juce::TextEditor::backgroundColourId, well);
    changes.setColour(juce::TextEditor::textColourId, ink);
    changes.setColour(juce::TextEditor::outlineColourId, rim);
    changes.setColour(juce::TextEditor::focusedOutlineColourId, mint);
    addControl(changes, "changes", "Applied changes");

    setResizable(true, true);
    setResizeLimits(820, 610, 1440, 930);
    setSize(1012, 680);
    updateLanguage();
    timerCallback();
    startTimerHz(15);
}

juce::String AutoMasterEditor::tr(const char* english, const char* russianText) const
{
    return juce::String::fromUTF8(russian ? russianText : english);
}

void AutoMasterEditor::updateLanguage()
{
    russian = language.getToggleState();
    profileLabel.setText(tr("Manual profile", u8"Ручной профиль"), juce::dontSendNotification);
    timeLabel.setText(tr("Analysis time", u8"Время анализа"), juce::dontSendNotification);
    targetLabel.setText(tr("Target LUFS", u8"Цель LUFS"), juce::dontSendNotification);
    intensityLabel.setText(tr("Intensity %", u8"Сила %"), juce::dontSendNotification);
    mixLabel.setText(tr("Wet mix %", u8"Обработка %"), juce::dontSendNotification);
    profile.setTitle(profileLabel.getText());
    duration.setTitle(timeLabel.getText());
    target.setTitle(targetLabel.getText());
    intensity.setTitle(intensityLabel.getText());
    mix.setTitle(mixLabel.getText());
    profile.changeItemText(1, tr("Modern Pop", u8"Современный поп"));
    profile.changeItemText(2, tr("EDM", u8"Электроника"));
    profile.changeItemText(3, tr("Hip-Hop", u8"Хип-хоп"));
    duration.changeItemText(1, tr("8 s", u8"8 с"));
    duration.changeItemText(2, tr("15 s", u8"15 с"));
    duration.changeItemText(3, tr("30 s", u8"30 с"));
    analyze.setButtonText(tr("Analyze", u8"Анализ"));
    fix.setButtonText(tr("Analyze & Fix", u8"Автомастеринг"));
    beatAi.setButtonText(tr("Beat AI", u8"ИИ для бита"));
    bypass.setButtonText(tr("Bypass", u8"Обход"));
    analyze.setTitle(analyze.getButtonText());
    fix.setTitle(fix.getButtonText());
    beatAi.setTitle(beatAi.getButtonText());
    bypass.setTitle(bypass.getButtonText());
    compare.setTitle(tr("Compare banks A and B", u8"Сравнить банки A и B"));
    language.setTitle(tr("Switch to Russian", u8"Переключить на английский"));
    changes.setTitle(tr("Processing chain", u8"Цепочка обработки"));
    for (std::size_t index = 0; index < levelTitles.size(); ++index)
        levelValues[index].setTitle(tr(levelTitles[index], levelTitlesRu[index]));
    for (std::size_t index = 0; index < captureTitles.size(); ++index)
        measurementValues[index].setTitle(tr(captureTitles[index], captureTitlesRu[index]));
    repaint();
}

AutoMasterEditor::~AutoMasterEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

void AutoMasterEditor::resized()
{
    auto content = getLocalBounds().reduced(22, 16);
    header = content.removeFromTop(50);
    auto headerControls = header.reduced(0, 7);
    language.setBounds(headerControls.removeFromRight(76));
    headerControls.removeFromRight(8);
    bypass.setBounds(headerControls.removeFromRight(96));
    headerControls.removeFromRight(8);
    compare.setBounds(headerControls.removeFromRight(90));
    headerControls.removeFromRight(14);
    title.setBounds(headerControls.withTrimmedLeft(52));
    content.removeFromTop(16);

    auto right = content.removeFromRight(std::clamp(content.getWidth() * 35 / 100, 304, 382));
    content.removeFromRight(14);
    setupPanel = right.removeFromTop(332);
    right.removeFromTop(14);
    changesPanel = right;

    auto levelRow = content.removeFromBottom(106);
    content.removeFromBottom(14);
    spectrumPanel = content;
    auto spectrumContent = spectrumPanel.reduced(16);
    spectrumContent.removeFromTop(39);
    measurementArea = spectrumContent.removeFromBottom(55);
    spectrumContent.removeFromBottom(10);
    spectrumArea = spectrumContent;

    auto measurements = measurementArea;
    const auto measurementWidth = measurements.getWidth() / static_cast<int>(measurementValues.size());
    for (auto& value : measurementValues)
    {
        const auto metric = measurements.removeFromLeft(measurementWidth).reduced(8, 4);
        value.setBounds(metric.withTrimmedTop(19).withHeight(24));
    }

    const auto levelWidth = (levelRow.getWidth() - 20) / 3;
    for (std::size_t index = 0; index < levelCards.size(); ++index)
    {
        levelCards[index] = index + 1 == levelCards.size() ? levelRow : levelRow.removeFromLeft(levelWidth);
        if (index + 1 != levelCards.size())
            levelRow.removeFromLeft(10);
        levelValues[index].setBounds(levelCards[index].reduced(12, 0).withTrimmedTop(34).withHeight(33));
    }

    auto controls = setupPanel.reduced(15, 13);
    beatAi.setBounds(controls.removeFromTop(28).removeFromRight(116));
    controls.removeFromTop(5);
    auto pickers = controls.removeFromTop(51);
    auto timeBox = pickers.removeFromRight(99);
    pickers.removeFromRight(10);
    profileLabel.setBounds(pickers.removeFromTop(18));
    profile.setBounds(pickers);
    timeLabel.setBounds(timeBox.removeFromTop(18));
    duration.setBounds(timeBox);
    controls.removeFromTop(9);

    const auto controlRow = [&controls](juce::Label& label, juce::Slider& slider)
    {
        auto row = controls.removeFromTop(37);
        label.setBounds(row.removeFromLeft(94));
        slider.setBounds(row);
    };
    controlRow(targetLabel, target);
    controlRow(intensityLabel, intensity);
    controlRow(mixLabel, mix);

    controls.removeFromTop(8);
    auto actions = controls.removeFromTop(38);
    analyze.setBounds(actions.removeFromLeft(95));
    actions.removeFromLeft(8);
    fix.setBounds(actions);
    controls.removeFromTop(5);
    status.setBounds(controls.removeFromTop(24));
    progressBar.setBounds(controls.removeFromTop(4));

    auto corrections = changesPanel.reduced(15, 13);
    appliedProfile.setBounds(corrections.removeFromTop(28).removeFromRight(116));
    changes.setBounds(corrections);
}

void AutoMasterEditor::paint(juce::Graphics& graphics)
{
    graphics.fillAll(canvas);
    const auto badge = header.withSize(39, 39).withCentre({ header.getX() + 19, header.getCentreY() });
    plate(graphics, badge.toFloat(), surface, rim, 9.0f);
    graphics.setColour(mint);
    const auto glyph = badge.getCentre().toFloat();
    constexpr std::array<float, 5> heights { 6, 12, 20, 14, 8 };
    for (std::size_t index = 0; index < heights.size(); ++index)
        graphics.fillRoundedRectangle(glyph.x - 11.0f + static_cast<float>(index) * 5.0f,
                                      glyph.y - heights[index] * 0.5f, 2.5f, heights[index], 1.0f);

    for (const auto& bounds : { spectrumPanel, setupPanel, changesPanel })
        plate(graphics, bounds.toFloat(), surface, rim, 11.0f);

    text(graphics, tr("Mastering", u8"Мастеринг"), setupPanel.reduced(15, 13).withHeight(28), ink, font(17.0f, true));
    text(graphics, tr("Processing chain", u8"Цепочка обработки"), changesPanel.reduced(15, 13).withHeight(25), ink, font(17.0f, true));
    drawSpectrum(graphics);
    drawLevels(graphics);
}

void AutoMasterEditor::drawSpectrum(juce::Graphics& graphics) const
{
    auto heading = spectrumPanel.reduced(16).withHeight(23);
    auto guide = heading.removeFromRight(124);
    auto measured = heading.removeFromRight(69);
    text(graphics, tr("Spectrum", u8"Спектр"), heading.removeFromLeft(96), ink, font(19.0f, true));
    text(graphics, tr("Relative dB", u8"Отн. дБ"), heading, muted, font(12.0f));
    graphics.setColour(mint);
    graphics.fillEllipse(static_cast<float>(measured.getX()), static_cast<float>(measured.getCentreY()) - 3.0f, 6.0f, 6.0f);
    text(graphics, tr("Input", u8"Вход"), measured.withTrimmedLeft(11), muted, font(12.0f));
    graphics.setColour(amber);
    graphics.drawHorizontalLine(guide.getCentreY(), static_cast<float>(guide.getX()), static_cast<float>(guide.getX() + 9));
    const auto adaptive = beatAi.getToggleState();
    text(graphics, adaptive ? tr("Typical beat", u8"Типичный спектр") : tr("Profile tilt", u8"Профиль"),
         guide.withTrimmedLeft(15), muted, font(12.0f));

    plate(graphics, spectrumArea.toFloat(), well, rim);
    auto plot = spectrumArea.reduced(11, 12);
    auto frequencies = plot.removeFromBottom(18);
    plot.removeFromBottom(4);
    auto decibelAxis = plot.removeFromLeft(29);
    frequencies.removeFromLeft(29);

    const auto x = [&plot](std::size_t band)
    {
        return static_cast<float>(plot.getX()) + (static_cast<float>(band) + 0.5f)
              * static_cast<float>(plot.getWidth()) / static_cast<float>(automaster::bandCount);
    };
    const auto y = [&plot](double db)
    {
        return static_cast<float>(plot.getY()) + static_cast<float>(std::clamp(-db / 48.0, 0.0, 1.0))
              * static_cast<float>(plot.getHeight());
    };

    for (int db = 0; db >= -48; db -= 12)
    {
        const auto lineY = static_cast<int>(std::lround(y(db)));
        graphics.setColour(grid);
        graphics.drawHorizontalLine(lineY, static_cast<float>(plot.getX()), static_cast<float>(plot.getRight()));
        auto axisLabel = decibelAxis.withY(lineY - 7).withHeight(14).withTrimmedRight(6);
        text(graphics, juce::String(db), axisLabel, muted, numberFont(11.0f), juce::Justification::centredRight);
    }
    for (const auto band : { 0u, 5u, 10u, 15u, 21u, 27u })
    {
        const auto lineX = static_cast<int>(std::lround(x(band)));
        graphics.setColour(grid);
        graphics.drawVerticalLine(lineX, static_cast<float>(plot.getY()), static_cast<float>(plot.getBottom()));
        const auto left = std::clamp(lineX - 25, frequencies.getX(), frequencies.getRight() - 50);
        text(graphics, frequencyText(automaster::bandFrequency(band), russian), frequencies.withX(left).withWidth(50),
             muted, font(11.5f), juce::Justification::centred);
    }

    if (displayState.latest.valid)
    {
        const auto& spectrum = displayState.latest.spectrum;
        const auto loudest = *std::max_element(spectrum.begin(), spectrum.end());
        const auto step = static_cast<float>(plot.getWidth()) / static_cast<float>(spectrum.size());
        const auto bottom = static_cast<float>(plot.getBottom());
        juce::Path contour;
        juce::Path bars;
        for (std::size_t band = 0; band < spectrum.size(); ++band)
        {
            const auto barX = x(band);
            const auto barY = y(spectrum[band] - loudest);
            if (bottom > barY)
                bars.addRoundedRectangle(barX - step * 0.33f, barY, step * 0.66f, bottom - barY, 2.0f);
            if (band == 0)
                contour.startNewSubPath(barX, barY);
            else
                contour.lineTo(barX, barY);
        }
        graphics.setGradientFill(juce::ColourGradient(mintDim, 0.0f, static_cast<float>(plot.getY()),
                                                       field, 0.0f, bottom, false));
        graphics.fillPath(bars);
        graphics.setColour(mint);
        graphics.strokePath(contour, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved));

        // Спектр и профиль показаны в относительных дБ от максимума каждой кривой.
        const auto tilt = automaster::reference(profile.getSelectedItemIndex()).tiltPerOctave;
        juce::Path profileCurve;
        const auto& captured = displayState.latest.beat;
        if (!adaptive || captured.spectralFrames > 0)
        {
            const auto guideAt = [&](std::size_t band)
            {
                return adaptive ? captured.typicalSpectrum[band]
                                : tilt * std::log2(automaster::bandFrequency(band) / automaster::bandFrequency(0));
            };
            profileCurve.startNewSubPath(x(0), y(guideAt(0)));
            for (std::size_t band = 1; band < spectrum.size(); ++band)
                profileCurve.lineTo(x(band), y(guideAt(band)));
        }
        constexpr float dash[] { 5.0f, 4.0f };
        juce::Path dashed;
        juce::PathStrokeType(1.2f).createDashedStroke(dashed, profileCurve, dash, 2);
        graphics.setColour(amber);
        graphics.fillPath(dashed);
    }
    else
    {
        auto hint = plot.withSizeKeepingCentre(std::min(266, plot.getWidth() - 16), 39);
        plate(graphics, hint.toFloat(), surface, rim, 6.0f);
        text(graphics, tr("Spectrum appears after analysis", u8"Спектр появится после анализа"), hint.reduced(9, 0), muted, font(14.0f),
             juce::Justification::centred);
    }

    const auto cellWidth = measurementArea.getWidth() / static_cast<int>(captureTitles.size());
    auto measurementRow = measurementArea;
    for (std::size_t index = 0; index < captureTitles.size(); ++index)
    {
        auto cell = measurementRow.removeFromLeft(cellWidth);
        if (index != 0)
        {
            graphics.setColour(rim);
            graphics.drawVerticalLine(cell.getX(), static_cast<float>(cell.getY() + 5), static_cast<float>(cell.getBottom() - 6));
        }
        text(graphics, tr(captureTitles[index], captureTitlesRu[index]), cell.reduced(8, 4).withHeight(16), muted, font(12.0f));
    }
}

void AutoMasterEditor::drawLevels(juce::Graphics& graphics) const
{
    const std::array values { displayState.inputLUFS, displayState.outputLUFS, displayState.outputPeak };
    for (std::size_t index = 0; index < levelCards.size(); ++index)
    {
        const auto bounds = levelCards[index];
        plate(graphics, bounds.toFloat(), surface, rim, 10.0f);
        auto interior = bounds.reduced(12, 10);
        auto legend = interior.removeFromTop(18);
        auto units = legend.removeFromRight(50);
        text(graphics, tr(levelTitles[index], levelTitlesRu[index]), legend, ink, font(14.0f, true));
        text(graphics, levelUnits[index], units, muted, numberFont(10.5f), juce::Justification::centredRight);

        const auto meter = interior.removeFromBottom(6);
        const auto peak = index == 2;
        const auto lower = peak ? -36.0 : -48.0;
        const auto upper = peak ? 1.0 : -5.0;
        const auto fraction = std::clamp((values[index] - lower) / (upper - lower), 0.0, 1.0);
        constexpr int segments = 22;
        const auto width = static_cast<float>(meter.getWidth()) / segments;
        for (int segment = 0; segment < segments; ++segment)
        {
            const auto ratio = static_cast<double>(segment) / segments;
            const auto hot = peak && lower + ratio * (upper - lower) > -5.0;
            graphics.setColour(fraction > ratio ? (hot ? amber : mint) : field);
            graphics.fillRoundedRectangle(static_cast<float>(meter.getX()) + static_cast<float>(segment) * width,
                                          static_cast<float>(meter.getY()), width - 1.4f,
                                          static_cast<float>(meter.getHeight()), 1.25f);
        }
    }
}

juce::String AutoMasterEditor::changeList(const AutoMasterAudioProcessor::Display& snapshot) const
{
    const auto& plan = snapshot.plan;
    if (!plan.valid)
        return tr("Run Analyze & Fix to apply settings to this bank.",
                  u8"Запусти автомастеринг, чтобы применить обработку к этому банку.");

    const auto amount = intensity.getValue() * 0.01;
    if (amount == 0.0 || mix.getValue() == 0.0 || bypass.getToggleState())
        return tr("Processing paused. This bank keeps its settings.",
                  u8"Обработка на паузе. Настройки банка сохранены.");

    const auto targetValue = target.getValue();
    const auto effective = plan.outputTarget(targetValue);
    const auto makeup = plan.makeupDb(targetValue, amount) + snapshot.makeupCorrection;
    juce::String list;
    if (effective < targetValue - 0.05)
        list << tr("Target for dynamics   ", u8"Цель по динамике  ") << level(effective, "LUFS") << "\n";
    if (std::abs(plan.trim * amount) >= 0.05)
        list << tr("Input trim   ", u8"Вход         ") << signedDb(plan.trim * amount) << "\n";
    for (std::size_t band = 0; band < plan.eq.size(); ++band)
    {
        const auto gain = std::round(plan.eq[band] * amount * 2.0) * 0.5;
        if (gain != 0.0)
            list << "EQ " << frequencyText(automaster::eqFrequencies[band], russian).paddedRight(' ', 10)
                 << signedDb(gain) << "\n";
    }
    if (plan.ratio > 1.0)
    {
        list << tr("Compression  ", u8"Компрессор   ") << juce::String(1.0 + (plan.ratio - 1.0) * amount, 2)
             << ":1 / " << level(plan.threshold, "dBFS") << "\n";
        if (snapshot.learnedProfile == automaster::beatAiMode)
            list << tr("Attack/release ", u8"Атака/восст.   ") << juce::String(plan.attackMs, 0) << " / "
                 << juce::String(plan.releaseMs, 0) << tr(" ms\n", u8" мс\n");
    }
    if (plan.bassMono * amount >= 0.005)
        list << tr("Bass centering ", u8"Бас в центр  ") << juce::String(plan.bassMono * amount * 100.0, 0) << "%\n";
    if (plan.side * amount >= 0.005)
        list << tr("Stereo Side  +", u8"Ширина Side  +") << juce::String(plan.side * amount * 100.0, 0) << "%\n";
    if (std::abs(makeup) >= 0.05)
        list << tr("Auto makeup  ", u8"Выход        ") << signedDb(makeup) << "\n";
    list << tr("Peak guard   ", u8"Защита пиков ") << level(automaster::limiterCeiling, "dBTP");
    return list;
}

void AutoMasterEditor::timerCallback()
{
    displayState = owner.display();
    if (russian != language.getToggleState())
        updateLanguage();
    progress = displayState.busy ? displayState.progress : 0.0;
    progressBar.setVisible(displayState.busy);
    analyze.setEnabled(!displayState.busy);
    fix.setEnabled(!displayState.busy);
    const auto bank = displayState.bank == 0 ? juce::String("A") : juce::String("B");
    compare.setButtonText(tr("Bank ", u8"Банк ") + bank);
    profile.setEnabled(!beatAi.getToggleState());
    auto applied = tr("Bank ", u8"Банк ") + bank;
    if (displayState.plan.valid)
        applied = displayState.learnedProfile == automaster::beatAiMode ? beatAi.getButtonText()
                 : profile.getItemText(displayState.learnedProfile);
    appliedProfile.setText(applied, juce::dontSendNotification);

    juce::String message;
    auto messageColour = muted;
    if (displayState.busy)
        message = tr("Listening  ", u8"Слушаю бит  ") + juce::String(100.0 * progress, 0) + "%";
    else if (displayState.analyzed && !displayState.latest.valid)
    {
        message = tr("No audio. Play the beat and try again.", u8"Нет сигнала. Включи бит и повтори.");
        messageColour = amber;
    }
    else if (bypass.getToggleState())
    {
        message = tr("Bypass is on", u8"Обход включён");
        messageColour = amber;
    }
    else if (displayState.fixed && displayState.plan.valid)
    {
        message = tr("Processing applied to Bank ", u8"Обработка применена к банку ") + bank;
        messageColour = mint;
    }
    else
        message = tr("Play the beat, then analyze.", u8"Включи бит и нажми «Анализ».");
    status.setColour(juce::Label::textColourId, messageColour);
    status.setText(message, juce::dontSendNotification);

    const std::array meters { displayState.inputLUFS, displayState.outputLUFS, displayState.outputPeak };
    for (std::size_t index = 0; index < meters.size(); ++index)
    {
        levelValues[index].setText(hasLevel(meters[index]) ? juce::String(meters[index], 1) : "--",
                                   juce::dontSendNotification);
        repaint(levelCards[index]);
    }
    levelValues[2].setColour(juce::Label::textColourId,
                              displayState.outputPeak > automaster::limiterCeiling ? alert : ink);

    const auto& measured = displayState.latest;
    const std::array readings { level(measured.loudness, "LUFS-I"), level(measured.truePeak, "dBTP"),
                                level(measured.crest, "dB"), juce::String(measured.correlation, 2),
                                juce::String(measured.width * 100.0, 0) + "%" };
    for (std::size_t index = 0; index < readings.size(); ++index)
        measurementValues[index].setText(measured.valid ? readings[index] : "--", juce::dontSendNotification);

    const auto list = changeList(displayState);
    if (changes.getText() != list)
        changes.setText(list, false);
    repaint(spectrumArea);
}
