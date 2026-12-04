#include "PluginProcessor.h"
#include "BinaryData.h"
#include <complex>
#include <vector>

const juce::StringArray WoofProcessor::dogNames { "Kick", "Toms", "Snare", "Hi-hat" };
const juce::StringArray WoofProcessor::pitchIds { "pitchKick", "pitchToms", "pitchSnare", "pitchHihat" };

namespace
{
    // ATTACK detection tuning (chosen on test signals: fast hi-hat rolls, double kicks, ghost notes)
    constexpr float attackJumpDb = 6.0f;     // the fast envelope must jump 6 dB above the slow one
    constexpr float attackRearmDb = 3.0f;    // re-arm once the hit has fallen 3 dB from its own peak
    constexpr double attackFastMs = 5.0;     // fast envelope release
    constexpr double attackSlowMs = 4.0;     // slow envelope time constant
    constexpr double attackHoldMs = 15.0;    // at most one bark every 15 ms
    constexpr double chokeMs = 5.0;          // a new bark fades the previous one out in 5 ms

    // Loudness match
    constexpr double lookaheadMs = 50.0;     // dry delay = hit measurement window
    constexpr double barkLoudnessWindowS = 0.4;

    // Added to every bark after the dB(A) loudness match. dB(A) hardly counts the low end of a kick, so a bark matched
    // in dB(A) alone sounded much weaker than the drums at MIX 50 %. Value set by ear (9 + 20 log10 (0.6) dB).
    constexpr float barkGainDb = 4.563025f;
}

// ------------------------------------------------------------------ loudness weightings
namespace
{
    using Coefs = std::array<double, 6>;   // b0 b1 b2 a0 a1 a2

    // analog 2nd-order section (b2 s^2 + b1 s + b0) / (a2 s^2 + a1 s + a0) -> bilinear transform
    Coefs bilinear (double b2, double b1, double b0, double a2, double a1, double a0, double fs)
    {
        const double K = 2.0 * fs, K2 = K * K;
        return { b2 * K2 + b1 * K + b0, 2.0 * (b0 - b2 * K2), b2 * K2 - b1 * K + b0,
                 a2 * K2 + a1 * K + a0, 2.0 * (a0 - a2 * K2), a2 * K2 - a1 * K + a0 };
    }

    // RBJ cookbook biquads
    Coefs rbj (char kind, double f0, double q, double gainDb, double fs)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double c = std::cos (w), al = std::sin (w) / (2.0 * q);
        if (kind == 'h') return { (1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al };
        if (kind == 'l') return { (1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al };
        return { 1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A };   // peak
    }

    std::complex<double> responseAt (const Coefs& k, double f, double fs)
    {
        const auto z1 = std::polar (1.0, -2.0 * juce::MathConstants<double>::pi * f / fs);
        const auto z2 = z1 * z1;
        return (k[0] + k[1] * z1 + k[2] * z2) / (k[3] + k[4] * z1 + k[5] * z2);
    }
}

void WoofProcessor::Weighting::prepare (int type, double fs)
{
    std::vector<Coefs> sections;
    if (type == weightLufs)
    {
        // ITU-R BS.1770 K-weighting: high shelf (+4 dB above about 1.7 kHz) then RLB high-pass (about 38 Hz)
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs);
        const double Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        sections.push_back ({ Vh + Vb * K / Q + K * K, 2.0 * (K * K - Vh), Vh - Vb * K / Q + K * K,
                              1.0 + K / Q + K * K, 2.0 * (K * K - 1.0), 1.0 - K / Q + K * K });
        const double f1 = 38.13547087602444, Q1 = 0.5003270373238773;
        const double K1 = std::tan (juce::MathConstants<double>::pi * f1 / fs);
        const double a0 = 1.0 + K1 / Q1 + K1 * K1;
        sections.push_back ({ a0, -2.0 * a0, a0, a0, 2.0 * (K1 * K1 - 1.0), 1.0 - K1 / Q1 + K1 * K1 });
    }
    else if (type == weightA)
    {
        // IEC 61672 A-weighting, analog poles at 20.6 Hz (x2), 107.7 Hz, 737.9 Hz, 12194 Hz (x2)
        const double tp = 2.0 * juce::MathConstants<double>::pi;
        const double w1 = tp * 20.598997, w2 = tp * 107.65265, w3 = tp * 737.86223, w4 = tp * 12194.217;
        sections.push_back (bilinear (1, 0, 0, 1, 2 * w1, w1 * w1, fs));
        sections.push_back (bilinear (1, 0, 0, 1, w2 + w3, w2 * w3, fs));
        sections.push_back (bilinear (0, 0, 1, 1, 2 * w4, w4 * w4, fs));
    }
    else
    {
        // ISO 226:2003, 80 phon, fitted with 3 biquads (rms error 1.9 dB, 20 Hz - 12.5 kHz)
        sections.push_back (rbj ('h', 178.0, 0.446, 0.0, fs));
        sections.push_back (rbj ('p', 3514.0, 3.325, 7.29, fs));
        sections.push_back (rbj ('l', juce::jmin (10537.0, 0.45 * fs), 0.300, 0.0, fs));
    }

    count = (int) sections.size();
    std::complex<double> h (1.0, 0.0);
    for (int i = 0; i < count; ++i)
    {
        const auto& k = sections[(size_t) i];
        for (int j = 0; j < 3; ++j)
        {
            b[i][j] = k[(size_t) j] / k[3];
            a[i][j] = k[(size_t) j + 3] / k[3];
        }
        h *= responseAt (k, 1000.0, fs);
    }
    gain = 1.0 / std::abs (h);                                   // 0 dB at 1 kHz
    reset();
}

void WoofProcessor::Weighting::reset()
{
    for (auto& st : s)
        st[0] = st[1] = 0.0;
}

float WoofProcessor::Weighting::process (float xIn)
{
    double x = xIn * gain;
    for (int i = 0; i < count; ++i)          // transposed direct form II
    {
        const double y = b[i][0] * x + s[i][0];
        s[i][0] = b[i][1] * x - a[i][1] * y + s[i][1];
        s[i][1] = b[i][2] * x - a[i][2] * y;
        x = y;
    }
    return (float) x;
}

// The 400 ms loudness of a hit, estimated from the weighted RMS of its first 10 / 20 / 50 ms.
// Offsets = mean of (400 ms loudness - early RMS) over synthetic kicks, snares and hats,
// measured per weighting.
float WoofProcessor::hitLoudnessFromWindow (double meanSquare, double windowMs, int weighting)
{
    static const double offsets[numWeightings][3] = {
        { -10.6, -9.7, -7.7 },     // LUFS (K)
        { -12.5, -10.9, -8.3 },    // dB(A)
        { -12.2, -10.8, -8.2 },    // ISO 80
    };
    const auto& o = offsets[juce::jlimit (0, numWeightings - 1, weighting)];
    const double rmsDb = 10.0 * std::log10 (meanSquare + 1.0e-20);
    const double w = juce::jlimit (10.0, 50.0, windowMs);
    double offset;
    if (w <= 20.0)
        offset = juce::jmap (std::log (w), std::log (10.0), std::log (20.0), o[0], o[1]);
    else
        offset = juce::jmap (std::log (w), std::log (20.0), std::log (50.0), o[1], o[2]);
    return (float) (rmsDb + offset);
}

// MIX law: the barks fade in from 0 to 50 %, then the original drums fade out from 50 to 100 %.
float WoofProcessor::dryGainForMix (float mixPercent) { return juce::jlimit (0.0f, 1.0f, (100.0f - mixPercent) / 50.0f); }
float WoofProcessor::barkGainForMix (float mixPercent) { return juce::jlimit (0.0f, 1.0f, mixPercent / 50.0f); }

// ------------------------------------------------------------------ setup
WoofProcessor::WoofProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    dogParam = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter ("dog"));
    sensitivityParam = dynamic_cast<juce::AudioParameterFloat*> (apvts.getParameter ("sensitivity"));
    bypassParam = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter ("bypass"));
    mixParam = dynamic_cast<juce::AudioParameterFloat*> (apvts.getParameter ("mix"));
    for (int d = 0; d < numDogs; ++d)
        pitchParams[(size_t) d] = dynamic_cast<juce::AudioParameterFloat*> (apvts.getParameter (pitchIds[d]));
    loadSounds();
}

juce::AudioProcessorValueTreeState::ParameterLayout WoofProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "dog", 1 }, "Drum", dogNames, 0));
    // SENSITIVITY: more = more barks (threshold = -60 dBFS x sensitivity / 100). It starts at 16.7 % (-10 dBFS): on
    // a new instance only the loudest hits bark until SENSITIVITY is turned up
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "sensitivity", 1 }, "Sensitivity",
                                                             juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 16.7f,
                                                             juce::AudioParameterFloatAttributes().withLabel ("%")));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "bypass", 1 }, "Bypass", false));
    // MIX: 0 % = drums only, 50 % = drums + barks, 100 % = barks only (the bark always follows the hit's loudness)
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "mix", 1 }, "Mix",
                                                             juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 50.0f,
                                                             juce::AudioParameterFloatAttributes().withLabel ("%")));
    // sampler-style pitch of each dog's bark, in semitones (lower = slower = longer = a bigger dog)
    for (int d = 0; d < numDogs; ++d)
        layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { pitchIds[d], 1 }, dogNames[d] + " Pitch",
                                                                 juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                                                                 juce::AudioParameterFloatAttributes().withLabel ("st")));
    return layout;
}

void WoofProcessor::loadSounds()
{
    struct Res { const char* data; int size; };
    const Res res[numDogs] = {
        // Own recordings (see SOUND_LICENSES.md)
        { BinaryData::tank_wav, BinaryData::tank_wavSize },     // Kick
        { BinaryData::dude_wav, BinaryData::dude_wavSize },     // Toms
        { BinaryData::jet_wav,  BinaryData::jet_wavSize },      // Snare
        { BinaryData::diva_wav, BinaryData::diva_wavSize },     // Hi-hat
    };

    juce::WavAudioFormat wav;
    for (int i = 0; i < numDogs; ++i)
    {
        auto stream = std::make_unique<juce::MemoryInputStream> (res[i].data, (size_t) res[i].size, false);
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (stream.release(), true));
        if (reader == nullptr)
            continue;
        auto& s = sounds[(size_t) i];
        s.sampleRate = reader->sampleRate;
        s.data.setSize (1, (int) reader->lengthInSamples);
        reader->read (&s.data, 0, (int) reader->lengthInSamples, 0, true, false);

        // loudness of the bark for each weighting: weighted mean square over a fixed 400 ms window
        const int window = (int) (barkLoudnessWindowS * s.sampleRate);
        const float* d = s.data.getReadPointer (0);
        for (int w = 0; w < numWeightings; ++w)
        {
            Weighting k;
            k.prepare (w, s.sampleRate);
            double sum = 0.0;
            for (int n = 0; n < s.data.getNumSamples() && n < window; ++n)
            {
                const double z = k.process (d[n]);
                sum += z * z;
            }
            s.loudness[(size_t) w] = (float) (10.0 * std::log10 (sum / window + 1.0e-20));
        }

        // same loudness for each whole semitone of pitch, the bark being read faster or slower
        // with the same linear interpolation as the playback (0 st = the value above, exactly)
        const int len = s.data.getNumSamples();
        for (int k = 0; k < numPitchSteps; ++k)
        {
            const int st = k - pitchStepsBelow;
            if (st == 0)
            {
                s.pitchLoudness[(size_t) k] = s.loudness;
                continue;
            }
            const double step = std::pow (2.0, st / 12.0);
            for (int w = 0; w < numWeightings; ++w)
            {
                Weighting k2;
                k2.prepare (w, s.sampleRate);
                double sum = 0.0, pos = 0.0;
                for (int n = 0; n < window; ++n, pos += step)
                {
                    const int i0 = (int) pos;
                    if (i0 + 1 >= len)
                        break;
                    const double x = d[i0] + (pos - i0) * (d[i0 + 1] - d[i0]);
                    const double z = k2.process ((float) x);
                    sum += z * z;
                }
                s.pitchLoudness[(size_t) k][(size_t) w] = (float) (10.0 * std::log10 (sum / window + 1.0e-20));
            }
        }
    }
}

// loudness of a bark played at a given pitch (linear between whole semitones)
float WoofProcessor::barkLoudness (int dog, int weighting, float pitchSt) const
{
    const auto& s = sounds[(size_t) dog];
    if (pitchSt == 0.0f)
        return s.loudness[(size_t) weighting];
    const float x = juce::jlimit (0.0f, (float) (numPitchSteps - 1), pitchSt + (float) pitchStepsBelow);
    const int k0 = juce::jmin ((int) x, numPitchSteps - 2);
    const float f = x - (float) k0;
    return s.pitchLoudness[(size_t) k0][(size_t) weighting] * (1.0f - f) + s.pitchLoudness[(size_t) k0 + 1][(size_t) weighting] * f;
}

void WoofProcessor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
    auto coef = [sampleRate] (double ms) { return (float) std::exp (-1.0 / (ms * 0.001 * sampleRate)); };

    releaseCoef = coef (10.0);
    holdSamples = (int) (0.060 * sampleRate);
    envelope = 0.0f;
    armed = true;
    holdLeft = 0;

    fastRelease = coef (attackFastMs);
    slowCoef = 1.0f - coef (attackSlowMs);
    attackHoldSamples = (int) (attackHoldMs * 0.001 * sampleRate);
    chokeSamples = juce::jmax (1, (int) (chokeMs * 0.001 * sampleRate));
    fastEnv = slowEnv = attackPeak = 0.0f;
    attackArmed = true;
    attackHoldLeft = 0;

    lookahead = (int) std::round (lookaheadMs * 0.001 * sampleRate);
    setLatencySamples (lookahead);
    delayBuffer.setSize (2, lookahead);
    delayBuffer.clear();
    delayPos = 0;
    for (auto& chWeights : weights)
        for (int w = 0; w < numWeightings; ++w)
            chWeights[(size_t) w].prepare (w, sampleRate);
    for (auto& p : pending)
        p.active = false;

    gainSmoothCoef = 1.0f - coef (1.0);
    dryMixGain = dryGainForMix (mixParam->get());
    barkMixGain = barkGainForMix (mixParam->get());
    for (auto& v : voices)
        v.dog = -1;
}

bool WoofProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

int WoofProcessor::startVoice (int dog, float gain, bool chokeOthers, float pitchSt)
{
    if (chokeOthers)
        for (auto& o : voices)
            if (o.dog >= 0 && o.fadeLeft == 0)
                o.fadeLeft = chokeSamples;

    const int index = nextVoice;
    auto& v = voices[(size_t) index];
    nextVoice = (nextVoice + 1) % (int) voices.size();
    v.dog = dog;
    v.pos = 0.0;
    v.step = sounds[(size_t) dog].sampleRate / hostRate;
    if (pitchSt != 0.0f)
        v.step *= std::pow (2.0, pitchSt / 12.0);   // pitch
    v.gain = gain;
    v.fadeLeft = 0;
    barkCounter.fetch_add (1);
    return index;
}

bool WoofProcessor::detectAttack (float level, float threshold)
{
    static const float jump = juce::Decibels::decibelsToGain (attackJumpDb);
    static const float rearm = juce::Decibels::decibelsToGain (-attackRearmDb);

    fastEnv = std::max (level, fastEnv * fastRelease);
    slowEnv += (fastEnv - slowEnv) * slowCoef;
    if (attackHoldLeft > 0)
        --attackHoldLeft;

    if (attackArmed)
    {
        if (attackHoldLeft == 0 && fastEnv >= threshold && fastEnv >= slowEnv * jump)
        {
            attackArmed = false;
            attackHoldLeft = attackHoldSamples;
            attackPeak = fastEnv;
            return true;
        }
        return false;
    }
    attackPeak = std::max (attackPeak, fastEnv);
    if (fastEnv < attackPeak * rearm)
        attackArmed = true;
    return false;
}

// ------------------------------------------------------------------ audio
void WoofProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numCh = getTotalNumOutputChannels();
    const int n = buffer.getNumSamples();
    for (int ch = getTotalNumInputChannels(); ch < numCh; ++ch)
        buffer.clear (ch, 0, n);

    // input peak for an interface meter (undelayed input, also in bypass)
    float blockPeak = 0.0f;
    for (int ch = 0; ch < numCh; ++ch)
        blockPeak = std::max (blockPeak, buffer.getMagnitude (ch, 0, n));
    float prev = inputPeak.load();
    while (blockPeak > prev && ! inputPeak.compare_exchange_weak (prev, blockPeak)) {}

    const int dog = dogParam->getIndex();
    constexpr bool attackMode = true;          // ATTACK detection only (a new bark cuts the previous one)
    const bool preview = previewRequested.exchange (false);
    const bool bypassed = bypassParam->get();
    constexpr int weighting = weightA;         // dB(A) only, chosen by ear (LUFS and ISO 80 are computed, unused)
    const float threshold = juce::Decibels::decibelsToGain (thresholdDbForSensitivity (sensitivityParam->get()));
    const float mix = mixParam->get();
    std::array<float, numDogs> pitchSt {};     // one pitch per dog
    for (int d = 0; d < numDogs; ++d)
        pitchSt[(size_t) d] = pitchParams[(size_t) d]->get();
    const float dryTarget = bypassed ? 1.0f : dryGainForMix (mix);   // bypass: original drums at full level
    const float barkTarget = barkGainForMix (mix);

    if (bypassed)
    {
        // the barks still playing fade out in 5 ms (as a choke) instead of stopping dead (click)
        for (auto& v : voices)
            if (v.dog >= 0 && v.fadeLeft == 0)
                v.fadeLeft = chokeSamples;
        for (auto& p : pending)
            p.active = false;
    }
    else if (preview)
    {
        // click preview (interface hook): at the loudness of the last detected hit, + barkGainDb like a real bark
        startVoice (dog, juce::Decibels::decibelsToGain (lastHitLoudness[(size_t) weighting] - barkLoudness (dog, weighting, pitchSt[(size_t) dog]) + barkGainDb),
                    attackMode, pitchSt[(size_t) dog]);
    }

    for (int i = 0; i < n; ++i)
    {
        // --- undelayed input: detection and hit measurement
        // the hit's power is the mean of the weighted power of each channel (as in BS.1770), so a stereo track is
        // measured like a mono one: left and right cannot cancel each other.
        float level = 0.0f;
        std::array<double, numWeightings> zsq {};
        const int measuredCh = juce::jmin (numCh, 2);
        for (int ch = 0; ch < numCh; ++ch)
        {
            const float x = buffer.getSample (ch, i);
            level = std::max (level, std::abs (x));
            if (ch < measuredCh)
                for (int w = 0; w < numWeightings; ++w)
                {
                    const double z = weights[(size_t) ch][(size_t) w].process (x);
                    zsq[(size_t) w] += z * z;
                }
        }
        for (auto& e : zsq)
            e /= (double) juce::jmax (1, measuredCh);

        // the detector keeps running in bypass (its result is ignored), so it is in step with the track
        // when BYPASS is released: no bark on a sound that started during bypass.
        const bool hit = detectAttack (level, threshold);
        if (! bypassed)
        {
            if (hit)
            {
                for (auto& p : pending)          // the previous hit's measurement stops here
                    p.measuring = false;
                auto& p = pending[(size_t) nextPending];
                nextPending = (nextPending + 1) % (int) pending.size();
                p.active = true;
                p.measuring = true;
                p.dog = dog;
                p.countdown = lookahead;
                p.energy = {};
                p.count = 0;
            }

            for (auto& p : pending)
            {
                if (! p.active)
                    continue;
                if (p.measuring)
                {
                    for (int w = 0; w < numWeightings; ++w)
                        p.energy[(size_t) w] += zsq[(size_t) w];
                    ++p.count;
                }
                if (--p.countdown <= 0)
                {
                    // the delayed dry reaches the hit now: start the bark at the hit's loudness + barkGainDb
                    const double ms = 1000.0 * juce::jmax (1, p.count) / hostRate;
                    for (int w = 0; w < numWeightings; ++w)
                        lastHitLoudness[(size_t) w] = hitLoudnessFromWindow (p.energy[(size_t) w] / juce::jmax (1, p.count), ms, w);
                    startVoice (p.dog, juce::Decibels::decibelsToGain (lastHitLoudness[(size_t) weighting]
                                                                       - barkLoudness (p.dog, weighting, pitchSt[(size_t) p.dog]) + barkGainDb), attackMode, pitchSt[(size_t) p.dog]);
                    p.active = false;
                }
            }
        }

        // --- dry delay line (lookahead, kept in bypass so the latency never changes)
        for (int ch = 0; ch < numCh; ++ch)
        {
            const int c = juce::jmin (ch, 1);
            const float x = buffer.getSample (ch, i);
            const float delayed = lookahead > 0 ? delayBuffer.getSample (c, delayPos) : x;
            if (lookahead > 0)
                delayBuffer.setSample (c, delayPos, x);
            buffer.setSample (ch, i, delayed);
        }
        if (lookahead > 0)
            delayPos = (delayPos + 1) % lookahead;

        // --- barks, mixed on top of the delayed drums
        float out = 0.0f;
        for (auto& v : voices)
        {
            if (v.dog < 0)
                continue;
            const auto& data = sounds[(size_t) v.dog].data;
            const int len = data.getNumSamples();
            const int i0 = (int) v.pos;
            if (i0 + 1 >= len)
            {
                v.dog = -1;
                continue;
            }
            float fade = 1.0f;
            if (v.fadeLeft > 0)
            {
                fade = (float) v.fadeLeft / (float) chokeSamples;
                if (--v.fadeLeft == 0)
                {
                    v.dog = -1;
                    continue;
                }
            }
            const float frac = (float) (v.pos - i0);
            const float* d = data.getReadPointer (0);
            out += fade * v.gain * (d[i0] + frac * (d[i0 + 1] - d[i0]));
            v.pos += v.step;
        }

        dryMixGain += (dryTarget - dryMixGain) * gainSmoothCoef;
        barkMixGain += (barkTarget - barkMixGain) * gainSmoothCoef;
        out *= barkMixGain;

        for (int ch = 0; ch < numCh; ++ch)
            buffer.setSample (ch, i, buffer.getSample (ch, i) * dryMixGain + out);
    }

    // is a bark heard at the end of this block? (interface hook barkPlaying)
    bool playing = false;
    for (const auto& v : voices)
        playing = playing || v.dog >= 0;
    barkPlaying.store (playing && barkTarget > 0.0f);
}

void WoofProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void WoofProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* WoofProcessor::createEditor()
{
    return new juce::GenericAudioProcessorEditor (*this);   // standard JUCE parameter panel
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new WoofProcessor();
}
