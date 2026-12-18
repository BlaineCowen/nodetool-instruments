#pragma once

#include "BrassProcessor.h"
#include <juce_audio_utils/juce_audio_utils.h>

class BrassPhaseVisualizer final : public juce::Component
{
public:
    void setTelemetry(const physix_brass::BrassTelemetry& t)
    {
        telemetry_ = t;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour(juce::Colour(0xff141923));
        g.fillRoundedRectangle(b, 8.0f);
        g.setColour(juce::Colour(0xff273042));
        g.drawRoundedRectangle(b.reduced(0.5f), 8.0f, 1.0f);

        auto area = b.reduced(12.0f, 9.0f);
        auto hdr  = area.removeFromTop(20.0f);
        g.setColour(juce::Colour(0xfff5f0e1));
        g.setFont(juce::FontOptions(12.5f, juce::Font::bold));
        g.drawText("Bore Pressure / Lip-Reed Phase Scope (p_b vs y_lip)", hdr, juce::Justification::centredLeft);

        auto badge = hdr.removeFromRight(92.0f).reduced(0.0f, 2.0f);
        const bool active = telemetry_.activeVoices > 0;
        g.setColour(active ? juce::Colour(0xffeab308) : juce::Colour(0xff334155));
        g.fillRoundedRectangle(badge, 4.0f);
        g.setColour(active ? juce::Colour(0xff0e1118) : juce::Colour(0xffcbd5e1));
        g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
        g.drawText(active ? "RESONATING" : "IDLE", badge, juce::Justification::centred);

        const float cx = area.getCentreX();
        const float cy = area.getCentreY();
        g.setColour(juce::Colour(0xff222a3a));
        g.drawHorizontalLine(static_cast<int>(cy), area.getX(), area.getRight());
        g.drawVerticalLine(static_cast<int>(cx), area.getY(), area.getBottom());

        // Subtle pressure history waveform strip in background
        juce::Path pStrip;
        const int n = static_cast<int>(telemetry_.pressureHistory.size());
        for (int i = 0; i < n; ++i)
        {
            const float x = area.getX() + static_cast<float>(i) / static_cast<float>(n - 1) * area.getWidth();
            const float y = cy - std::clamp(telemetry_.pressureHistory[static_cast<size_t>(i)] * 0.65f, -1.0f, 1.0f) * (area.getHeight() * 0.42f);
            if (i == 0) pStrip.startNewSubPath(x, y);
            else        pStrip.lineTo(x, y);
        }
        g.setColour(juce::Colour(0x44f97316));
        g.strokePath(pStrip, juce::PathStrokeType(1.4f));

        // Phase portrait (Bore Pressure vs Lip/Reed Displacement)
        juce::Path phase;
        for (int i = 0; i < n; ++i)
        {
            const float x = cx + std::clamp(telemetry_.pressureHistory[static_cast<size_t>(i)] * 0.72f, -1.0f, 1.0f) * (area.getWidth() * 0.44f);
            const float y = cy - std::clamp((telemetry_.lipHistory[static_cast<size_t>(i)] - 0.15f) * 1.15f, -1.0f, 1.0f) * (area.getHeight() * 0.42f);
            if (i == 0) phase.startNewSubPath(x, y);
            else        phase.lineTo(x, y);
        }
        g.setColour(juce::Colour(0xffeab308));
        g.strokePath(phase, juce::PathStrokeType(2.0f));
    }

private:
    physix_brass::BrassTelemetry telemetry_{};
};

class BellScopeVisualizer final : public juce::Component
{
public:
    void setTelemetry(const physix_brass::BrassTelemetry& t)
    {
        telemetry_ = t;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour(juce::Colour(0xff141923));
        g.fillRoundedRectangle(b, 8.0f);
        g.setColour(juce::Colour(0xff273042));
        g.drawRoundedRectangle(b.reduced(0.5f), 8.0f, 1.0f);

        auto area = b.reduced(12.0f, 9.0f);
        auto hdr  = area.removeFromTop(20.0f);
        g.setColour(juce::Colour(0xfff5f0e1));
        g.setFont(juce::FontOptions(12.5f, juce::Font::bold));
        g.drawText("Bell Radiation Output Oscilloscope (Webster Flare)", hdr, juce::Justification::centredLeft);

        const float midY = area.getCentreY();
        g.setColour(juce::Colour(0xff222a3a));
        g.drawHorizontalLine(static_cast<int>(midY), area.getX(), area.getRight());

        juce::Path p;
        const int n = static_cast<int>(telemetry_.scopeSamples.size());
        for (int i = 0; i < n; ++i)
        {
            const float x = area.getX() + static_cast<float>(i) / static_cast<float>(n - 1) * area.getWidth();
            const float y = midY - std::clamp(telemetry_.scopeSamples[static_cast<size_t>(i)], -1.0f, 1.0f) * (area.getHeight() * 0.45f);
            if (i == 0) p.startNewSubPath(x, y);
            else        p.lineTo(x, y);
        }
        g.setColour(juce::Colour(0xfff97316));
        g.strokePath(p, juce::PathStrokeType(2.0f));
    }

private:
    physix_brass::BrassTelemetry telemetry_{};
};

// Keyboard that tints the keyswitch range (one key per named articulation)
// and marks the articulation currently selected.
class KeyswitchKeyboard final : public juce::MidiKeyboardComponent
{
public:
    using juce::MidiKeyboardComponent::MidiKeyboardComponent;

    void setKeyswitches(bool enabled, int base, int active)
    {
        if (enabled != enabled_ || base != base_ || active != active_)
        {
            enabled_ = enabled; base_ = base; active_ = active;
            repaint();
        }
    }

    void drawWhiteNote(int note, juce::Graphics& g, juce::Rectangle<float> area,
                       bool isDown, bool isOver, juce::Colour line, juce::Colour text) override
    {
        juce::MidiKeyboardComponent::drawWhiteNote(note, g, area, isDown, isOver, line, text);
        tint(note, g, area, 0.55f);
    }

    void drawBlackNote(int note, juce::Graphics& g, juce::Rectangle<float> area,
                       bool isDown, bool isOver, juce::Colour fill) override
    {
        juce::MidiKeyboardComponent::drawBlackNote(note, g, area, isDown, isOver, fill);
        tint(note, g, area, 0.75f);
    }

private:
    void tint(int note, juce::Graphics& g, juce::Rectangle<float> area, float alpha)
    {
        if (!enabled_ || note < base_ || note >= base_ + physix_brass::kNumNamedArts)
            return;
        const bool sel = (note - base_) == active_;
        g.setColour((sel ? juce::Colour(0xffeab308) : juce::Colour(0xff2563eb)).withAlpha(sel ? 0.85f : alpha * 0.5f));
        g.fillRect(area.reduced(1.0f));
    }

    bool enabled_ = true;
    int  base_    = 0;
    int  active_  = 0;
};

class PhysixBrassAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                              private juce::Timer
{
public:
    explicit PhysixBrassAudioProcessorEditor(PhysixBrassAudioProcessor&);
    ~PhysixBrassAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    struct KnobControl
    {
        juce::Slider slider;
        juce::Label  label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    void initKnob(KnobControl& k, const juce::String& paramId, const juce::String& title, const juce::String& suffix = {});

    PhysixBrassAudioProcessor& processor_;

    juce::ComboBox presetBox_;
    juce::ComboBox instBox_;
    juce::Label    telemetryLabel_;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> instAttach_;

    BrassPhaseVisualizer phaseVis_;
    BellScopeVisualizer  scopeVis_;

    KnobControl kBreath_, kLip_, kCuivre_, kEnsemble_;
    KnobControl kAttack_, kRelease_, kVibRate_, kVibDepth_;
    KnobControl kFlare_, kSlide_, kRoomMix_, kMaster_;

    // Articulation continuum strip
    juce::ComboBox artABox_, artBBox_;
    juce::Slider   blendSlider_, muteSlider_, wahSlider_, velBlendSlider_, velDynSlider_, velAtkSlider_, atkHardSlider_;
    juce::Label    artLabel_, muteLabel_, wahLabel_, velBlendLabel_, velDynLabel_, velAtkLabel_, atkHardLabel_, customTitle_;
    juce::Label    velTongueTitle_;
    // One click: velocity sets only the attack, CC1/CC2 (a breath controller) the dynamics.
    juce::TextButton breathBtn_{ "Breath controller" };
    juce::TooltipWindow tooltipWindow_{ this, 600 };
    juce::ToggleButton ksToggle_{ "Keyswitches C-1+" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> artAAttach_, artBAttach_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>   blendAttach_, muteAttach_, wahAttach_, velBlendAttach_, velDynAttach_, velAtkAttach_, atkHardAttach_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>   ksAttach_;
    std::array<KnobControl, physix_brass::kNumArtDims> customKnobs_;
    juce::Rectangle<int> artStrip_;

    // MIDI Transport bar
    juce::TextButton   loadMidiBtn_{ "Load MIDI..." };
    juce::TextButton   playPauseBtn_{ "Play" };
    juce::TextButton   stopMidiBtn_{ "Stop" };
    juce::ToggleButton loopMidiBtn_{ "Loop" };
    juce::Slider       seekSlider_;
    juce::Label        timeLabel_;
    std::unique_ptr<juce::FileChooser> fileChooser_;
    bool               isSeeking_ = false;

    KeyswitchKeyboard keyboard_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PhysixBrassAudioProcessorEditor)
};
