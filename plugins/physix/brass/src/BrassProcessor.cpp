#include "BrassProcessor.h"
#include "BrassEditor.h"

PhysixBrassAudioProcessor::PhysixBrassAudioProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts_(*this, nullptr, "PHYSIX_BRASS_PARAMS", createParameterLayout())
{
    pInstrument_     = apvts_.getRawParameterValue("instrument");
    pBreathPressure_ = apvts_.getRawParameterValue("breathPressure");
    pLipTension_     = apvts_.getRawParameterValue("lipTension");
    pCuivreDrive_    = apvts_.getRawParameterValue("cuivreDrive");
    pEnsembleSpread_ = apvts_.getRawParameterValue("ensembleSpread");
    pAttackSec_      = apvts_.getRawParameterValue("attackSec");
    pReleaseSec_     = apvts_.getRawParameterValue("releaseSec");
    pVibratoRate_    = apvts_.getRawParameterValue("vibratoRate");
    pVibratoDepth_   = apvts_.getRawParameterValue("vibratoDepth");
    pFlareBright_    = apvts_.getRawParameterValue("flareBright");
    pSlideGlideSec_  = apvts_.getRawParameterValue("slideGlideSec");
    pRoomMix_        = apvts_.getRawParameterValue("roomMix");
    pMasterGain_     = apvts_.getRawParameterValue("masterGain");
    pArtA_           = apvts_.getRawParameterValue("artA");
    pArtB_           = apvts_.getRawParameterValue("artB");
    pArtBlend_       = apvts_.getRawParameterValue("artBlend");
    pVelToBlend_     = apvts_.getRawParameterValue("velToBlend");
    pVelToDyn_       = apvts_.getRawParameterValue("velToDynamics");
    pVelToAttack_    = apvts_.getRawParameterValue("velToAttack");
    pAttackHard_     = apvts_.getRawParameterValue("attackHardness");
    pMuteMorph_      = apvts_.getRawParameterValue("muteMorph");
    pWah_            = apvts_.getRawParameterValue("wah");
    pBendRange_      = apvts_.getRawParameterValue("bendRange");
    pKeyswitches_    = apvts_.getRawParameterValue("keyswitches");
    for (size_t i = 0; i < physix_brass::kNumArtDims; ++i)
        pCustomArt_[i] = apvts_.getRawParameterValue("art_" + juce::String(physix_brass::kArtDims[i].id.data(),
                                                                            physix_brass::kArtDims[i].id.size()));

    setCurrentProgram(0);

    // Preload a heroic Brass Fanfare & Chorale in Bb Major (opening fifths + noble 4-part chorale)
    auto seq = std::make_shared<juce::MidiMessageSequence>();
    auto addChord = [&](std::initializer_list<int> notes, float vel, double startSec, double durSec)
    {
        for (int n : notes)
        {
            seq->addEvent(juce::MidiMessage::noteOn(1, n, vel), startSec);
            seq->addEvent(juce::MidiMessage::noteOff(1, n), startSec + durSec);
        }
    };
    auto addNote = [&](int n, float vel, double startSec, double durSec)
    {
        seq->addEvent(juce::MidiMessage::noteOn(1, n, vel), startSec);
        seq->addEvent(juce::MidiMessage::noteOff(1, n), startSec + durSec);
    };

    // Part 1: Heroic Fanfare Motif (Bb4 - F5 - Bb5 call over warm low brass fifths)
    addChord({ 46, 53 }, 0.72f, 0.05, 1.55);            // Low Bb2 + F3 pedal fifth
    addNote(58, 0.78f, 0.08, 0.42);                     // Bb3
    addNote(65, 0.84f, 0.54, 0.42);                     // F4
    addNote(70, 0.90f, 1.00, 0.62);                     // Bb4

    // Part 2: Noble Orchestral Brass Chorale (Bb -> Gm7 -> Eb -> F7sus4 -> F7 -> Bb)
    addChord({ 46, 53, 58, 62, 70 }, 0.78f, 1.75, 2.00); // Bb Major
    addChord({ 43, 50, 58, 62, 67 }, 0.74f, 3.82, 1.95); // Gm7
    addChord({ 39, 51, 55, 58, 67 }, 0.80f, 5.84, 1.95); // Eb Major
    addChord({ 41, 48, 53, 58, 65 }, 0.84f, 7.86, 1.35); // F7sus4
    addChord({ 41, 48, 53, 57, 69 }, 0.86f, 9.26, 1.40); // F7
    addChord({ 46, 53, 58, 62, 65, 70 }, 0.90f, 10.72, 2.90); // Triumphant Bb Major

    midiPlayer_.loadCustomSequence(std::move(seq), "Brass Fanfare & Chorale (Bb Maj)");
}

juce::AudioProcessorValueTreeState::ParameterLayout PhysixBrassAudioProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;

    p.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ "instrument", 1 }, "Wind Instrument",
        juce::StringArray{
            "Brass Ensemble (Auto-Split)",
            "French Horn",
            "Orchestral Trumpet",
            "Tenor Slide Trombone",
            "Orchestral Clarinet",
            "Concert Air-Jet Flute"
        }, 0));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "breathPressure", 1 }, "Breath Pressure",
        juce::NormalisableRange<float>(0.15f, 1.35f, 0.01f), 0.78f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "lipTension", 1 }, "Lip / Reed Stiffness",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.50f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "cuivreDrive", 1 }, "Cuivre Drive",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.56f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ensembleSpread", 1 }, "Ensemble Spread",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.84f));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "attackSec", 1 }, "Breath Attack",
        juce::NormalisableRange<float>(0.01f, 0.80f, 0.005f, 0.5f), 0.090f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "releaseSec", 1 }, "Breath Release",
        juce::NormalisableRange<float>(0.03f, 1.20f, 0.005f, 0.5f), 0.28f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "vibratoRate", 1 }, "Vibrato Rate",
        juce::NormalisableRange<float>(0.0f, 8.5f, 0.1f), 5.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "vibratoDepth", 1 }, "Vibrato Depth",
        juce::NormalisableRange<float>(0.0f, 0.75f, 0.01f), 0.12f));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "flareBright", 1 }, "Bell Flare",
        juce::NormalisableRange<float>(0.10f, 1.0f, 0.01f), 0.68f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "slideGlideSec", 1 }, "Slide Glide",
        juce::NormalisableRange<float>(0.0f, 0.45f, 0.005f, 0.55f), 0.025f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "roomMix", 1 }, "Concert Hall",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.54f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "masterGain", 1 }, "Master Gain",
        juce::NormalisableRange<float>(0.0f, 1.5f, 0.01f), 0.80f));

    // --- Articulation continuum -------------------------------------------------
    juce::StringArray artNames;
    for (const auto& a : physix_brass::kNamedArts)
        artNames.add(juce::String(a.name.data(), a.name.size()));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ "artA", 2 }, "Articulation A", artNames, 0));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ "artB", 2 }, "Articulation B", artNames, 9));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "artBlend", 2 }, "A/B Blend",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "velToBlend", 2 }, "Velocity -> Blend",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
    // Velocity split: dynamics from velocity, CC1/CC2 or both; the attack from velocity or a control.
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "velToDynamics", 3 }, "Velocity -> Dynamics",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "velToAttack", 3 }, "Velocity -> Attack",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "attackHardness", 3 }, "Tongue d <-> t (CC28)",
        juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f,
        juce::AudioParameterFloatAttributes()
            // -1 lightest "d" .. 0 as the articulation plays it .. +1 hardest "t"
            .withStringFromValueFunction([](float v, int) -> juce::String
            {
                if (std::abs(v) < 0.005f) return "as played";
                return (v < 0.0f ? "d " : "t ") + juce::String(std::abs(v), 2);
            })
            .withValueFromStringFunction([](const juce::String& text) -> float
            {
                const auto t = text.trim().toLowerCase();
                if (t.startsWith("as")) return 0.0f;
                const float x = std::abs(t.retainCharacters("0123456789.").getFloatValue());
                if (t.startsWith("d")) return -x;
                if (t.startsWith("t")) return x;
                return t.getFloatValue();
            })));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "muteMorph", 2 }, "Mute (Open-Straight-Cup-Harmon)",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "wah", 2 }, "Wah / Plunger Open",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 1.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "bendRange", 2 }, "Pitch Bend Range",
        juce::NormalisableRange<float>(0.0f, 12.0f, 1.0f), 2.0f));
    p.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ "keyswitches", 2 }, "Keyswitches (C-1..F#0)", true));
    for (const auto& d : physix_brass::kArtDims)
    {
        p.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ "art_" + juce::String(d.id.data(), d.id.size()), 2 },
            "Custom " + juce::String(d.name.data(), d.name.size()),
            juce::NormalisableRange<float>(static_cast<float>(d.minV), static_cast<float>(d.maxV), 0.001f),
            static_cast<float>(d.neutral)));
    }

    return { p.begin(), p.end() };
}

physix_brass::BrassParams PhysixBrassAudioProcessor::readCurrentParams() const
{
    physix_brass::BrassParams p;
    p.instrument     = static_cast<physix_brass::WindInstrument>(static_cast<int>(pInstrument_->load(std::memory_order_relaxed)));
    p.breathPressure = static_cast<double>(pBreathPressure_->load(std::memory_order_relaxed));
    p.lipTension     = static_cast<double>(pLipTension_->load(std::memory_order_relaxed));
    p.cuivreDrive    = static_cast<double>(pCuivreDrive_->load(std::memory_order_relaxed));
    p.ensembleSpread = static_cast<double>(pEnsembleSpread_->load(std::memory_order_relaxed));
    p.attackSec      = static_cast<double>(pAttackSec_->load(std::memory_order_relaxed));
    p.releaseSec     = static_cast<double>(pReleaseSec_->load(std::memory_order_relaxed));
    p.vibratoRate    = static_cast<double>(pVibratoRate_->load(std::memory_order_relaxed));
    p.vibratoDepth   = static_cast<double>(pVibratoDepth_->load(std::memory_order_relaxed));
    p.flareBright    = static_cast<double>(pFlareBright_->load(std::memory_order_relaxed));
    p.slideGlideSec  = static_cast<double>(pSlideGlideSec_->load(std::memory_order_relaxed));
    p.roomMix        = static_cast<double>(pRoomMix_->load(std::memory_order_relaxed));
    p.masterGain     = static_cast<double>(pMasterGain_->load(std::memory_order_relaxed));
    p.artA           = static_cast<int>(pArtA_->load(std::memory_order_relaxed));
    p.artB           = static_cast<int>(pArtB_->load(std::memory_order_relaxed));
    p.artBlend       = static_cast<double>(pArtBlend_->load(std::memory_order_relaxed));
    p.velToBlend     = static_cast<double>(pVelToBlend_->load(std::memory_order_relaxed));
    p.velToDynamics  = static_cast<double>(pVelToDyn_->load(std::memory_order_relaxed));
    p.velToAttack    = static_cast<double>(pVelToAttack_->load(std::memory_order_relaxed));
    p.attackHardness = static_cast<double>(pAttackHard_->load(std::memory_order_relaxed));
    p.muteMorph      = static_cast<double>(pMuteMorph_->load(std::memory_order_relaxed));
    p.wah            = static_cast<double>(pWah_->load(std::memory_order_relaxed));
    p.bendRangeSemis = static_cast<double>(pBendRange_->load(std::memory_order_relaxed));
    p.keyswitches    = pKeyswitches_->load(std::memory_order_relaxed) > 0.5f;
    for (size_t i = 0; i < physix_brass::kNumArtDims; ++i)
        p.customArt[i] = static_cast<double>(pCustomArt_[i]->load(std::memory_order_relaxed));
    return p;
}

void PhysixBrassAudioProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    synth_.prepare(sampleRate);
    synth_.setParameters(readCurrentParams());
}

void PhysixBrassAudioProcessor::releaseResources()
{
    synth_.reset();
}

bool PhysixBrassAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void PhysixBrassAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples  = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    buffer.clear();
    if (numSamples <= 0 || numChannels <= 0)
        return;

    midiPlayer_.processBlock(midiPlayerEvents_, numSamples, getSampleRate());
    keyboardState_.processNextMidiBuffer(midiMessages, 0, numSamples, true);

    synth_.setParameters(readCurrentParams());

    auto* left  = buffer.getWritePointer(0);
    auto* right = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;

    auto midiIt = midiMessages.begin();
    const auto midiEnd = midiMessages.end();
    int playerIdx = 0;

    for (int sample = 0; sample < numSamples; ++sample)
    {
        while (playerIdx < midiPlayerEvents_.count
               && midiPlayerEvents_.events[static_cast<size_t>(playerIdx)].sampleOffset <= sample)
        {
            const auto& ev = midiPlayerEvents_.events[static_cast<size_t>(playerIdx++)];
            if (ev.kind == physix::MidiFilePlayer::EventKind::NoteOn)
                synth_.noteOn(ev.noteOrCCVal, static_cast<double>(ev.velocity01));
            else if (ev.kind == physix::MidiFilePlayer::EventKind::NoteOff)
                synth_.noteOff(ev.noteOrCCVal);
            else if (ev.kind == physix::MidiFilePlayer::EventKind::SustainCC64)
                synth_.setSustainPedal(ev.noteOrCCVal >= 64);
            else if (ev.kind == physix::MidiFilePlayer::EventKind::AllNotesOff)
                synth_.allNotesOff();
        }

        while (midiIt != midiEnd && (*midiIt).samplePosition <= sample)
        {
            handleMidi((*midiIt).getMessage());
            ++midiIt;
        }

        float l = 0.0f, r = 0.0f;
        synth_.renderSample(l, r);
        if (right != nullptr)
        {
            left[sample]  = l;
            right[sample] = r;
        }
        else
        {
            left[sample] = 0.5f * (l + r);
        }
    }

    telemetryBuffer_.publish(synth_.captureTelemetry());
}

void PhysixBrassAudioProcessor::handleMidi(const juce::MidiMessage& msg) noexcept
{
    if (msg.isNoteOn())
        synth_.noteOn(msg.getNoteNumber(), static_cast<double>(msg.getFloatVelocity()));
    else if (msg.isNoteOff())
        synth_.noteOff(msg.getNoteNumber());
    else if (msg.isAllSoundOff())
        synth_.reset(); // CC120: silence voices, body and tails immediately.
    else if (msg.isAllNotesOff())
        synth_.allNotesOff();
    else if (msg.isController() && msg.getControllerNumber() == 64)
        synth_.setSustainPedal(msg.getControllerValue() >= 64);
    else if (msg.isController())
        synth_.controller(msg.getControllerNumber(), msg.getControllerValue());   // dynamics, expression, articulation axes
    else if (msg.isPitchWheel())
        synth_.pitchBend((static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0);
}

physix_brass::BrassTelemetry PhysixBrassAudioProcessor::getTelemetrySnapshot() const
{
    return telemetryBuffer_.read();
}

void PhysixBrassAudioProcessor::setCurrentProgram(int index)
{
    const int n = static_cast<int>(physix_brass::kBrassPresets.size());
    if (index < 0 || index >= n)
        return;

    currentPresetIndex_ = index;
    const auto& pr = physix_brass::kBrassPresets[static_cast<size_t>(index)];

    auto setP = [this](const char* id, float v)
    {
        if (auto* param = apvts_.getParameter(id))
            param->setValueNotifyingHost(param->convertTo0to1(v));
    };

    setP("instrument",     static_cast<float>(static_cast<int>(pr.instrument)));
    setP("breathPressure", pr.breathPressure);
    setP("lipTension",     pr.lipTension);
    setP("cuivreDrive",    pr.cuivreDrive);
    setP("ensembleSpread", pr.ensembleSpread);
    setP("attackSec",      pr.attackSec);
    setP("releaseSec",     pr.releaseSec);
    setP("vibratoRate",    pr.vibratoRate);
    setP("vibratoDepth",   pr.vibratoDepth);
    setP("flareBright",    pr.flareBright);
    setP("slideGlideSec",  pr.slideGlideSec);
    setP("roomMix",        pr.roomMix);
    setP("masterGain",     pr.masterGain);
}

const juce::String PhysixBrassAudioProcessor::getProgramName(int index)
{
    const int n = static_cast<int>(physix_brass::kBrassPresets.size());
    if (index < 0 || index >= n)
        return {};
    const auto sv = physix_brass::kBrassPresets[static_cast<size_t>(index)].name;
    return juce::String(sv.data(), sv.size());
}

juce::AudioProcessorEditor* PhysixBrassAudioProcessor::createEditor()
{
    return new PhysixBrassAudioProcessorEditor(*this);
}

void PhysixBrassAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = apvts_.copyState().createXml())
    {
        xml->setAttribute("schemaVersion", 1);
        // The preset menu's selection, so a reopened project shows the preset it was built on
        // (the parameter values themselves are restored from the state, not from the preset).
        xml->setAttribute("preset", currentPresetIndex_);
        copyXmlToBinary(*xml, destData);
    }
}

void PhysixBrassAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        const int schemaVersion = xml->getIntAttribute("schemaVersion", 1);
        if (schemaVersion >= 1 && xml->hasTagName(apvts_.state.getType()))
        {
            const int preset = xml->getIntAttribute("preset", -1);
            xml->removeAttribute("preset");
            apvts_.replaceState(juce::ValueTree::fromXml(*xml));
            if (preset >= 0 && preset < static_cast<int>(physix_brass::kBrassPresets.size()))
                currentPresetIndex_ = preset;
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PhysixBrassAudioProcessor();
}
