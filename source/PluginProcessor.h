#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>

// Woof Trigger Basic - TwinRoots Audio
// A drum trigger that barks. Put one instance on each drum track and choose its drum part (Kick, Toms, Snare or
// Hi-hat): every detected hit plays the bark of the dog for that drum, at the loudness of the hit.
//
// How it works
// - Detection (ATTACK): a hit is a sudden jump in level. A fast envelope must rise 6 dB above a slow one, above the
//   threshold set by Sensitivity (0-100 % = 0 to -60 dBFS). This catches fast hi-hat rolls that a plain level
//   threshold misses. At most one bark every 15 ms; a new bark fades the previous one out in 5 ms.
// - Level match: the dry signal is delayed by 50 ms (latency reported to the host, which compensates it). During
//   those 50 ms the hit's loudness is measured (A-weighted; mean power of the channels, so a stereo track behaves
//   like a mono one). The bark then starts aligned with the hit, at the hit's loudness + barkGainDb.
// - Mix: 0 % = drums only, 50 % = drums and barks at full level, 100 % = barks only.
// - Pitch: one setting per drum part, sampler style (-12..+12 semitones; lower = slower = a bigger dog). The level
//   match follows the pitch.
// - Bypass: the original drums, with the same latency; the barks still playing fade out in 5 ms.
// This basic version uses the standard JUCE parameter panel (no pictures). The sound is the same as the full version.
class WoofProcessor : public juce::AudioProcessor
{
public:
    static constexpr int numDogs = 4;
    static const juce::StringArray dogNames;   // "Kick", "Toms", "Snare", "Hi-hat"
    static const juce::StringArray pitchIds;   // "pitchKick", "pitchToms", "pitchSnare", "pitchHihat"
    // SENSITIVITY (0-100 %) to detection threshold (dBFS)
    static float thresholdDbForSensitivity (float percent) { return -60.0f * percent / 100.0f; }
    static float sensitivityForThresholdDb (float db) { return -100.0f * db / 60.0f; }
    enum Mode { modeThreshold = 0, modeAttack = 1 };
    enum WeightingType { weightLufs = 0, weightA = 1, weightIso80 = 2, numWeightings = 3 };

    WoofProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.5; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    // Interface hooks, for anyone who builds a custom interface (the standard JUCE panel of this basic version does
    // not use them):
    // - plays the bark of the chosen dog once, at the loudness of the last detected hit (e.g. on a click);
    void requestPreview() { previewRequested.store (true); }
    // - incremented every time a bark starts (hit or preview);
    std::atomic<int> barkCounter { 0 };
    // - highest input peak (linear) since the interface last read it; the interface resets it to 0;
    std::atomic<float> inputPeak { 0.0f };
    // - true while a bark is playing and MIX lets it through (end of the last block).
    std::atomic<bool> barkPlaying { false };

    juce::AudioProcessorValueTreeState apvts;

    // Loudness estimate of a hit (LUFS-like, 400 ms reference) from its K-weighted mean square
    // measured over the first windowMs milliseconds. Public for the test tools.
    static float hitLoudnessFromWindow (double meanSquare, double windowMs, int weighting);
    static float dryGainForMix (float mixPercent);
    static float barkGainForMix (float mixPercent);

private:
    // Loudness weighting filter: up to 3 biquads, normalized to 0 dB at 1 kHz, for any sample rate.
    struct Weighting
    {
        void prepare (int type, double sampleRate);
        void reset();
        float process (float x);
        int count = 0;
        double gain = 1.0;
        double b[3][3] {}, a[3][3] {}, s[3][2] {};
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void loadSounds();
    int startVoice (int dog, float gain, bool chokeOthers, float pitchSt);
    float barkLoudness (int dog, int weighting, float pitchSt) const;
    bool detectAttack (float level, float threshold);

    juce::AudioParameterChoice* dogParam = nullptr;
    juce::AudioParameterFloat* sensitivityParam = nullptr;
    juce::AudioParameterBool* bypassParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    std::array<juce::AudioParameterFloat*, numDogs> pitchParams {};   // one per dog
    float dryMixGain = 1.0f, barkMixGain = 1.0f;     // smoothed MIX gains

    static constexpr int pitchStepsBelow = 12, numPitchSteps = 25;   // BARK PITCH -12..+12 st
    struct Sound
    {
        juce::AudioBuffer<float> data;
        double sampleRate = 48000.0;
        std::array<float, numWeightings> loudness {};
        std::array<std::array<float, numWeightings>, numPitchSteps> pitchLoudness {};   // [semitone + 12][weighting]
    };
    std::array<Sound, numDogs> sounds;

    struct Voice
    {
        int dog = -1;
        double pos = 0.0, step = 1.0;
        float gain = 1.0f;
        int fadeLeft = 0;            // > 0: the voice is being cut (choke), fading out
    };
    std::array<Voice, 8> voices;
    int nextVoice = 0;

    // A detected hit waiting for its bark: the hit is measured until the bark starts.
    struct Pending
    {
        bool active = false;
        bool measuring = false;      // stops at the next hit (fast rolls)
        int dog = 0;
        int countdown = 0;           // samples left before the bark starts (aligned with the delayed dry)
        std::array<double, numWeightings> energy {};   // sums of weighted squares, one per weighting
        int count = 0;
    };
    std::array<Pending, 8> pending;
    int nextPending = 0;

    std::atomic<bool> previewRequested { false };

    double hostRate = 48000.0;
    int lookahead = 0;

    // dry delay line (lookahead)
    juce::AudioBuffer<float> delayBuffer;
    int delayPos = 0;

    std::array<std::array<Weighting, numWeightings>, 2> weights;   // [channel][weighting]
    std::array<float, numWeightings> lastHitLoudness { -20.0f, -20.0f, -20.0f };   // used by the click preview

    // Threshold mode state (not used: ATTACK detection only)
    float envelope = 0.0f, releaseCoef = 0.0f;
    bool armed = true;
    int holdLeft = 0, holdSamples = 0;

    // Attack mode state
    float fastEnv = 0.0f, slowEnv = 0.0f, fastRelease = 0.0f, slowCoef = 0.0f, attackPeak = 0.0f;
    bool attackArmed = true;
    int attackHoldLeft = 0, attackHoldSamples = 0;
    int chokeSamples = 0;

    float gainSmoothCoef = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WoofProcessor)
};
