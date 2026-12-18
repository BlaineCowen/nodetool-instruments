#include "BrassEditor.h"

PhysixBrassAudioProcessorEditor::PhysixBrassAudioProcessorEditor(PhysixBrassAudioProcessor& p)
    : AudioProcessorEditor(&p),
      processor_(p),
      keyboard_(p.getKeyboardState(), juce::MidiKeyboardComponent::horizontalKeyboard)
{
    auto& apvts = processor_.getAPVTS();

    for (int i = 0; i < processor_.getNumPrograms(); ++i)
        presetBox_.addItem(processor_.getProgramName(i), i + 1);
    presetBox_.setSelectedId(processor_.getCurrentProgram() + 1, juce::dontSendNotification);
    presetBox_.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff171d2a));
    presetBox_.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xffeab308));
    presetBox_.setColour(juce::ComboBox::textColourId, juce::Colour(0xfffef3c7));
    presetBox_.onChange = [this]
    {
        const int idx = presetBox_.getSelectedId() - 1;
        if (idx >= 0) processor_.setCurrentProgram(idx);
    };
    addAndMakeVisible(presetBox_);

    instBox_.addItemList({
        "Brass Ensemble (Auto-Split)",
        "French Horn",
        "Orchestral Trumpet",
        "Tenor Slide Trombone",
        "Orchestral Clarinet",
        "Concert Air-Jet Flute"
    }, 1);
    instBox_.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff171d2a));
    instBox_.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xfff97316));
    instBox_.setColour(juce::ComboBox::textColourId, juce::Colour(0xfff5f0e1));
    addAndMakeVisible(instBox_);
    instAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "instrument", instBox_);

    telemetryLabel_.setFont(juce::FontOptions(11.5f));
    telemetryLabel_.setColour(juce::Label::textColourId, juce::Colour(0xffcbd5e1));
    telemetryLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(telemetryLabel_);

    addAndMakeVisible(phaseVis_);
    addAndMakeVisible(scopeVis_);

    initKnob(kBreath_,   "breathPressure", "Breath Press", "");
    initKnob(kLip_,      "lipTension",     "Lip / Reed", "");
    initKnob(kCuivre_,   "cuivreDrive",    "Cuivre Drive", "");
    initKnob(kEnsemble_, "ensembleSpread", "Ensemble", "");

    initKnob(kAttack_,   "attackSec",      "Attack", " s");
    initKnob(kRelease_,  "releaseSec",     "Release", " s");
    initKnob(kVibRate_,  "vibratoRate",    "Vib Rate", " Hz");
    initKnob(kVibDepth_, "vibratoDepth",   "Vib Depth", " st");

    initKnob(kFlare_,    "flareBright",    "Bell Flare", "");
    initKnob(kSlide_,    "slideGlideSec",  "Slide Glide", " s");
    initKnob(kRoomMix_,  "roomMix",        "Concert Hall", "");
    initKnob(kMaster_,   "masterGain",     "Master Gain", "");

    // --- Articulation continuum strip ---
    auto styleCombo = [](juce::ComboBox& c, juce::Colour outline)
    {
        c.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff171d2a));
        c.setColour(juce::ComboBox::outlineColourId, outline);
        c.setColour(juce::ComboBox::textColourId, juce::Colour(0xfff5f0e1));
    };
    for (auto* box : { &artABox_, &artBBox_ })
    {
        for (int i = 0; i < physix_brass::kNumNamedArts; ++i)
        {
            const auto n = physix_brass::kNamedArts[static_cast<size_t>(i)].name;
            box->addItem(juce::String(n.data(), n.size()), i + 1);
        }
        styleCombo(*box, juce::Colour(0xff38bdf8));
        addAndMakeVisible(*box);
    }
    artAAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "artA", artABox_);
    artBAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "artB", artBBox_);

    auto styleBar = [this](juce::Slider& s, juce::Colour c)
    {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 46, 18);
        s.setColour(juce::Slider::trackColourId, c);
        s.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff1e293b));
        s.setColour(juce::Slider::thumbColourId, juce::Colour(0xffeab308));
        s.setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xfff5f0e1));
        s.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible(s);
    };
    styleBar(blendSlider_, juce::Colour(0xff38bdf8));
    styleBar(muteSlider_, juce::Colour(0xffa78bfa));
    styleBar(wahSlider_, juce::Colour(0xffa78bfa));
    styleBar(velBlendSlider_, juce::Colour(0xff38bdf8));
    styleBar(velDynSlider_, juce::Colour(0xfff97316));
    styleBar(velAtkSlider_, juce::Colour(0xfff97316));
    styleBar(atkHardSlider_, juce::Colour(0xfff97316));
    blendAttach_    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "artBlend", blendSlider_);
    muteAttach_     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "muteMorph", muteSlider_);
    wahAttach_      = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "wah", wahSlider_);
    velBlendAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "velToBlend", velBlendSlider_);
    velDynAttach_   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "velToDynamics", velDynSlider_);
    velAtkAttach_   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "velToAttack", velAtkSlider_);
    atkHardAttach_  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "attackHardness", atkHardSlider_);

    auto styleLabel = [this](juce::Label& l, const juce::String& text)
    {
        l.setText(text, juce::dontSendNotification);
        l.setFont(juce::FontOptions(11.5f));
        l.setColour(juce::Label::textColourId, juce::Colour(0xffcbd5e1));
        addAndMakeVisible(l);
    };
    styleLabel(artLabel_, "");
    artLabel_.setColour(juce::Label::textColourId, juce::Colour(0xfffde68a));
    styleLabel(muteLabel_, "Mute  open / straight / cup / harmon  (CC22)");
    styleLabel(wahLabel_, "Wah  (CC23)");
    styleLabel(velBlendLabel_, "Velocity -> blend");
    styleLabel(velTongueTitle_, "VELOCITY & TONGUE");
    velTongueTitle_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    velTongueTitle_.setColour(juce::Label::textColourId, juce::Colour(0xfffb923c));
    styleLabel(velDynLabel_, "Vel -> dynamics");
    styleLabel(velAtkLabel_, "Vel -> attack");
    styleLabel(atkHardLabel_, juce::String::fromUTF8("Tongue  d \xe2\x86\x94 t  (CC28)"));
    velDynSlider_.setTooltip("How much velocity sets the dynamics. At 0 every note blows at mf and CC1/CC2 set the dynamics.");
    velAtkSlider_.setTooltip("How much velocity sets the tongue: soft keys play a \"d\", hard keys a \"t\".");
    atkHardSlider_.setTooltip("Lighter (d) or harder (t) tongue on every note. CC28: 0 = lightest d, 64 = as played, 127 = hardest t.");
    atkHardSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 18);

    breathBtn_.setClickingTogglesState(false);
    breathBtn_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff1e293b));
    breathBtn_.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffc2410c));
    breathBtn_.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffcbd5e1));
    breathBtn_.setColour(juce::TextButton::textColourOnId, juce::Colour(0xfffff7ed));
    breathBtn_.setTooltip("Breath controller setup: velocity no longer sets the dynamics, so CC2 (breath) or CC1 does. Click again to undo.");
    breathBtn_.onClick = [this]
    {
        if (auto* prm = processor_.getAPVTS().getParameter("velToDynamics"))
        {
            const bool on = prm->getValue() < 0.005f;
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(on ? 1.0f : 0.0f);
            prm->endChangeGesture();
        }
    };
    addAndMakeVisible(breathBtn_);
    styleLabel(customTitle_, "CUSTOM ARTICULATION AXES");
    customTitle_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    customTitle_.setColour(juce::Label::textColourId, juce::Colour(0xff94a3b8));

    ksToggle_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffe2e8f0));
    addAndMakeVisible(ksToggle_);
    ksAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "keyswitches", ksToggle_);

    for (size_t i = 0; i < physix_brass::kNumArtDims; ++i)
    {
        const auto& d = physix_brass::kArtDims[i];
        initKnob(customKnobs_[i], "art_" + juce::String(d.id.data(), d.id.size()), juce::String(d.name.data(), d.name.size()));
        customKnobs_[i].slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 44, 14);
        customKnobs_[i].slider.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xff38bdf8));
        customKnobs_[i].label.setFont(juce::FontOptions(10.0f));
    }

    // MIDI Transport Bar
    auto styleBtn = [](juce::TextButton& b, juce::Colour bg)
    {
        b.setColour(juce::TextButton::buttonColourId, bg);
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xfff8fafc));
    };

    styleBtn(loadMidiBtn_, juce::Colour(0xffb45309));
    loadMidiBtn_.onClick = [this]
    {
        fileChooser_ = std::make_unique<juce::FileChooser>(
            "Load MIDI File (.mid)",
            juce::File::getSpecialLocation(juce::File::userHomeDirectory),
            "*.mid;*.midi");
        juce::Component::SafePointer<PhysixBrassAudioProcessorEditor> safeThis(this);
        fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeThis](const juce::FileChooser& fc)
            {
                if (safeThis == nullptr)
                    return;
                const auto f = fc.getResult();
                if (f.existsAsFile() && safeThis->processor_.getMidiPlayer().loadFile(f))
                    safeThis->processor_.getMidiPlayer().play();
            });
    };
    addAndMakeVisible(loadMidiBtn_);

    styleBtn(playPauseBtn_, juce::Colour(0xff059669));
    playPauseBtn_.onClick = [this]
    {
        auto& mp = processor_.getMidiPlayer();
        if (mp.isPlaying()) mp.pause();
        else                mp.play();
    };
    addAndMakeVisible(playPauseBtn_);

    styleBtn(stopMidiBtn_, juce::Colour(0xff334155));
    stopMidiBtn_.onClick = [this] { processor_.getMidiPlayer().stop(); };
    addAndMakeVisible(stopMidiBtn_);

    loopMidiBtn_.setToggleState(processor_.getMidiPlayer().isLooping(), juce::dontSendNotification);
    loopMidiBtn_.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffe2e8f0));
    loopMidiBtn_.onClick = [this] { processor_.getMidiPlayer().setLooping(loopMidiBtn_.getToggleState()); };
    addAndMakeVisible(loopMidiBtn_);

    seekSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    seekSlider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    seekSlider_.setRange(0.0, 1.0, 0.001);
    seekSlider_.setColour(juce::Slider::trackColourId, juce::Colour(0xfff97316));
    seekSlider_.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff1e293b));
    seekSlider_.setColour(juce::Slider::thumbColourId, juce::Colour(0xffeab308));
    seekSlider_.onDragStart = [this] { isSeeking_ = true; };
    seekSlider_.onDragEnd   = [this]
    {
        isSeeking_ = false;
        processor_.getMidiPlayer().seek(seekSlider_.getValue() * processor_.getMidiPlayer().getTotalLengthSec());
    };
    addAndMakeVisible(seekSlider_);

    timeLabel_.setFont(juce::FontOptions(11.0f));
    timeLabel_.setColour(juce::Label::textColourId, juce::Colour(0xff94a3b8));
    timeLabel_.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(timeLabel_);

    keyboard_.setAvailableRange(0, 96);
    keyboard_.setLowestVisibleKey(0);
    keyboard_.setOctaveForMiddleC(4);   // MIDI 12 = C0, matching the keyswitch docs
    addAndMakeVisible(keyboard_);

    setResizable(true, true);
    setResizeLimits(980, 860, 1600, 1200);
    setSize(1100, 926);
    startTimerHz(30);
}

void PhysixBrassAudioProcessorEditor::initKnob(KnobControl& k, const juce::String& paramId, const juce::String& title, const juce::String& suffix)
{
    k.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 64, 18);
    k.slider.setTextValueSuffix(suffix);
    k.slider.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xfff97316));
    k.slider.setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(0xff273042));
    k.slider.setColour(juce::Slider::thumbColourId, juce::Colour(0xffeab308));
    k.slider.setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xfff5f0e1));
    k.slider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    addAndMakeVisible(k.slider);

    k.label.setText(title, juce::dontSendNotification);
    k.label.setFont(juce::FontOptions(11.5f));
    k.label.setColour(juce::Label::textColourId, juce::Colour(0xffcbd5e1));
    k.label.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(k.label);

    k.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor_.getAPVTS(), paramId, k.slider);
}

void PhysixBrassAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff0e1118));

    auto topBar = getLocalBounds().removeFromTop(62);
    g.setColour(juce::Colour(0xff131824));
    g.fillRect(topBar);
    g.setColour(juce::Colour(0xff273042));
    g.drawHorizontalLine(topBar.getBottom() - 1, 0.0f, static_cast<float>(getWidth()));

    g.setColour(juce::Colour(0xffeab308));
    g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
    g.drawText("PHYSIX BRASS", 16, 8, 220, 26, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xff94a3b8));
    g.setFont(juce::FontOptions(11.0f));
    g.drawText("Aeroacoustic Brass & Woodwinds", 16, 34, 215, 18, juce::Justification::centredLeft);

    auto area = getLocalBounds().reduced(14);
    area.removeFromTop(62);
    area.removeFromBottom(92);
    area.removeFromBottom(8);

    auto midiBar = area.removeFromBottom(40);
    g.setColour(juce::Colour(0xff141923));
    g.fillRoundedRectangle(midiBar.toFloat(), 8.0f);
    g.setColour(juce::Colour(0xff273042));
    g.drawRoundedRectangle(midiBar.toFloat().reduced(0.5f), 8.0f, 1.0f);

    area.removeFromBottom(10);
    area.removeFromTop(150 + 12);

    // Articulation strip card (the same rectangle resized() lays the strip out in)
    {
        auto strip = artStrip_;
        g.setColour(juce::Colour(0xff121a26));
        g.fillRoundedRectangle(strip.toFloat(), 8.0f);
        g.setColour(juce::Colour(0xff1f3b57));
        g.drawRoundedRectangle(strip.toFloat().reduced(0.5f), 8.0f, 1.0f);
        g.setColour(juce::Colour(0xff7dd3fc));
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawText("ARTICULATION CONTINUUM   A  <->  B   (blend: CC21, keyswitches pick A)",
                   strip.reduced(10, 8).removeFromTop(18), juce::Justification::centredLeft);
        area.removeFromTop(artStrip_.getHeight() + 10);
    }

    const int gap = 10;
    const int cardW = (area.getWidth() - 2 * gap) / 3;
    const std::array<juce::String, 3> titles = {
        "LIP-REED & BREATH EXCITER",
        "ARTICULATION & VIBRATO",
        "WEBSTER HORN & CONCERT HALL"
    };
    for (int i = 0; i < 3; ++i)
    {
        auto card = juce::Rectangle<int>(area.getX() + i * (cardW + gap), area.getY(), cardW, area.getHeight());
        g.setColour(juce::Colour(0xff141923));
        g.fillRoundedRectangle(card.toFloat(), 8.0f);
        g.setColour(juce::Colour(0xff273042));
        g.drawRoundedRectangle(card.toFloat().reduced(0.5f), 8.0f, 1.0f);
        g.setColour(juce::Colour(0xfffde68a));
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawText(titles[static_cast<size_t>(i)], card.reduced(10, 8).removeFromTop(18), juce::Justification::centredLeft);
    }
}

void PhysixBrassAudioProcessorEditor::resized()
{
    auto bounds = getLocalBounds();
    auto topBar = bounds.removeFromTop(62).reduced(14, 10);
    topBar.removeFromLeft(225);
    presetBox_.setBounds(topBar.removeFromLeft(215).reduced(2, 5));
    topBar.removeFromLeft(8);
    instBox_.setBounds(topBar.removeFromLeft(210).reduced(2, 5));
    topBar.removeFromLeft(8);
    telemetryLabel_.setBounds(topBar);

    auto body = bounds.reduced(14, 8);
    keyboard_.setBounds(body.removeFromBottom(92));
    keyboard_.setKeyWidth(static_cast<float>(keyboard_.getWidth()) / 57.0f); // 57 white keys in 0..96
    body.removeFromBottom(8);

    auto midiBar = body.removeFromBottom(40).reduced(8, 6);
    loadMidiBtn_.setBounds(midiBar.removeFromLeft(96));
    midiBar.removeFromLeft(6);
    playPauseBtn_.setBounds(midiBar.removeFromLeft(68));
    midiBar.removeFromLeft(6);
    stopMidiBtn_.setBounds(midiBar.removeFromLeft(58));
    midiBar.removeFromLeft(6);
    loopMidiBtn_.setBounds(midiBar.removeFromLeft(64));
    midiBar.removeFromLeft(8);
    timeLabel_.setBounds(midiBar.removeFromRight(84));
    midiBar.removeFromRight(6);
    seekSlider_.setBounds(midiBar);
    body.removeFromBottom(10);

    auto visArea = body.removeFromTop(150);
    const int halfW = (visArea.getWidth() - 10) / 2;
    phaseVis_.setBounds(visArea.removeFromLeft(halfW));
    visArea.removeFromLeft(10);
    scopeVis_.setBounds(visArea);
    body.removeFromTop(12);

    // Articulation strip
    {
        artStrip_ = body.removeFromTop(222);
        auto s = artStrip_.reduced(10, 8);
        s.removeFromTop(22);
        auto row1 = s.removeFromTop(28);
        artABox_.setBounds(row1.removeFromLeft(170));
        row1.removeFromLeft(8);
        artBBox_.setBounds(row1.removeFromRight(170));
        row1.removeFromRight(8);
        blendSlider_.setBounds(row1);
        s.removeFromTop(4);
        auto row2 = s.removeFromTop(24);
        artLabel_.setBounds(row2.removeFromLeft(300));
        ksToggle_.setBounds(row2.removeFromRight(140));
        velBlendSlider_.setBounds(row2.removeFromRight(170));
        velBlendLabel_.setBounds(row2.removeFromRight(110));
        s.removeFromTop(2);
        auto rowV = s.removeFromTop(22);
        velTongueTitle_.setBounds(rowV.removeFromLeft(128));
        breathBtn_.setBounds(rowV.removeFromRight(132).reduced(0, 1));
        rowV.removeFromRight(8);
        // The tongue gets the widest track: it is the one played most.
        const int vw = rowV.getWidth() * 29 / 100;
        for (auto [lab, sl, lw] : { std::tuple{ &velDynLabel_, &velDynSlider_, 98 }, std::tuple{ &velAtkLabel_, &velAtkSlider_, 82 }, std::tuple{ &atkHardLabel_, &atkHardSlider_, 124 } })
        {
            auto cell = sl == &atkHardSlider_ ? rowV : rowV.removeFromLeft(vw);
            lab->setBounds(cell.removeFromLeft(lw));
            sl->setBounds(cell.reduced(4, 2));
        }
        s.removeFromTop(2);
        auto row3 = s.removeFromTop(22);
        muteLabel_.setBounds(row3.removeFromLeft(255));
        muteSlider_.setBounds(row3.removeFromLeft(row3.getWidth() * 3 / 5).reduced(0, 2));
        row3.removeFromLeft(10);
        wahLabel_.setBounds(row3.removeFromLeft(80));
        wahSlider_.setBounds(row3.reduced(0, 2));
        s.removeFromTop(2);
        customTitle_.setBounds(s.removeFromTop(14));
        const int kw = s.getWidth() / physix_brass::kNumArtDims;
        for (size_t i = 0; i < customKnobs_.size(); ++i)
        {
            auto cell = s.removeFromLeft(kw);
            customKnobs_[i].label.setBounds(cell.removeFromTop(13));
            customKnobs_[i].slider.setBounds(cell);
        }
        body.removeFromTop(10);
    }

    const int gap = 10;
    const int cardW = (body.getWidth() - 2 * gap) / 3;
    auto layoutGroup = [](juce::Rectangle<int> card, std::array<KnobControl*, 4> knobs)
    {
        auto inner = card.reduced(10, 8);
        inner.removeFromTop(22);
        const int cw = inner.getWidth() / 2;
        const int ch = inner.getHeight() / 2;
        for (int i = 0; i < 4; ++i)
        {
            auto cell = juce::Rectangle<int>(inner.getX() + (i % 2) * cw, inner.getY() + (i / 2) * ch, cw, ch).reduced(4, 2);
            knobs[static_cast<size_t>(i)]->label.setBounds(cell.removeFromTop(16));
            knobs[static_cast<size_t>(i)]->slider.setBounds(cell);
        }
    };

    layoutGroup({ body.getX(), body.getY(), cardW, body.getHeight() }, { &kBreath_, &kLip_, &kCuivre_, &kEnsemble_ });
    layoutGroup({ body.getX() + cardW + gap, body.getY(), cardW, body.getHeight() }, { &kAttack_, &kRelease_, &kVibRate_, &kVibDepth_ });
    layoutGroup({ body.getX() + 2 * (cardW + gap), body.getY(), cardW, body.getHeight() }, { &kFlare_, &kSlide_, &kRoomMix_, &kMaster_ });
}

void PhysixBrassAudioProcessorEditor::timerCallback()
{
    const auto t = processor_.getTelemetrySnapshot();
    phaseVis_.setTelemetry(t);
    scopeVis_.setTelemetry(t);

    const juce::String noteName = juce::MidiMessage::getMidiNoteName(t.lastMidiNote, true, true, 4);
    {
        const auto an = physix_brass::kNamedArts[static_cast<size_t>(std::clamp(t.articulationA, 0, physix_brass::kNumNamedArts - 1))].name;
        const auto bn = physix_brass::kNamedArts[static_cast<size_t>(std::clamp(t.articulationB, 0, physix_brass::kNumNamedArts - 1))].name;
        artLabel_.setText("Playing: " + juce::String(an.data(), an.size()) + "  ->  "
                          + juce::String(bn.data(), bn.size()) + "  @ " + juce::String(t.articulationBlend, 2),
                          juce::dontSendNotification);
        auto* ksParam = processor_.getAPVTS().getRawParameterValue("keyswitches");
        keyboard_.setKeyswitches(ksParam != nullptr && ksParam->load() > 0.5f, 0, t.articulationA);
    }
    if (auto* vd = processor_.getAPVTS().getRawParameterValue("velToDynamics"))
        breathBtn_.setToggleState(vd->load() < 0.005f, juce::dontSendNotification);
    telemetryLabel_.setText("Voices: " + juce::String(t.activeVoices)
                            + " | " + noteName
                            + " | p=" + juce::String(t.borePressure, 2)
                            + " | y=" + juce::String(t.lipDisplacement, 2),
                            juce::dontSendNotification);

    auto& mp = processor_.getMidiPlayer();
    const bool playing = mp.isPlaying();
    playPauseBtn_.setButtonText(playing ? "Pause" : "Play");
    playPauseBtn_.setColour(juce::TextButton::buttonColourId,
                            playing ? juce::Colour(0xffd97706) : juce::Colour(0xff059669));
    const double pos = mp.getPlayheadSec(), total = mp.getTotalLengthSec();
    if (!isSeeking_ && total > 0.001)
        seekSlider_.setValue(std::clamp(pos / total, 0.0, 1.0), juce::dontSendNotification);

    auto fmt = [](double s) -> juce::String
    {
        const int sec = std::max(0, static_cast<int>(std::floor(s)));
        return juce::String(sec / 60) + ":" + juce::String(sec % 60).paddedLeft('0', 2);
    };
    timeLabel_.setText(fmt(pos) + " / " + fmt(total), juce::dontSendNotification);
}
