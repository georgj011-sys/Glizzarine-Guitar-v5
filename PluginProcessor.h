#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <array>
#include "Controls.h"

#define GZH_VERSION "V3.1"
#ifndef GZH_BUILD_DATE
 #define GZH_BUILD_DATE __DATE__
#endif

class HollowProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    HollowProcessor();
    ~HollowProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassPrm; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Glizzarine Hollow"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 6.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    juce::AudioProcessorValueTreeState apvts;

    // ---------- presets (message thread)
    static juce::File presetFolder();                // Documents\Glizzarine Hollow\Presets
    static juce::StringArray userPresetNames();
    juce::StringArray allPresetNames() const;        // built-in first, then your own
    void loadPreset (const juce::String& name);
    void stepPreset (int direction);
    bool saveUserPreset (const juce::String& name);
    bool deleteUserPreset (const juce::String& name);
    juce::String currentPresetName() const { return presetName; }

    // ---------- auto EQ (message thread)
    typedef std::array<gz::EqBand, gz::AutoEq::maxBands> Bands;
    void startAnalyze();                             // listens to 30 seconds of playing, then suggests an EQ (and fits the plugin to this guitar)
    void stopAnalyze();
    bool isAnalyzing() const { return analyzing; }
    float analyzeProgress() const { return analyzer.progress(); }
    Bands eqBands() const { return bands; }
    void setEqBand (int index, const gz::EqBand& b);
    void removeEqBand (int index);
    bool addEqBand (float hz, float db);
    void eqBackToSuggestion();
    void clearEq();
    bool hasSuggestion() const { return measuredOk; }
    int eqVersion() const { return eqChanged; }
    const float* measuredShape() const { return measuredOk ? measured : nullptr; }
    const float* goalShape() const { return goal; }
    juce::String goalName() const { return goalTitle; }
    float eqCurveDb (float hz) const;               // what the EQ does at the current Amount
    void chooseGoalFile (const juce::File& file);    // a song whose guitar sounds the way you like
    void useBuiltInGoal();
    bool goalLoading() const { return loadingGoal; }
    juce::String lastMessage() const { return message; }

    std::atomic<float> pulse { 0.0f }, duck { 0.0f }, level { 0.0f };   // level: how loud it plays, 0..1, for the logo

private:
    void timerCallback() override;
    gz::Params readParams() const;
    void setParam (const juce::String& id, float plainValue);
    void applyParams (const gz::Params& p);
    int wantedLatency() const;
    void sendEq();                                   // hands the bands to the audio thread
    void resuggest();

    gz::Engine engine;
    gz::AutoEq analyzer;                             // listens on the audio thread, suggests on the message thread
    std::array<std::atomic<float>*, gz::cCount> raw {};
    std::atomic<float>* rawMode = nullptr; std::atomic<float>* rawFx = nullptr; std::atomic<float>* rawBody = nullptr; std::atomic<float>* rawCompare = nullptr; std::atomic<float>* rawBypass = nullptr; std::atomic<float>* rawSparkle = nullptr; std::atomic<float>* rawLive = nullptr;
    juce::AudioParameterBool* bypassPrm = nullptr;
    juce::AudioBuffer<float> work;
    bool wasPlaying = false;

    // what the plugin knows about the guitar travels between the threads through these
    juce::SpinLock profileLock;
    gz::Profile sharedProfile, incomingProfile;
    bool hasIncoming = false;
    std::atomic<int> learnCommand { 0 };             // 1 = start learning the level and tuning
    std::atomic<int> analyzeCommand { 0 };           // 1 = start listening, 2 = stop (done by the audio thread, which owns the listening)

    // EQ: message thread owns 'bands'; the audio thread gets a copy
    juce::SpinLock eqLock; Bands bands {}, suggestion {}, eqForAudio {}; bool eqPending = true;
    float measured[gz::AutoEq::nb] {}, goal[gz::AutoEq::nb] {}; bool measuredOk = false;
    juce::String goalTitle { "Warm backing guitar (built in)" }, message;
    std::atomic<bool> analyzing { false }, loadingGoal { false }, closing { false };
    juce::SpinLock goalLock; std::vector<float> goalIncoming; juce::String goalIncomingName; bool goalReady = false;
    int eqChanged = 0;
    juce::String presetName { "Warm Guitar" };

    juce::ThreadPool pool { 1 };                     // reads goal songs; last, so it stops first

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HollowProcessor)
};
