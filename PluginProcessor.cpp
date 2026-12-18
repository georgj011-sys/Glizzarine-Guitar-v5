#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace gz;

HollowProcessor::HollowProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Make Room", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "HOLLOW", createLayout())
{
    for (int i = 0; i < cCount; ++i) raw[(size_t) i] = apvts.getRawParameterValue (control (i).id);
    rawMode = apvts.getRawParameterValue ("tw_mode"); rawFx = apvts.getRawParameterValue ("fx_type"); rawBody = apvts.getRawParameterValue ("body_type");
    rawCompare = apvts.getRawParameterValue ("compare"); rawBypass = apvts.getRawParameterValue ("bypass"); rawSparkle = apvts.getRawParameterValue ("tw_sparkle_type"); rawLive = apvts.getRawParameterValue ("live");
    bypassPrm = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter ("bypass"));
    std::copy (AutoEq::builtInGoal(), AutoEq::builtInGoal() + AutoEq::nb, goal);
    analyzer.prepare (48000.0f);
    startTimerHz (15);
}

HollowProcessor::~HollowProcessor() { closing = true; stopTimer(); pool.removeAllJobs (true, 10000); }

juce::AudioProcessorValueTreeState::ParameterLayout HollowProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    auto list = [] (const char* const* names, int n) { juce::StringArray a; for (int i = 0; i < n; ++i) a.add (names[i]); return a; };
    auto full = [] (int i)   // names as Cakewalk shows them
    {
        const juce::String n (control (i).name); if (i == cEqAmount) return juce::String ("Auto EQ Amount"); if (i >= cTwAmount && i < cFxAmount) return "12-string " + n; if (i == cFxAmount) return "Effect " + n;
        if (i >= cFx0) return juce::String (kFxNames[(i - cFx0) / 4 + 1]) + " " + n; return n;
    };
    auto knob = [&] (int i) { const float top = i == cEqAmount ? 150.0f : 100.0f; return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { control (i).id, 1 }, full (i), juce::NormalisableRange<float> (0.0f, top), control (i).def); };
    for (int i = 0; i < cTwAmount; ++i) layout.add (knob (i));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "body_type", 1 }, "Guitar body", list (kBodyNames, 4), 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "tw_mode", 1 }, "12-string", list (kModeNames, 3), 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "tw_sparkle_type", 1 }, "12-string Sparkle type", list (kSparkleNames, 2), 1));
    for (int i = cTwAmount; i < cFxAmount; ++i) layout.add (knob (i));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "fx_type", 1 }, "Effect", list (kFxNames, fxCount), 0));
    for (int i = cFxAmount; i < cCount; ++i) layout.add (knob (i));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "compare", 1 }, "Compare", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "bypass", 1 }, "Bypass", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "live", 1 }, "Live (no delay)", false));
    return layout;
}

bool HollowProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    if (out != stereo && out != mono) return false;
    if (in != stereo && in != mono) return false;
    if (in == stereo && out == mono) return false;
    if (layouts.inputBuses.size() > 1) { const auto side = layouts.getChannelSet (true, 1); if (! side.isDisabled() && side != mono && side != stereo) return false; }
    return true;
}

int HollowProcessor::wantedLatency() const { return engine.latency ((int) rawFx->load() == fxBackwards, rawLive->load() > 0.5f); }

void HollowProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    // everything that was learned stays
    { const juce::SpinLock::ScopedLockType sl (profileLock); if (! hasIncoming) { incomingProfile = sharedProfile; hasIncoming = true; } }
    analyzing = false; analyzeCommand = 0;
    analyzer.prepare ((float) sampleRate);
    engine.prepare ((float) sampleRate, samplesPerBlock);
    work.setSize (4, juce::jmax (64, samplesPerBlock), false, true, false);
    { const juce::SpinLock::ScopedLockType sl (profileLock); if (hasIncoming) { engine.setProfile (incomingProfile); hasIncoming = false; } }
    { const juce::SpinLock::ScopedLockType sl (eqLock); engine.setEq (bands.data()); eqPending = false; }
    engine.restart();
    wasPlaying = false;
    setLatencySamples (wantedLatency());
}

Params HollowProcessor::readParams() const
{
    Params p; for (int i = 0; i < cCount; ++i) value (p, i) = raw[(size_t) i]->load();
    p.twelve = (int) rawMode->load(); p.fx = (int) rawFx->load(); p.guitarBody = (int) rawBody->load(); p.sparkleKind = (int) rawSparkle->load(); p.compare = rawCompare->load() > 0.5f; p.bypass = rawBypass->load() > 0.5f; p.live = rawLive->load() > 0.5f; return p;
}

void HollowProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(); if (n <= 0 || work.getNumSamples() <= 0) return;
    const int mainIn = getMainBusNumInputChannels(), mainOut = getMainBusNumOutputChannels(); if (mainIn < 1 || mainOut < 1) { buffer.clear(); return; }

    // messages from the window
    if (learnCommand.exchange (0) == 1) engine.warm.startLearning();
    { int c = analyzeCommand.load(); if (c != 0) { if (c == 1) analyzer.start(); else analyzer.cancel(); analyzeCommand.compare_exchange_strong (c, 0); } }
    { const juce::SpinLock::ScopedTryLockType sl (profileLock); if (sl.isLocked()) { if (hasIncoming) { engine.setProfile (incomingProfile); hasIncoming = false; } else sharedProfile = engine.snapshot(); } }
    { const juce::SpinLock::ScopedTryLockType sl (eqLock); if (sl.isLocked() && eqPending) { engine.setEq (eqForAudio.data()); eqPending = false; } }

    // playback starts: begin from silence, so every playback sounds the same
    bool playing = false; if (auto* ph = getPlayHead()) if (auto pos = ph->getPosition()) playing = pos->getIsPlaying();
    if (playing && ! wasPlaying) engine.restart();
    wasPlaying = playing;

    const Params p = readParams();
    const float* side[2] = { nullptr, nullptr };
    if (getBusCount (true) > 1) if (auto* b = getBus (true, 1)) if (b->isEnabled() && b->getNumberOfChannels() > 0) { const int first = getChannelIndexInProcessBlockBuffer (true, 1, 0); if (first < buffer.getNumChannels()) { side[0] = buffer.getReadPointer (first); side[1] = b->getNumberOfChannels() > 1 && first + 1 < buffer.getNumChannels() ? buffer.getReadPointer (first + 1) : side[0]; } }

    // the host may send bigger blocks than it promised
    int at = 0; const int most = work.getNumSamples();
    while (at < n)
    {
        const int m = juce::jmin (most, n - at); float* outL = work.getWritePointer (0); float* outR = work.getWritePointer (1); float* s0 = work.getWritePointer (2); float* s1 = work.getWritePointer (3);
        const float* inL = buffer.getReadPointer (0) + at; const float* inR = mainIn > 1 ? buffer.getReadPointer (1) + at : inL;
        if (analyzer.isListening()) analyzer.push (inL, inR, m);          // the auto EQ hears the untouched track
        if (side[0] != nullptr) { juce::FloatVectorOperations::copy (s0, side[0] + at, m); juce::FloatVectorOperations::copy (s1, side[1] + at, m); }
        engine.process (inL, inR, side[0] != nullptr ? s0 : nullptr, side[0] != nullptr ? s1 : nullptr, outL, outR, m, p);
        if (mainOut > 1) { buffer.copyFrom (0, at, outL, m); buffer.copyFrom (1, at, outR, m); } else { buffer.copyFrom (0, at, outL, m, 0.5f); buffer.addFrom (0, at, outR, m, 0.5f); }
        at += m;
    }
    for (int c = getTotalNumOutputChannels(); c < buffer.getNumChannels(); ++c) buffer.clear (c, 0, n);

    pulse = engine.pluckPulse(); duck = engine.duckAmount();
    { float q = 0.0f; for (int c = 0; c < juce::jmin (2, mainOut); ++c) { const float* d = buffer.getReadPointer (c); for (int i = 0; i < n; ++i) q += d[i] * d[i]; } const float db = 10.0f * std::log10 (q / (float) (n * juce::jmin (2, mainOut)) + 1.0e-12f); level = juce::jlimit (0.0f, 1.0f, (db + 50.0f) / 38.0f); }
}

void HollowProcessor::timerCallback()
{
    // Backwards breath has to know the future, so it needs a longer look-ahead than everything else
    if (getSampleRate() > 0.0 && wantedLatency() != getLatencySamples()) setLatencySamples (wantedLatency());

    // the analyzer stopped by itself: it heard enough
    if (analyzing && analyzeCommand.load() == 0 && ! analyzer.isListening())
    {
        analyzing = false; float m[AutoEq::nb];
        if (analyzer.measureNow (m)) { std::copy (m, m + AutoEq::nb, measured); measuredOk = true; resuggest(); bands = suggestion; sendEq(); message = "Done. Move any point if you like."; }
        else message = "Not enough guitar was heard. Press play and try again.";
        ++eqChanged;
    }
    // a goal song finished loading
    { const juce::SpinLock::ScopedLockType sl (goalLock); if (goalReady) { goalReady = false; if (goalIncoming.size() == (size_t) AutoEq::nb) { std::copy (goalIncoming.begin(), goalIncoming.end(), goal); goalTitle = goalIncomingName; if (measuredOk) { resuggest(); bands = suggestion; sendEq(); } message = "Goal: " + goalTitle; } else message = goalIncomingName; ++eqChanged; } }
}

//============================================================================== auto EQ
void HollowProcessor::startAnalyze()
{
    if (getSampleRate() <= 0.0) { message = "Press play first."; ++eqChanged; return; }
    if (analyzing) return;
    analyzing = true; analyzeCommand = 1; learnCommand = 1; message = "Listening... play the song."; ++eqChanged;
}
void HollowProcessor::stopAnalyze() { analyzing = false; analyzeCommand = 2; message = "Stopped."; ++eqChanged; }

void HollowProcessor::resuggest()
{
    std::copy (goal, goal + AutoEq::nb, analyzer.goal); analyzer.hasGoal = true;
    if (analyzer.suggestFrom (measured)) for (int i = 0; i < AutoEq::maxBands; ++i) suggestion[(size_t) i] = analyzer.band[i];
}
void HollowProcessor::sendEq() { const juce::SpinLock::ScopedLockType sl (eqLock); eqForAudio = bands; eqPending = true; }
void HollowProcessor::setEqBand (int i, const EqBand& b)
{
    if (i < 0 || i >= AutoEq::maxBands) return; EqBand c = b; c.hz = juce::jlimit (20.0f, 18000.0f, c.hz); c.db = juce::jlimit (-18.0f, 12.0f, c.db); c.q = juce::jlimit (0.3f, 6.0f, c.q);
    bands[(size_t) i] = c; sendEq(); ++eqChanged;
}
void HollowProcessor::removeEqBand (int i) { if (i >= 0 && i < AutoEq::maxBands) { bands[(size_t) i].on = false; sendEq(); ++eqChanged; } }
bool HollowProcessor::addEqBand (float hz, float db)
{
    for (auto& b : bands) if (! b.on) { b = EqBand(); b.on = true; b.type = 2; b.hz = juce::jlimit (30.0f, 16000.0f, hz); b.db = juce::jlimit (-18.0f, 12.0f, db); b.q = 1.0f; sendEq(); ++eqChanged; return true; }
    return false;
}
void HollowProcessor::eqBackToSuggestion() { bands = suggestion; sendEq(); ++eqChanged; }
void HollowProcessor::clearEq() { for (auto& b : bands) b.on = false; sendEq(); ++eqChanged; }
float HollowProcessor::eqCurveDb (float hz) const
{
    float s = 0.0f; const float amt = raw[(size_t) cEqAmount]->load() * 0.01f;
    for (auto& b : bands) if (b.on) { const Biquad q = analyzer.makeFilter (b, amt); const float sr = (float) juce::jmax (8000.0, getSampleRate() > 0.0 ? getSampleRate() : 48000.0), w = kTwoPi * juce::jmin (hz, sr * 0.49f) / sr; const Cf z = std::polar (1.0f, -w), z2 = z * z; s += 10.0f * std::log10 (std::norm (q.b0 + q.b1 * z + q.b2 * z2) / std::norm (1.0f + q.a1 * z + q.a2 * z2) + 1.0e-12f); }
    return s;
}
void HollowProcessor::useBuiltInGoal()
{
    std::copy (AutoEq::builtInGoal(), AutoEq::builtInGoal() + AutoEq::nb, goal); goalTitle = "Warm backing guitar (built in)";
    if (measuredOk) { resuggest(); bands = suggestion; sendEq(); } message = "Goal: " + goalTitle; ++eqChanged;
}
void HollowProcessor::chooseGoalFile (const juce::File& file)
{
    if (loadingGoal) return; loadingGoal = true; message = "Reading " + file.getFileName() + "..."; ++eqChanged;
    pool.addJob ([this, file]
    {
        std::vector<float> shape; juce::String name = file.getFileNameWithoutExtension();
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        if (std::unique_ptr<juce::AudioFormatReader> r { fm.createReaderFor (file) })
        {
            auto a = std::make_unique<AutoEq>(); a->prepare ((float) r->sampleRate); a->wantSeconds = 1.0e9f; a->start();
            const int block = 32768; juce::AudioBuffer<float> b (2, block); const juce::int64 most = juce::jmin (r->lengthInSamples, (juce::int64) (r->sampleRate * 600.0));
            for (juce::int64 at = 0; at < most && ! closing; at += block)
            {
                const int m = (int) juce::jmin ((juce::int64) block, most - at); b.clear(); r->read (&b, 0, m, at, true, true);
                a->push (b.getReadPointer (0), b.getReadPointer (r->numChannels > 1 ? 1 : 0), m);
            }
            float s[AutoEq::nb]; if (a->measureNow (s)) shape.assign (s, s + AutoEq::nb); else name = "That song was too short or silent.";
        }
        else name = "Could not read that file (use WAV, AIFF, FLAC or MP3).";
        const juce::SpinLock::ScopedLockType sl (goalLock); goalIncoming = shape; goalIncomingName = name; goalReady = true; loadingGoal = false;
    });
}

//============================================================================== presets
juce::File HollowProcessor::presetFolder() { return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Glizzarine Hollow").getChildFile ("Presets"); }

juce::StringArray HollowProcessor::userPresetNames()
{
    juce::StringArray a; for (const auto& f : presetFolder().findChildFiles (juce::File::findFiles, false, "*.xml")) a.add (f.getFileNameWithoutExtension()); a.sortNatural(); return a;
}

juce::StringArray HollowProcessor::allPresetNames() const { juce::StringArray a; for (auto& p : presets()) a.add (p.name); a.addArray (userPresetNames()); return a; }

void HollowProcessor::setParam (const juce::String& id, float v)
{
    if (auto* p = apvts.getParameter (id)) { const float x = p->convertTo0to1 (v); if (std::abs (x - p->getValue()) > 1.0e-6f) { p->beginChangeGesture(); p->setValueNotifyingHost (x); p->endChangeGesture(); } }
}

void HollowProcessor::applyParams (const Params& p0)
{
    Params p = p0; for (int i = 0; i < cCount; ++i) if (i != cOutput && i != cEqAmount) setParam (control (i).id, value (p, i));   // your volume and your EQ stay
    setParam ("tw_mode", (float) p.twelve); setParam ("fx_type", (float) p.fx); setParam ("body_type", (float) p.guitarBody); setParam ("tw_sparkle_type", (float) p.sparkleKind); setParam ("compare", 0.0f);   /* Live stays as you set it */
}

void HollowProcessor::loadPreset (const juce::String& name)
{
    for (size_t i = 0; i < presets().size(); ++i) if (name == presets()[i].name) { applyParams (presetParams ((int) i)); presetName = name; return; }
    const auto file = presetFolder().getChildFile (juce::File::createLegalFileName (name) + ".xml"); std::unique_ptr<juce::XmlElement> xml (juce::parseXML (file)); if (xml == nullptr || ! xml->hasTagName ("HollowPreset")) return;
    Params p; for (int i = 0; i < cCount; ++i) value (p, i) = juce::jlimit (0.0f, 150.0f, (float) xml->getDoubleAttribute (control (i).id, control (i).def));
    p.twelve = juce::jlimit (0, 2, xml->getIntAttribute ("tw_mode")); p.fx = juce::jlimit (0, (int) fxCount - 1, xml->getIntAttribute ("fx_type")); p.guitarBody = juce::jlimit (0, 3, xml->getIntAttribute ("body_type")); p.sparkleKind = juce::jlimit (0, 1, xml->getIntAttribute ("tw_sparkle_type", 1)); applyParams (p); presetName = name;
}

void HollowProcessor::stepPreset (int direction)
{
    const auto a = allPresetNames(); if (a.isEmpty()) return; const int i = a.indexOf (presetName); loadPreset (a[((i < 0 ? 0 : i + direction) + a.size()) % a.size()]);
}

bool HollowProcessor::saveUserPreset (const juce::String& wanted)
{
    const auto name = juce::File::createLegalFileName (wanted.trim()); if (name.isEmpty()) return false; for (auto& q : presets()) if (name.equalsIgnoreCase (q.name)) return false;
    if (! presetFolder().createDirectory()) return false; juce::XmlElement xml ("HollowPreset"); Params p = readParams(); for (int i = 0; i < cCount; ++i) xml.setAttribute (control (i).id, (double) value (p, i));
    xml.setAttribute ("tw_mode", p.twelve); xml.setAttribute ("fx_type", p.fx); xml.setAttribute ("body_type", p.guitarBody); xml.setAttribute ("tw_sparkle_type", p.sparkleKind); if (! xml.writeTo (presetFolder().getChildFile (name + ".xml"))) return false; presetName = name; return true;
}

bool HollowProcessor::deleteUserPreset (const juce::String& name) { return presetFolder().getChildFile (juce::File::createLegalFileName (name) + ".xml").moveToTrash(); }

//============================================================================== saving inside the song
static void putBands (juce::XmlElement& x, const char* tag, const HollowProcessor::Bands& b)
{
    auto* e = x.createNewChildElement (tag); for (int i = 0; i < AutoEq::maxBands; ++i) { const juce::String k (i); e->setAttribute ("on" + k, b[(size_t) i].on); e->setAttribute ("t" + k, b[(size_t) i].type); e->setAttribute ("f" + k, (double) b[(size_t) i].hz); e->setAttribute ("g" + k, (double) b[(size_t) i].db); e->setAttribute ("q" + k, (double) b[(size_t) i].q); }
}
static void getBands (const juce::XmlElement& x, const char* tag, HollowProcessor::Bands& b)
{
    if (auto* e = x.getChildByName (tag)) for (int i = 0; i < AutoEq::maxBands; ++i)
    {
        const juce::String k (i); auto num = [e] (const juce::String& id, float def, float lo, float hi) { const auto v = (float) e->getDoubleAttribute (id, def); return std::isfinite (v) ? juce::jlimit (lo, hi, v) : def; };
        EqBand& q = b[(size_t) i]; q.on = e->getBoolAttribute ("on" + k); q.type = juce::jlimit (0, 3, e->getIntAttribute ("t" + k, 2)); q.hz = num ("f" + k, 1000, 20, 18000); q.db = num ("g" + k, 0, -18, 12); q.q = num ("q" + k, 0.7f, 0.3f, 6);
    }
}
static void putShape (juce::XmlElement& x, const char* tag, const float* s) { juce::StringArray a; for (int i = 0; i < AutoEq::nb; ++i) a.add (juce::String (s[i], 2)); x.setAttribute (tag, a.joinIntoString (" ")); }
static bool getShape (const juce::XmlElement& x, const char* tag, float* s)
{
    juce::StringArray a; a.addTokens (x.getStringAttribute (tag, {}), " ", {}); a.removeEmptyStrings(); if (a.size() != AutoEq::nb) return false;
    for (int i = 0; i < AutoEq::nb; ++i) { const float v = a[i].getFloatValue(); s[i] = std::isfinite (v) ? juce::jlimit (-140.0f, 40.0f, v) : -60.0f; } return true;
}

void HollowProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    std::unique_ptr<juce::XmlElement> xml (apvts.copyState().createXml()); if (xml == nullptr) return;
    Profile q; { const juce::SpinLock::ScopedLockType sl (profileLock); q = hasIncoming ? incomingProfile : sharedProfile; }
    xml->setAttribute ("presetName", presetName); auto* g = xml->createNewChildElement ("GUITAR"); g->setAttribute ("learned", q.learned); g->setAttribute ("gain", (double) q.gainDb); g->setAttribute ("gate", (double) q.gate); g->setAttribute ("boom", (double) q.boom);
    for (int i = 0; i < Profile::bands; ++i) g->setAttribute ("b" + juce::String (i), (double) q.band[i]); for (int i = 0; i < Listener::nn; ++i) g->setAttribute ("c" + juce::String (i), (double) q.cents[i]);
    auto* e = xml->createNewChildElement ("AUTOEQ"); putBands (*e, "BANDS", bands); putBands (*e, "SUGGESTED", suggestion); e->setAttribute ("goalName", goalTitle); putShape (*e, "goal", goal); if (measuredOk) putShape (*e, "measured", measured);
    copyXmlToBinary (*xml, destData);
}

void HollowProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes)); if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return;
    presetName = xml->getStringAttribute ("presetName", "Warm Guitar");
    if (auto* g = xml->getChildByName ("GUITAR"))
    {
        auto num = [g] (const juce::String& id, float def, float lo, float hi) { const auto v = (float) g->getDoubleAttribute (id, def); return std::isfinite (v) ? juce::jlimit (lo, hi, v) : def; };
        Profile q; q.learned = g->getBoolAttribute ("learned"); q.gainDb = num ("gain", q.gainDb, -24, 48); q.gate = num ("gate", q.gate, -60, 80); q.boom = num ("boom", q.boom, -90, 20);
        for (int i = 0; i < Profile::bands; ++i) q.band[i] = num ("b" + juce::String (i), q.band[i], -90, 80); for (int i = 0; i < Listener::nn; ++i) q.cents[i] = num ("c" + juce::String (i), 0, -42, 42);
        const juce::SpinLock::ScopedLockType sl (profileLock); incomingProfile = sharedProfile = q; hasIncoming = true;
    }
    if (auto* e = xml->getChildByName ("AUTOEQ"))
    {
        getBands (*e, "BANDS", bands); getBands (*e, "SUGGESTED", suggestion); goalTitle = e->getStringAttribute ("goalName", goalTitle);
        if (! getShape (*e, "goal", goal)) std::copy (AutoEq::builtInGoal(), AutoEq::builtInGoal() + AutoEq::nb, goal);
        measuredOk = getShape (*e, "measured", measured); sendEq(); ++eqChanged;
    }
    for (auto* tag : { "GUITAR", "AUTOEQ" }) if (auto* c = xml->getChildByName (tag)) xml->removeChildElement (c, true);
    xml->removeAttribute ("presetName"); apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* HollowProcessor::createEditor() { return new HollowEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new HollowProcessor(); }
