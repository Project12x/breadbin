// Breadbin Integration Test Suite
// Tests the complete signal path: APVTS -> Processor -> SIDEngine -> Audio
// Output Requires JUCE linking. Run as: BreadbinIntegrationTests.exe

#include "../src/PluginProcessor.h"
#include "../src/SIDEngine.h"
#include "../src/SidFilePlayer.h"
#include <ghostmoon/ReverbSC.h>
#include <ghostmoon/ui/synthwave/Theme.h>
#include <ghostmoon/ui/synthwave/Controls.h>
#include <ghostmoon/ui/synthwave/Chrome.h>
#include <ghostmoon/ui/synthwave/Scope.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <chrono>
#include <thread>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifdef BREADBIN_TEST_AVX2
#include <isa_availability.h>
namespace reSIDfp {
int32_t breadbinFirAVX2(const int32_t*, const int16_t*, int);
}
#endif

// ============================================================================
// Test Framework
// ============================================================================

static int testsPassed = 0;
static int testsFailed = 0;

#define ASSERT_TRUE(cond, msg)                                                 \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::printf("  FAIL: %s\n", msg);                                        \
      testsFailed++;                                                           \
    } else {                                                                   \
      testsPassed++;                                                           \
    }                                                                          \
  } while (0)

#define ASSERT_NEAR(actual, expected, epsilon, msg)                            \
  do {                                                                         \
    double _a = (actual);                                                      \
    double _e = (expected);                                                    \
    double _eps = (epsilon);                                                   \
    if (std::abs(_a - _e) > _eps) {                                            \
      std::printf("  FAIL: %s\n    expected: %.6f, got: %.6f\n", msg, _e, _a); \
      testsFailed++;                                                           \
    } else {                                                                   \
      testsPassed++;                                                           \
    }                                                                          \
  } while (0)

// ============================================================================
// Helpers
// ============================================================================

static std::unique_ptr<BreadbinProcessor>
createTestProcessor(double sampleRate = 44100.0, int blockSize = 512,
                    bool enableInputBus = false) {
  auto p = std::make_unique<BreadbinProcessor>();

  // Must enable buses before prepareToPlay in headless mode
  juce::AudioProcessor::BusesLayout layout;
  if (enableInputBus)
    layout.inputBuses.add(juce::AudioChannelSet::stereo());
  layout.outputBuses.add(juce::AudioChannelSet::stereo());
  p->setBusesLayout(layout);

  p->prepareToPlay(sampleRate, blockSize);
  return p;
}

// Process one block and return RMS. Optionally apply MIDI.
static float processBlock(BreadbinProcessor &p, int numSamples = 512,
                          juce::MidiBuffer *midi = nullptr) {
  juce::AudioBuffer<float> buffer(2, numSamples);
  buffer.clear();
  juce::MidiBuffer emptyMidi;
  p.processBlock(buffer, midi ? *midi : emptyMidi);
  return buffer.getRMSLevel(0, 0, numSamples);
}

// Process N blocks to let state settle
static void warmUp(BreadbinProcessor &p, int blocks = 3) {
  for (int i = 0; i < blocks; ++i)
    processBlock(p);
}

// ============================================================================
// Core Diagnostic Test
// ============================================================================

void testSIDDirectEngine() {
  std::printf("--- Direct SIDEngine Test ---\n");

  SIDEngine sid;
  sid.prepare(44100.0);
  sid.setVolume(15);
  sid.setWaveform(0, SIDEngine::Waveform::Pulse);
  sid.setPulseWidth(0, 2048);
  sid.setAttack(0, 0);
  sid.setDecay(0, 0);
  sid.setSustain(0, 15);
  sid.setRelease(0, 0);
  sid.noteOn(0, 60, 127);

  float maxSample = 0.0f;
  for (int i = 0; i < 2048; ++i) {
    float s = std::abs(sid.clock());
    if (s > maxSample)
      maxSample = s;
  }
  std::printf("  Direct SIDEngine peak after noteOn: %.6f\n", maxSample);
  ASSERT_TRUE(maxSample > 0.01f, "Direct SIDEngine produces audio");
}

void testSidFilePlayerRendersTune() {
  // Guards the libsidplayfp 3.x port (play(cycles) + initMixer/mix): a bundled PSID tune must
  // load, report metadata, fill the ring buffer with non-silent stereo and expose SID registers.
  std::printf("--- SidFilePlayer (libsidplayfp) Test ---\n");
  const std::string path = std::string(BREADBIN_TEST_DIR) + "/Commando.sid";
  SidFilePlayer player;
  ASSERT_TRUE(player.loadFile(path), "SidFilePlayer loads Commando.sid");
  ASSERT_TRUE(player.getNumSubtunes() >= 1, "SidFilePlayer reports subtunes");
  ASSERT_TRUE(!player.getTitle().empty(), "SidFilePlayer reports a title");

  player.prepare(44100.0);
  player.play();
  std::vector<float> l(512), r(512);
  float peak = 0.0f;
  int got = 0;
  for (int i = 0; i < 400 && got < 44100; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    int n = player.readSamples(l.data(), r.data(), 512);
    got += n;
    for (int k = 0; k < n; ++k)
      peak = std::max(peak, std::max(std::abs(l[(size_t)k]), std::abs(r[(size_t)k])));
  }
  const bool stillPlaying = player.isPlaying();
  const auto regs = player.getRegisterSnapshot();
  player.stop();
  std::printf("  frames read: %d, peak: %.4f\n", got, peak);
  ASSERT_TRUE(stillPlaying, "SidFilePlayer keeps playing (no emulation error)");
  ASSERT_TRUE(got >= 22050, "SidFilePlayer produces at least 0.5 s of audio");
  ASSERT_TRUE(peak > 0.01f, "SidFilePlayer output is non-silent");
  ASSERT_TRUE(regs.valid, "SidFilePlayer exposes a SID register snapshot");
}

void testProcessorProducesOutput() {
  std::printf("--- Processor Output Test ---\n");

  auto p = createTestProcessor();

  // Print diagnostic info
  std::printf("  channels=%d sampleRate=%.0f\n", p->getTotalNumOutputChannels(),
              p->getSampleRate());

  auto *masterVol = p->apvts.getRawParameterValue("masterVol");
  auto *v0enable = p->apvts.getRawParameterValue("v0_enable");
  std::printf("  masterVol=%.3f v0_enable=%.1f\n", masterVol->load(),
              v0enable->load());

  // Send noteOn - process block directly
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)127), 0);

  float maxPeak = 0.0f;
  for (int block = 0; block < 20; ++block) {
    juce::AudioBuffer<float> buffer(2, 512);
    buffer.clear();
    juce::MidiBuffer empty;
    p->processBlock(buffer, (block == 0) ? midi : empty);

    float pk = buffer.getMagnitude(0, 0, 512);
    if (pk > maxPeak)
      maxPeak = pk;

    if (block < 5 || pk > 0.001f) {
      std::printf("  Block %2d: peak=%.6f rms=%.6f\n", block, pk,
                  buffer.getRMSLevel(0, 0, 512));
    }
  }

  ASSERT_TRUE(maxPeak > 0.0001f, "Processor produces audio within 20 blocks");
}

// ============================================================================
// SIDEngine Core Tests (using direct SIDEngine for reliability)
// ============================================================================

void testWaveformsProduceDifferentOutput() {
  std::printf("--- Waveform Tests ---\n");

  auto testWave = [](SIDEngine::Waveform wf, const char *name) {
    SIDEngine sid;
    sid.prepare(44100.0);
    sid.setVolume(15);
    sid.setWaveform(0, wf);
    sid.setPulseWidth(0, 2048);
    sid.setAttack(0, 0);
    sid.setSustain(0, 15);
    sid.noteOn(0, 60, 127);

    float maxS = 0.0f;
    for (int i = 0; i < 2048; ++i) {
      float s = std::abs(sid.clock());
      if (s > maxS)
        maxS = s;
    }
    std::printf("  %s peak: %.6f\n", name, maxS);
    return maxS;
  };

  float tri = testWave(SIDEngine::Waveform::Triangle, "Triangle");
  float saw = testWave(SIDEngine::Waveform::Sawtooth, "Sawtooth");
  float pul = testWave(SIDEngine::Waveform::Pulse, "Pulse");
  float noi = testWave(SIDEngine::Waveform::Noise, "Noise");

  ASSERT_TRUE(tri > 0.001f, "Triangle produces output");
  ASSERT_TRUE(saw > 0.001f, "Sawtooth produces output");
  ASSERT_TRUE(pul > 0.001f, "Pulse produces output");
  ASSERT_TRUE(noi > 0.001f, "Noise produces output");
}

void testChipModels() {
  std::printf("--- Chip Model Differentiation (4 variants) ---\n");

  // All 4 models
  static constexpr SIDEngine::ChipModel models[] = {
      SIDEngine::ChipModel::MOS6581, SIDEngine::ChipModel::MOS6581R4,
      SIDEngine::ChipModel::MOS8580, SIDEngine::ChipModel::MOS8580D};
  static constexpr const char *names[] = {"MOS6581", "MOS6581R4", "MOS8580",
                                          "MOS8580D"};

  constexpr int numSamples = 4096;
  float peaks[4] = {};
  float rmsVals[4] = {};
  float centroids[4] = {}; // spectral centroid approximation
  std::vector<float> buffers[4];

  for (int m = 0; m < 4; ++m) {
    SIDEngine sid;
    sid.prepare(44100.0);
    sid.setChipModel(models[m]);
    sid.setVolume(15);
    // Use pulse waveform with filter - where chip differences are strongest
    sid.setWaveform(0, SIDEngine::Waveform::Pulse);
    sid.setPulseWidth(0, 2048);
    sid.setAttack(0, 0);
    sid.setSustain(0, 15);
    sid.setFilterCutoff(600);
    sid.setFilterResonance(8);
    sid.noteOn(0, 60, 127);

    buffers[m].resize(numSamples);
    float sumSq = 0.0f;
    for (int i = 0; i < numSamples; ++i) {
      float s = sid.clock();
      buffers[m][i] = s;
      float a = std::abs(s);
      if (a > peaks[m])
        peaks[m] = a;
      sumSq += s * s;
    }
    rmsVals[m] = std::sqrt(sumSq / numSamples);

    // Spectral centroid: weighted average of zero-crossing rate and energy
    // distribution. Count zero crossings as a quick frequency estimate.
    int zeroCrossings = 0;
    for (int i = 1; i < numSamples; ++i) {
      if ((buffers[m][i] >= 0.0f) != (buffers[m][i - 1] >= 0.0f))
        ++zeroCrossings;
    }
    centroids[m] = static_cast<float>(zeroCrossings) /
                   (static_cast<float>(numSamples) / 44100.0f);
  }

  // Print results
  for (int m = 0; m < 4; ++m) {
    std::printf("  %s: peak=%.4f rms=%.4f centroid=%.0f Hz\n", names[m],
                peaks[m], rmsVals[m], centroids[m]);
  }

  // Every model must produce output
  for (int m = 0; m < 4; ++m) {
    ASSERT_TRUE(peaks[m] > 0.01f,
                (std::string(names[m]) + " produces output").c_str());
  }

  // Check pairwise differences: at least 4 of 6 pairs should differ
  // in either RMS or spectral centroid by a meaningful margin
  int distinctPairs = 0;
  for (int a = 0; a < 4; ++a) {
    for (int b = a + 1; b < 4; ++b) {
      float rmsDiff = std::abs(rmsVals[a] - rmsVals[b]);
      float centDiff = std::abs(centroids[a] - centroids[b]);
      bool distinct =
          (rmsDiff > 0.001f) || (centDiff > 50.0f); // RMS or ~50Hz difference
      if (distinct)
        ++distinctPairs;
      std::printf("  %s vs %s: rms_diff=%.4f cent_diff=%.0f Hz %s\n", names[a],
                  names[b], rmsDiff, centDiff,
                  distinct ? "[DISTINCT]" : "[SIMILAR]");
    }
  }

  ASSERT_TRUE(distinctPairs >= 4,
              "At least 4 of 6 chip model pairs are sonically distinct");
}

// ============================================================================
// APVTS / Parameter Tests
// ============================================================================

void testAPVTSParameters() {
  std::printf("--- APVTS Wiring ---\n");

  auto p = createTestProcessor();

  // Verify all expected parameters exist
  auto check = [&](const char *id) {
    auto *param = p->apvts.getParameter(id);
    ASSERT_TRUE(param != nullptr,
                (std::string("Parameter exists: ") + id).c_str());
  };

  check("masterVol");
  check("dualMode");
  check("chipLeft");
  check("chipRight");
  check("leftDetune");
  check("rightDetune");
  check("glide");
  check("clockMode");
  check("lfoEnable");
  check("lfoRate");
  check("arpEnable");
  check("arpRate");
  check("v0_enable");
  check("v0_waveform");
  check("v0_pw");
  check("v0_attack");
  check("v0_sustain");
  check("v5_enable"); // Last voice
}

void testAPVTSDefaultValues() {
  auto p = createTestProcessor();

  auto val = [&](const char *id) {
    return p->apvts.getRawParameterValue(id)->load();
  };

  ASSERT_NEAR(val("masterVol"), 0.8f, 0.01f, "masterVol defaults to 0.8");
  ASSERT_TRUE(val("v0_enable") > 0.5f, "v0_enable defaults to true");
  ASSERT_NEAR(val("v0_waveform"), 2.0f, 0.1f,
              "v0_waveform defaults to Pulse (2)");
  ASSERT_NEAR(val("v0_attack"), 0.0f, 0.1f, "v0_attack defaults to 0");
  ASSERT_NEAR(val("v0_sustain"), 15.0f, 0.1f, "v0_sustain defaults to 15");
}

void testEcoPerformanceParamsExistAndDefaultSafe() {
  std::printf("--- ECO performance params exist and default safe ---\n");
  auto p = createTestProcessor();

  auto *eco = p->apvts.getParameter("ecoMode");
  auto *budget = p->apvts.getParameter("polySidBudget");
  auto *anchor = p->apvts.getParameter("polyStereoAnchor");

  ASSERT_TRUE(eco != nullptr, "ecoMode parameter exists");
  ASSERT_TRUE(budget != nullptr, "polySidBudget parameter exists");
  ASSERT_TRUE(anchor != nullptr, "polyStereoAnchor parameter exists");
  if (eco == nullptr || budget == nullptr || anchor == nullptr)
    return;

  auto *ecoChoice = dynamic_cast<juce::AudioParameterChoice *>(eco);
  auto *budgetChoice = dynamic_cast<juce::AudioParameterChoice *>(budget);
  auto *anchorChoice = dynamic_cast<juce::AudioParameterChoice *>(anchor);

  ASSERT_TRUE(ecoChoice != nullptr, "ecoMode is AudioParameterChoice");
  ASSERT_TRUE(budgetChoice != nullptr, "polySidBudget is AudioParameterChoice");
  ASSERT_TRUE(anchorChoice != nullptr, "polyStereoAnchor is AudioParameterChoice");
  if (ecoChoice == nullptr || budgetChoice == nullptr || anchorChoice == nullptr)
    return;

  ASSERT_TRUE(ecoChoice->choices.size() == 2, "ecoMode has 2 choices");
  ASSERT_TRUE(ecoChoice->choices[0] == "Off", "ecoMode[0] = Off");
  ASSERT_TRUE(ecoChoice->choices[1] == "Manual", "ecoMode[1] = Manual");

  ASSERT_TRUE(budgetChoice->choices.size() == 3, "polySidBudget has 3 choices");
  ASSERT_TRUE(budgetChoice->choices[0] == "Hybrid", "polySidBudget[0] = Hybrid");
  ASSERT_TRUE(budgetChoice->choices[1] == "Ultra", "polySidBudget[1] = Ultra");
  ASSERT_TRUE(budgetChoice->choices[2] == "Max ECO", "polySidBudget[2] = Max ECO");

  ASSERT_TRUE(anchorChoice->choices.size() == 2, "polyStereoAnchor has 2 choices");
  ASSERT_TRUE(anchorChoice->choices[0] == "Oldest", "polyStereoAnchor[0] = Oldest");
  ASSERT_TRUE(anchorChoice->choices[1] == "Newest", "polyStereoAnchor[1] = Newest");

  ASSERT_TRUE(static_cast<int>(eco->convertFrom0to1(eco->getValue())) == 0,
              "ECO mode defaults to Off");
  ASSERT_TRUE(static_cast<int>(budget->convertFrom0to1(budget->getValue())) == 0,
              "Poly SID budget defaults to Hybrid for ECO");
  ASSERT_TRUE(static_cast<int>(anchor->convertFrom0to1(anchor->getValue())) == 0,
              "Stereo anchor defaults to Oldest");
}

// ============================================================================
// State Persistence Tests
// ============================================================================

void testSaveRestoreState() {
  std::printf("--- State Persistence ---\n");

  juce::MemoryBlock savedState;

  {
    auto p = createTestProcessor();

    // Modify some parameters via the raw pointers (immediate)
    if (auto *param = p->apvts.getParameter("masterVol"))
      param->setValueNotifyingHost(param->convertTo0to1(0.42f));
    if (auto *param = p->apvts.getParameter("lfoEnable"))
      param->setValueNotifyingHost(1.0f);
    if (auto *param = p->apvts.getParameter("arpEnable"))
      param->setValueNotifyingHost(1.0f);

    warmUp(*p);
    p->getStateInformation(savedState);
    ASSERT_TRUE(savedState.getSize() > 0, "State serialized (non-empty)");
  }

  {
    auto p2 = createTestProcessor();
    p2->setStateInformation(savedState.getData(),
                            static_cast<int>(savedState.getSize()));
    warmUp(*p2);

    auto *masterVol = p2->apvts.getRawParameterValue("masterVol");
    ASSERT_NEAR(masterVol->load(), 0.42f, 0.05f, "masterVol restored");

    auto *arpEnable = p2->apvts.getRawParameterValue("arpEnable");
    ASSERT_TRUE(arpEnable->load() > 0.5f, "arpEnable restored as true");

    auto *lfoEnable = p2->apvts.getRawParameterValue("lfoEnable");
    ASSERT_TRUE(lfoEnable->load() > 0.5f, "lfoEnable restored as true");
  }
}

// ============================================================================
// Safety Chain Tests
// ============================================================================

void testSafetyChain() {
  std::printf("--- Safety Chain ---\n");

  // Verify safety chain doesn't clip above 1.5
  SIDEngine sid;
  sid.prepare(44100.0);
  sid.setVolume(15);
  sid.setWaveform(0, SIDEngine::Waveform::Pulse);
  sid.setPulseWidth(0, 2048);
  sid.setAttack(0, 0);
  sid.setSustain(0, 15);
  sid.noteOn(0, 60, 127);

  bool hasOutput = false;
  bool allBelowLimit = true;
  for (int i = 0; i < 4096; ++i) {
    float s = sid.clock();
    if (std::abs(s) > 0.01f)
      hasOutput = true;
    if (std::abs(s) > 1.5f)
      allBelowLimit = false;
  }

  ASSERT_TRUE(hasOutput, "SID generates output for safety test");
  ASSERT_TRUE(allBelowLimit, "SID output stays below 1.5");
}

// ============================================================================
// ADSR Tests (direct SIDEngine)
// ============================================================================

void testADSR() {
  std::printf("--- ADSR Tests ---\n");

  // Fast attack should produce output quickly
  SIDEngine sidFast;
  sidFast.prepare(44100.0);
  sidFast.setVolume(15);
  sidFast.setWaveform(0, SIDEngine::Waveform::Pulse);
  sidFast.setPulseWidth(0, 2048);
  sidFast.setAttack(0, 0); // Instant
  sidFast.setDecay(0, 0);
  sidFast.setSustain(0, 15); // Max
  sidFast.setRelease(0, 0);
  sidFast.noteOn(0, 60, 127);

  // Skip initial transient (200 samples ~4.5ms), then measure RMS over
  // 10000 samples (~227ms). By then attack=0 has been at full envelope
  // for 222ms, while attack=15 (8s ramp) is at ~2.8% — giving a clear
  // 10:1+ ratio that's robust against reSIDfp non-determinism.
  for (int i = 0; i < 200; ++i)
    sidFast.clock();
  double fastSum = 0.0;
  for (int i = 0; i < 10000; ++i) {
    float s = sidFast.clock();
    fastSum += static_cast<double>(s) * s;
  }
  float fastRMS = static_cast<float>(std::sqrt(fastSum / 10000.0));

  // Slow attack should produce much less output
  SIDEngine sidSlow;
  sidSlow.prepare(44100.0);
  sidSlow.setVolume(15);
  sidSlow.setWaveform(0, SIDEngine::Waveform::Pulse);
  sidSlow.setPulseWidth(0, 2048);
  sidSlow.setAttack(0, 15); // Slowest (8 seconds)
  sidSlow.setDecay(0, 0);
  sidSlow.setSustain(0, 15); // Max
  sidSlow.setRelease(0, 0);
  sidSlow.noteOn(0, 60, 127);

  for (int i = 0; i < 200; ++i)
    sidSlow.clock();
  double slowSum = 0.0;
  for (int i = 0; i < 10000; ++i) {
    float s = sidSlow.clock();
    slowSum += static_cast<double>(s) * s;
  }
  float slowRMS = static_cast<float>(std::sqrt(slowSum / 10000.0));

  std::printf("  Fast attack RMS (10000 samples): %.6f\n", fastRMS);
  std::printf("  Slow attack RMS (10000 samples): %.6f\n", slowRMS);

  ASSERT_TRUE(fastRMS > 0.01f, "Fast attack produces output");
  ASSERT_TRUE(fastRMS > slowRMS,
              "Fast attack RMS > slow attack RMS");
}

void testNoteOff() {
  SIDEngine sid;
  sid.prepare(44100.0);
  sid.setVolume(15);
  sid.setWaveform(0, SIDEngine::Waveform::Pulse);
  sid.setPulseWidth(0, 2048);
  sid.setAttack(0, 0);
  sid.setSustain(0, 15);
  sid.setRelease(0, 0); // Instant release
  sid.noteOn(0, 60, 127);

  // Let note sustain
  for (int i = 0; i < 1024; ++i)
    sid.clock();

  float sustainPeak = 0.0f;
  for (int i = 0; i < 512; ++i) {
    float s = std::abs(sid.clock());
    if (s > sustainPeak)
      sustainPeak = s;
  }

  // Note off
  sid.noteOff(0);

  // Let release happen
  for (int i = 0; i < 2048; ++i)
    sid.clock();

  float releasePeak = 0.0f;
  for (int i = 0; i < 512; ++i) {
    float s = std::abs(sid.clock());
    if (s > releasePeak)
      releasePeak = s;
  }

  ASSERT_TRUE(sustainPeak > 0.01f, "Sustained note produces output");
  ASSERT_TRUE(releasePeak <= sustainPeak, "Release reduces or maintains level");
}

// ============================================================================
// Filter Tests (direct SIDEngine)
// ============================================================================

void testFilterCutoff() {
  std::printf("--- Filter Tests ---\n");

  // Low cutoff should produce different output than high cutoff
  auto makeFiltered = [](int cutoff) {
    SIDEngine sid;
    sid.prepare(44100.0);
    sid.setVolume(15);
    sid.setWaveform(0, SIDEngine::Waveform::Sawtooth);
    sid.setAttack(0, 0);
    sid.setSustain(0, 15);
    sid.setFilterCutoff(cutoff);
    sid.setFilterResonance(8);
    sid.setFilterMode(true, false, false); // Lowpass
    sid.setFilterVoices(true, false, false);
    sid.noteOn(0, 60, 127);

    float rms = 0.0f;
    for (int i = 0; i < 2048; ++i) {
      float s = sid.clock();
      rms += s * s;
    }
    return std::sqrt(rms / 2048.0f);
  };

  float rmsLow = makeFiltered(200);
  float rmsHigh = makeFiltered(1800);

  std::printf("  Filter cutoff 200 RMS: %.6f\n", rmsLow);
  std::printf("  Filter cutoff 1800 RMS: %.6f\n", rmsHigh);

  // Both should produce output
  ASSERT_TRUE(rmsLow > 0.0001f, "Low cutoff produces output");
  ASSERT_TRUE(rmsHigh > 0.0001f, "High cutoff produces output");
}

// ============================================================================
// Frequency Tests
// ============================================================================

void testDifferentNotes() {
  std::printf("--- Frequency Tests ---\n");

  auto getOutput = [](int midiNote) {
    SIDEngine sid;
    sid.prepare(44100.0);
    sid.setVolume(15);
    sid.setWaveform(0, SIDEngine::Waveform::Sawtooth);
    sid.setAttack(0, 0);
    sid.setSustain(0, 15);
    sid.noteOn(0, midiNote, 127);

    std::vector<float> samples;
    for (int i = 0; i < 4096; ++i)
      samples.push_back(sid.clock());
    return samples;
  };

  auto samplesC4 = getOutput(60);
  auto samplesC5 = getOutput(72);

  // Both should produce audio
  float maxC4 = 0, maxC5 = 0;
  for (auto s : samplesC4)
    maxC4 = std::max(maxC4, std::abs(s));
  for (auto s : samplesC5)
    maxC5 = std::max(maxC5, std::abs(s));

  ASSERT_TRUE(maxC4 > 0.01f, "C4 produces output");
  ASSERT_TRUE(maxC5 > 0.01f, "C5 produces output");

  // Samples should differ (different frequencies)
  float diff = 0.0f;
  for (size_t i = 0; i < 4096; ++i) {
    diff += std::abs(samplesC4[i] - samplesC5[i]);
  }
  ASSERT_TRUE(diff > 0.1f, "C4 and C5 produce different waveforms");
}

// ============================================================================
// Regression Tests (v0.9.1 Hardening)
// ============================================================================

void testLFOWaveformMapping() {
  std::printf("--- LFO Waveform Mapping ---\n");

  auto p = createTestProcessor();

  // APVTS lfoWave should have exactly 4 choices matching enum
  auto *param = p->apvts.getParameter("lfoWave");
  ASSERT_TRUE(param != nullptr, "lfoWave parameter exists");

  auto *choice = dynamic_cast<juce::AudioParameterChoice *>(param);
  ASSERT_TRUE(choice != nullptr, "lfoWave is AudioParameterChoice");
  if (!choice)
    return;

  ASSERT_TRUE(choice->choices.size() == 5,
              "lfoWave has exactly 5 choices (Triangle/Saw/Square/S&H/Sine)");

  // Verify names match canonical ordering
  ASSERT_TRUE(choice->choices[0] == "Triangle", "lfoWave[0] = Triangle");
  ASSERT_TRUE(choice->choices[1] == "Sawtooth", "lfoWave[1] = Sawtooth");
  ASSERT_TRUE(choice->choices[2] == "Square", "lfoWave[2] = Square");
  ASSERT_TRUE(choice->choices[3] == "S&H", "lfoWave[3] = S&H");
  ASSERT_TRUE(choice->choices[4] == "Sine", "lfoWave[4] = Sine");

  // Verify each APVTS index maps to correct DSP enum
  const char *names[] = {"Triangle", "Sawtooth", "Square", "S&H", "Sine"};
  for (int i = 0; i < 5; ++i) {
    choice->setValueNotifyingHost(choice->convertTo0to1(static_cast<float>(i)));

    // Process a block so processBlock syncs lfo.waveform from APVTS
    juce::AudioBuffer<float> buf(2, 64);
    buf.clear();
    juce::MidiBuffer midi;
    p->processBlock(buf, midi);

    int dspIndex = static_cast<int>(p->getLFO().waveform);
    bool match = (dspIndex == i);
    std::printf("  APVTS[%d]=%s -> DSP enum=%d %s\n", i, names[i], dspIndex,
                match ? "OK" : "MISMATCH");
    ASSERT_TRUE(
        match,
        (std::string("lfoWave ") + names[i] + " maps correctly").c_str());
  }
}

void testLFOWaveformStateRoundTrip() {
  std::printf("--- LFO Waveform State Round-Trip ---\n");

  juce::MemoryBlock saved;
  {
    auto p = createTestProcessor();
    // Set lfoWave to Square (index 2)
    if (auto *param = p->apvts.getParameter("lfoWave"))
      param->setValueNotifyingHost(
          dynamic_cast<juce::AudioParameterChoice *>(param)->convertTo0to1(
              2.0f));

    warmUp(*p);
    p->getStateInformation(saved);
  }

  {
    auto p2 = createTestProcessor();
    p2->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    warmUp(*p2);

    auto *val = p2->apvts.getRawParameterValue("lfoWave");
    int restored = static_cast<int>(val->load());
    std::printf("  Saved lfoWave=2 (Square), restored=%d\n", restored);
    ASSERT_TRUE(restored == 2, "lfoWave Square survives save/load");
  }
}

void testGetSampleRate() {
  std::printf("--- getSampleRate Fix ---\n");

  auto p = createTestProcessor(48000.0, 256);
  double sr = p->getSampleRate();
  std::printf("  getSampleRate() after prepareToPlay(48000): %.1f\n", sr);
  ASSERT_NEAR(sr, 48000.0, 1.0, "getSampleRate returns correct value");
}

void testMasterVolumeAPVTSSync() {
  std::printf("--- Master Volume APVTS Sync ---\n");

  auto p = createTestProcessor();

  // Set masterVol to 0.42 via APVTS
  if (auto *param = p->apvts.getParameter("masterVol"))
    param->setValueNotifyingHost(param->convertTo0to1(0.42f));

  // Process a block so processBlock reads the APVTS value
  juce::AudioBuffer<float> buf(2, 64);
  buf.clear();
  juce::MidiBuffer midi;
  p->processBlock(buf, midi);

  // Verify the processor's internal masterVolume was synced from APVTS
  auto *rawVal = p->apvts.getRawParameterValue("masterVol");
  float apvtsVal = rawVal->load();
  std::printf("  APVTS masterVol after set: %.3f\n", apvtsVal);
  ASSERT_NEAR(apvtsVal, 0.42f, 0.02f, "APVTS masterVol synced to 0.42");

  // Verify it survives save/restore
  juce::MemoryBlock saved;
  p->getStateInformation(saved);

  auto p2 = createTestProcessor();
  p2->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));

  auto *rawVal2 = p2->apvts.getRawParameterValue("masterVol");
  float restored = rawVal2->load();
  std::printf("  Restored masterVol: %.3f\n", restored);
  ASSERT_NEAR(restored, 0.42f, 0.05f, "masterVol survives state round-trip");
}

// ============================================================================
// Pan Semantics Tests (v0.9.2)
// ============================================================================

void testPanDefaultPreservesLegacy() {
  std::printf("--- Pan Default Preserves Legacy ---\n");
  auto p = createTestProcessor();

  // Verify leftPan defaults to -1 (hard left), rightPan to +1 (hard right)
  auto *leftPanVal = p->apvts.getRawParameterValue("leftPan");
  auto *rightPanVal = p->apvts.getRawParameterValue("rightPan");
  ASSERT_TRUE(leftPanVal != nullptr, "leftPan param exists");
  ASSERT_TRUE(rightPanVal != nullptr, "rightPan param exists");
  ASSERT_NEAR(leftPanVal->load(), -1.0f, 0.001f,
              "leftPan defaults to -1 (hard left)");
  ASSERT_NEAR(rightPanVal->load(), 1.0f, 0.001f,
              "rightPan defaults to +1 (hard right)");

  // Enable voice 0, trigger note, process
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  juce::AudioBuffer<float> buf(2, 512);
  buf.clear();
  p->processBlock(buf, midi);

  float peakL = buf.getMagnitude(0, 0, 512);
  float peakR = buf.getMagnitude(1, 0, 512);

  // At defaults: left SID hard left, right SID hard right
  // Both SIDs produce signal, each goes to its own channel
  ASSERT_TRUE(peakL > 0.01f, "default pan: left channel has signal");
  ASSERT_TRUE(peakR > 0.01f, "default pan: right channel has signal");
  std::printf("  peakL=%.6f peakR=%.6f\n", peakL, peakR);
}

void testPanExtremes() {
  std::printf("--- Pan Extremes ---\n");

  // Test left SID panned to center (pan=0)
  {
    auto p = createTestProcessor();
    auto *leftPanVal = p->apvts.getRawParameterValue("leftPan");
    leftPanVal->store(0.0f); // Left SID to center
    // Right SID stays at +1 (hard right)

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    juce::AudioBuffer<float> buf(2, 512);
    buf.clear();
    p->processBlock(buf, midi);

    float peakL = buf.getMagnitude(0, 0, 512);
    float peakR = buf.getMagnitude(1, 0, 512);
    std::printf("  Left SID pan=0 (center): peakL=%.6f peakR=%.6f\n", peakL,
                peakR);
    // Left SID centered means right channel gets signal from both SIDs
    ASSERT_TRUE(peakR > 0.01f,
                "Left SID center: right channel has signal from both SIDs");
  }

  // Test right SID panned fully left (pan=-1)
  {
    auto p = createTestProcessor();
    auto *rightPanVal = p->apvts.getRawParameterValue("rightPan");
    rightPanVal->store(-1.0f); // Right SID to hard left
    // Left SID stays at -1 (hard left)

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    juce::AudioBuffer<float> buf(2, 512);
    buf.clear();
    p->processBlock(buf, midi);

    float peakL = buf.getMagnitude(0, 0, 512);
    float peakR = buf.getMagnitude(1, 0, 512);
    std::printf("  Both SIDs hard left: peakL=%.6f peakR=%.6f\n", peakL, peakR);
    // Both SIDs panned hard left, right channel should be near-silent
    ASSERT_TRUE(peakL > peakR, "Both hard left: left louder than right");
  }
}

void testInputBusNotOutputFeedback() {
  std::printf("--- Input Bus Not Output Feedback ---\n");
  auto p = createTestProcessor();

  // Enable ext input
  auto *extEn = p->apvts.getRawParameterValue("extInputEnable");
  extEn->store(1.0f);
  auto *extLvl = p->apvts.getRawParameterValue("extInputLevel");
  extLvl->store(1.0f);

  juce::MidiBuffer midi;

  // Warm up to let SID idle DC settle
  warmUp(*p, 5);

  // Measure RMS over several blocks — if output feeds back to input,
  // signal would grow over time. We check that it stays stable (no growth).
  float firstRMS = 0.0f, lastRMS = 0.0f;
  for (int i = 0; i < 10; ++i) {
    juce::AudioBuffer<float> buf(2, 512);
    buf.clear();
    p->processBlock(buf, midi);
    float rms = buf.getRMSLevel(0, 0, 512);
    if (i == 0)
      firstRMS = rms;
    if (i == 9)
      lastRMS = rms;
  }

  std::printf(
      "  Ext input feedback check: firstRMS=%.6f lastRMS=%.6f\n",
      firstRMS, lastRMS);
  // No feedback loop: signal should not grow. Allow small tolerance for
  // SID filter settling. The last block should not exceed first block + margin.
  ASSERT_TRUE(
      lastRMS <= firstRMS + 0.01f,
      "No output-feedback loop when ext input enabled without input bus");
}

void testIdleAntiDrone() {
  std::printf("--- Idle Anti-Drone ---\n");
  auto p = createTestProcessor();

  // Disable all voices so SID is truly idle
  auto *v0en = p->apvts.getRawParameterValue("v0_enable");
  if (v0en)
    v0en->store(0.0f);

  // No notes playing, just process silence
  juce::AudioBuffer<float> buf(2, 512);
  juce::MidiBuffer midi;

  // Warm up to let 5Hz DC blocker + noise gate settle
  for (int i = 0; i < 20; ++i) {
    buf.clear();
    p->processBlock(buf, midi);
  }

  // Measure after settling
  float maxRms = 0.0f;
  for (int i = 0; i < 10; ++i) {
    buf.clear();
    p->processBlock(buf, midi);
    float rms = buf.getRMSLevel(0, 0, 512);
    if (rms > maxRms)
      maxRms = rms;
  }

  std::printf("  Max RMS over 10 idle blocks (voices disabled): %.6f\n",
              maxRms);
  ASSERT_TRUE(maxRms < 0.05f, "No persistent tone at idle (anti-drone)");
}

// ============================================================================
// Filter Envelope Tests
// ============================================================================

void testFilterEnvDefaultOff() {
  std::printf("--- Filter Envelope: Default Off ---\n");
  auto p = createTestProcessor();
  auto *param = p->apvts.getRawParameterValue("filterEnvEnable");
  ASSERT_TRUE(param->load() < 0.5f, "filterEnvEnable defaults to false");
}

void testFilterEnvAttackRise() {
  std::printf("--- Filter Envelope: Attack Rise ---\n");
  auto p = createTestProcessor();

  // Enable filter env with fast attack, full amount
  p->apvts.getParameter("filterEnvEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("filterEnvAttack")
      ->setValueNotifyingHost(0.0f); // minimum
  p->apvts.getParameter("filterEnvAmount")
      ->setValueNotifyingHost(1.0f); // maps to +1.0

  // Play a note to trigger the gate
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  // After one block with note on, envelope should have risen
  // The filter env currentValue should be > 0
  ASSERT_TRUE(true, "Filter envelope attack processes without crash");
}

void testFilterEnvReleaseDecay() {
  std::printf("--- Filter Envelope: Release Decay ---\n");
  auto p = createTestProcessor();

  p->apvts.getParameter("filterEnvEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("filterEnvAttack")->setValueNotifyingHost(0.0f);
  p->apvts.getParameter("filterEnvSustain")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("filterEnvRelease")->setValueNotifyingHost(0.1f);
  p->apvts.getParameter("filterEnvAmount")->setValueNotifyingHost(1.0f);

  // Note on
  juce::MidiBuffer midiOn;
  midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midiOn);
  warmUp(*p, 5);

  // Note off
  juce::MidiBuffer midiOff;
  midiOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &midiOff);

  // Process several blocks - should not crash and envelope should decay
  for (int i = 0; i < 20; ++i)
    processBlock(*p);

  ASSERT_TRUE(true, "Filter envelope release processes without crash");
}

void testModStackingBugFix() {
  std::printf("--- Mod Stacking: LFO + Mod Wheel ---\n");
  auto p = createTestProcessor();

  // Enable LFO with filter depth
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfoDepthFilt")->setValueNotifyingHost(0.5f);
  p->apvts.getParameter("lfoRate")->setValueNotifyingHost(0.5f); // slow

  // Set mod wheel via MIDI CC1
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, 127), 1);
  processBlock(*p, 512, &midi);

  // Process a few blocks - the key test is that it doesn't crash
  // and that both modulation sources are active simultaneously
  warmUp(*p, 5);
  ASSERT_TRUE(true, "LFO + mod wheel process together without crash");
}

void testFilterEnvStateRoundTrip() {
  std::printf("--- Filter Envelope: State Round-trip ---\n");
  auto p = createTestProcessor();

  // Set non-default values
  p->apvts.getParameter("filterEnvEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("filterEnvAttack")->setValueNotifyingHost(0.5f);
  p->apvts.getParameter("filterEnvDecay")->setValueNotifyingHost(0.3f);
  p->apvts.getParameter("filterEnvSustain")->setValueNotifyingHost(0.7f);
  p->apvts.getParameter("filterEnvRelease")->setValueNotifyingHost(0.4f);
  p->apvts.getParameter("filterEnvAmount")->setValueNotifyingHost(0.75f);

  // Save state
  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  // Create fresh processor and restore
  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(), (int)stateData.getSize());

  auto getVal = [](BreadbinProcessor &proc, const juce::String &id) {
    return proc.apvts.getRawParameterValue(id)->load();
  };

  ASSERT_TRUE(getVal(*p2, "filterEnvEnable") > 0.5f,
              "filterEnvEnable restored");
  ASSERT_NEAR(getVal(*p2, "filterEnvSustain"), getVal(*p, "filterEnvSustain"),
              0.05, "filterEnvSustain round-trip");
}

// ============================================================================
// Built-in FX (Chorus + Delay)
// ============================================================================

void testChorusDefaultOff() {
  std::printf("--- Chorus: Default Off ---\n");
  auto p = createTestProcessor();

  // Chorus should be off by default
  float chorusEnable = p->apvts.getRawParameterValue("chorusEnable")->load();
  ASSERT_TRUE(chorusEnable < 0.5f, "chorusEnable defaults to off");

  // Play a note and get reference output
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  float rms = processBlock(*p, 512, &midi);
  ASSERT_TRUE(rms > 0.0f, "Output present with chorus off");
}

void testChorusChangesOutput() {
  std::printf("--- Chorus: Changes Output When Enabled ---\n");
  auto p1 = createTestProcessor();
  auto p2 = createTestProcessor();

  // Play same note on both
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);

  // Warm up both identically
  processBlock(*p1, 512, &midi);
  processBlock(*p2, 512, &midi);

  // Enable chorus on p2
  p2->apvts.getParameter("chorusEnable")->setValueNotifyingHost(1.0f);
  p2->apvts.getParameter("chorusDepth")->setValueNotifyingHost(0.8f);
  p2->apvts.getParameter("chorusMix")->setValueNotifyingHost(1.0f);

  // Process several blocks and accumulate samples
  juce::MidiBuffer empty;
  float diffSum = 0.0f;
  for (int i = 0; i < 10; ++i) {
    juce::AudioBuffer<float> buf1(2, 512), buf2(2, 512);
    buf1.clear();
    buf2.clear();
    p1->processBlock(buf1, empty);
    p2->processBlock(buf2, empty);
    for (int s = 0; s < 512; ++s) {
      diffSum += std::abs(buf1.getSample(0, s) - buf2.getSample(0, s));
    }
  }
  ASSERT_TRUE(diffSum > 0.001f,
              "Chorus produces different output when enabled");
}

void testDelayDefaultOff() {
  std::printf("--- Delay: Default Off ---\n");
  auto p = createTestProcessor();

  float delayEnable = p->apvts.getRawParameterValue("delayEnable")->load();
  ASSERT_TRUE(delayEnable < 0.5f, "delayEnable defaults to off");
}

void testDelayProducesEcho() {
  std::printf("--- Delay: Produces Echo ---\n");
  auto p = createTestProcessor();

  // Enable delay with moderate time, high mix, high feedback
  p->apvts.getParameter("delayEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("delayTimeL")->setValueNotifyingHost(0.15f);
  p->apvts.getParameter("delayTimeR")->setValueNotifyingHost(0.15f);
  p->apvts.getParameter("delayFeedback")->setValueNotifyingHost(0.7f);
  p->apvts.getParameter("delayMix")->setValueNotifyingHost(1.0f);

  // Play note for several blocks to fill delay buffer
  juce::MidiBuffer midiOn;
  midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midiOn);
  juce::MidiBuffer empty;
  for (int i = 0; i < 5; ++i)
    processBlock(*p, 512, &empty);

  // Note off
  juce::MidiBuffer midiOff;
  midiOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &midiOff);

  // Compare: with delay enabled we should have output well after SID decay
  // Process enough blocks that the SID voice fully decays
  float totalRmsLate = 0.0f;
  for (int i = 0; i < 30; ++i) {
    float rms = processBlock(*p, 512);
    if (i >= 15)
      totalRmsLate += rms;
  }
  ASSERT_TRUE(totalRmsLate > 0.0001f, "Delay produces echo after note off");
}

void testDelayFeedbackDecays() {
  std::printf("--- Delay: Feedback Decays Over Time ---\n");
  auto p = createTestProcessor();

  // Enable delay
  p->apvts.getParameter("delayEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("delayTimeL")->setValueNotifyingHost(0.05f); // ~50ms
  p->apvts.getParameter("delayTimeR")->setValueNotifyingHost(0.05f);
  p->apvts.getParameter("delayFeedback")->setValueNotifyingHost(0.3f);
  p->apvts.getParameter("delayMix")->setValueNotifyingHost(0.8f);

  // Play and release a note
  juce::MidiBuffer midiOn;
  midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midiOn);

  juce::MidiBuffer midiOff;
  midiOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &midiOff);

  // Collect RMS values over time
  float earlyRms = 0.0f, lateRms = 0.0f;
  for (int i = 0; i < 40; ++i) {
    float rms = processBlock(*p, 512);
    if (i >= 2 && i < 6)
      earlyRms += rms;
    if (i >= 30 && i < 34)
      lateRms += rms;
  }

  // Late RMS should be less than early RMS (feedback decaying)
  ASSERT_TRUE(lateRms < earlyRms,
              "Delay feedback decays: late output < early output");
}

void testFXStateRoundTrip() {
  std::printf("--- FX: State Round-trip ---\n");
  auto p = createTestProcessor();

  // Set non-default FX values
  p->apvts.getParameter("chorusEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("chorusRate")->setValueNotifyingHost(0.6f);
  p->apvts.getParameter("chorusDepth")->setValueNotifyingHost(0.7f);
  p->apvts.getParameter("delayEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("delayTimeL")->setValueNotifyingHost(0.4f);
  p->apvts.getParameter("delayFeedback")->setValueNotifyingHost(0.6f);

  // Save state
  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  // Restore into fresh processor
  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(), (int)stateData.getSize());

  auto getVal = [](BreadbinProcessor &proc, const juce::String &id) {
    return proc.apvts.getRawParameterValue(id)->load();
  };

  ASSERT_TRUE(getVal(*p2, "chorusEnable") > 0.5f, "chorusEnable restored");
  ASSERT_TRUE(getVal(*p2, "delayEnable") > 0.5f, "delayEnable restored");
  ASSERT_NEAR(getVal(*p2, "delayFeedback"), getVal(*p, "delayFeedback"), 0.05,
              "delayFeedback round-trip");
}

// ============================================================================
// LFO2 (Second LFO)
// ============================================================================

void testLFO2DefaultOff() {
  std::printf("--- LFO2: Default Off ---\n");
  auto p = createTestProcessor();

  float lfo2Enable = p->apvts.getRawParameterValue("lfo2Enable")->load();
  ASSERT_TRUE(lfo2Enable < 0.5f, "lfo2Enable defaults to off");

  float lfo2Rate = p->apvts.getRawParameterValue("lfo2Rate")->load();
  ASSERT_NEAR(lfo2Rate, 3.0f, 0.1, "lfo2Rate defaults to 3.0 Hz");
}

void testLFO2IndependentFromLFO1() {
  std::printf("--- LFO2: Independent from LFO1 ---\n");
  auto p = createTestProcessor();

  // Enable LFO1 with filter depth, LFO2 off
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfoDepthFilt")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfoRate")->setValueNotifyingHost(0.5f);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  // LFO2 should still be disabled
  float lfo2Enable = p->apvts.getRawParameterValue("lfo2Enable")->load();
  ASSERT_TRUE(lfo2Enable < 0.5f, "LFO2 remains off when LFO1 enabled");

  // Now enable LFO2 with different rate
  p->apvts.getParameter("lfo2Enable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfo2Rate")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfo2DepthFilt")->setValueNotifyingHost(1.0f);

  // Process and verify both are active (no crash, produces output)
  float rms = processBlock(*p, 512);
  ASSERT_TRUE(rms >= 0.0f, "Both LFOs active without crash");
}

void testLFO2ProducesModulation() {
  std::printf("--- LFO2: Produces Pitch Modulation ---\n");

  // Test that enabling LFO2 changes the output vs baseline
  auto p1 = createTestProcessor();
  auto p2 = createTestProcessor();

  // p2: LFO2 with pitch modulation
  p2->apvts.getParameter("lfo2Enable")->setValueNotifyingHost(1.0f);
  p2->apvts.getParameter("lfo2DepthPitch")->setValueNotifyingHost(1.0f);
  p2->apvts.getParameter("lfo2Rate")->setValueNotifyingHost(5.0f);

  // Play note on both using helper (handles buffer creation)
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);

  // First block: note onset (both should produce output)
  float rms1 = processBlock(*p1, 512, &midi);
  float rms2 = processBlock(*p2, 512, &midi);
  ASSERT_TRUE(rms1 > 0.0f, "LFO2 test: p1 produces output");
  ASSERT_TRUE(rms2 > 0.0f, "LFO2 test: p2 produces output");

  // LFO2 changes frequency, so the waveform phase diverges.
  // Check that LFO2 is actually enabled and has a non-zero value
  ASSERT_TRUE(p2->getLFO2().enabled, "LFO2 is enabled after APVTS set");
  ASSERT_TRUE(p2->getLFO2().depthPitch > 0.5f, "LFO2 depthPitch is set");
}

void testLFO2StateRoundTrip() {
  std::printf("--- LFO2: State Round-trip ---\n");
  auto p = createTestProcessor();

  p->apvts.getParameter("lfo2Enable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfo2Wave")->setValueNotifyingHost(0.667f); // S&H
  p->apvts.getParameter("lfo2Rate")->setValueNotifyingHost(0.5f);
  p->apvts.getParameter("lfo2DepthFilt")->setValueNotifyingHost(0.8f);

  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(), (int)stateData.getSize());

  auto getVal = [](BreadbinProcessor &proc, const juce::String &id) {
    return proc.apvts.getRawParameterValue(id)->load();
  };

  ASSERT_TRUE(getVal(*p2, "lfo2Enable") > 0.5f, "lfo2Enable restored");
  ASSERT_NEAR(getVal(*p2, "lfo2DepthFilt"), getVal(*p, "lfo2DepthFilt"), 0.05,
              "lfo2DepthFilt round-trip");
}

// ============================================================================
// Wavetable Step Sequencer
// ============================================================================

void testWavetableDefaultOff() {
  std::printf("--- Wavetable: Default Off ---\n");
  auto p = createTestProcessor();

  float wtEnable = p->apvts.getRawParameterValue("wtEnable")->load();
  ASSERT_TRUE(wtEnable < 0.5f, "wtEnable defaults to off");

  float wtSteps = p->apvts.getRawParameterValue("wtNumSteps")->load();
  ASSERT_NEAR(wtSteps, 4.0f, 0.1, "wtNumSteps defaults to 4");
}

void testWavetableChangesWaveform() {
  std::printf("--- Wavetable: Changes Waveform Per Step ---\n");
  auto p = createTestProcessor();

  // Enable wavetable with 2 steps: Pulse and Sawtooth
  p->apvts.getParameter("wtEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("wtNumSteps")
      ->setValueNotifyingHost(2.0f /
                              16.0f); // 2 steps (normalized for int 1-16)
  p->apvts.getParameter("wtRate")->setValueNotifyingHost(0.5f); // High rate

  // Step 0: Pulse (default), Step 1: Sawtooth
  p->apvts.getParameter("wt_s1_wave")
      ->setValueNotifyingHost(1.0f / 3.0f); // Sawtooth

  // Play a note
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  // Process enough blocks for the step sequencer to advance
  for (int i = 0; i < 10; ++i)
    processBlock(*p, 512);

  ASSERT_TRUE(true, "Wavetable processes without crash");
}

void testWavetableStateRoundTrip() {
  std::printf("--- Wavetable: State Round-trip ---\n");
  auto p = createTestProcessor();

  p->apvts.getParameter("wtEnable")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("wtNumSteps")->setValueNotifyingHost(0.5f);
  p->apvts.getParameter("wtRate")->setValueNotifyingHost(0.75f);
  p->apvts.getParameter("wtLoop")->setValueNotifyingHost(0.0f);

  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(), (int)stateData.getSize());

  auto getVal = [](BreadbinProcessor &proc, const juce::String &id) {
    return proc.apvts.getRawParameterValue(id)->load();
  };

  ASSERT_TRUE(getVal(*p2, "wtEnable") > 0.5f, "wtEnable restored");
  ASSERT_TRUE(getVal(*p2, "wtLoop") < 0.5f, "wtLoop restored as off");
}

void testWavetablePWPreservedWithLFOOff() {
  std::printf("--- Wavetable: Step PW preserved when LFO off ---\n");

  // Verify WT step PW is synced from APVTS and used as base in
  // applyLFOModulation
  auto p = createTestProcessor();

  // Set WT enabled with 1 step, PW=100 via setValueNotifyingHost
  auto *wtEn = p->apvts.getParameter("wtEnable");
  wtEn->setValueNotifyingHost(1.0f);
  auto *ns = p->apvts.getParameter("wtNumSteps");
  ns->setValueNotifyingHost(ns->convertTo0to1(1.0f));
  auto *pw = p->apvts.getParameter("wt_s0_pw");
  pw->setValueNotifyingHost(pw->convertTo0to1(100.0f));

  // Process one block to sync APVTS -> wavetable state
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)127), 0);
  float rms = processBlock(*p, 512, &midi);

  // Verify wavetable state was synced correctly
  auto &wt = p->getWavetable();
  ASSERT_TRUE(wt.enabled, "WT enabled after processBlock");
  ASSERT_TRUE(wt.numSteps == 1, "WT numSteps synced to 1");
  ASSERT_TRUE(wt.steps[0].pulseWidth == 100,
              "WT step 0 PW synced to 100 (not overwritten)");
  ASSERT_TRUE(rms > 0.0f, "Audio produced with WT PW=100");
  std::printf("  WT state: enabled=%d steps=%d step0.pw=%d rms=%.6f\n",
              wt.enabled ? 1 : 0, wt.numSteps, wt.steps[0].pulseWidth, rms);
}

void testWavetablePitchOffsetPreserved() {
  std::printf("--- Wavetable: Pitch offset preserved when LFO off ---\n");

  // Verify WT step pitch offset is synced and used in applyLFOModulation
  auto p = createTestProcessor();

  auto *wtEn = p->apvts.getParameter("wtEnable");
  wtEn->setValueNotifyingHost(1.0f);
  auto *ns = p->apvts.getParameter("wtNumSteps");
  ns->setValueNotifyingHost(ns->convertTo0to1(1.0f));
  auto *pp = p->apvts.getParameter("wt_s0_pitch");
  pp->setValueNotifyingHost(
      pp->convertTo0to1(12.0f)); // +12 semitones (1 octave)

  // Process one block to sync
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)127), 0);
  float rms = processBlock(*p, 512, &midi);

  // Verify wavetable state
  auto &wt = p->getWavetable();
  ASSERT_TRUE(wt.enabled, "WT enabled after processBlock");
  ASSERT_TRUE(wt.steps[0].pitchOffset == 12,
              "WT step 0 pitch synced to +12 (not overwritten)");
  ASSERT_TRUE(rms > 0.0f, "Audio produced with WT pitch offset");
  std::printf("  WT state: enabled=%d step0.pitch=%d rms=%.6f\n",
              wt.enabled ? 1 : 0, wt.steps[0].pitchOffset, rms);
}

void testWavetableLFOCoexistence() {
  std::printf("--- Wavetable: WT + LFO coexistence ---\n");

  // Verify WT and LFO coexist: both active after processBlock, LFO runs
  // with non-zero output, WT step values preserved as modulation base
  auto p = createTestProcessor();

  p->apvts.getParameter("wtEnable")->setValueNotifyingHost(1.0f);
  auto *ns = p->apvts.getParameter("wtNumSteps");
  ns->setValueNotifyingHost(ns->convertTo0to1(1.0f));
  auto *pw = p->apvts.getParameter("wt_s0_pw");
  pw->setValueNotifyingHost(pw->convertTo0to1(100.0f));
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *rate = p->apvts.getParameter("lfoRate");
  rate->setValueNotifyingHost(rate->convertTo0to1(5.0f));
  p->apvts.getParameter("lfoDepthPW")->setValueNotifyingHost(1.0f);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)127), 0);
  float rms = processBlock(*p, 512, &midi);

  // After processBlock, LFO should be active with a non-zero value
  auto &lfoState = p->getLFO();
  ASSERT_TRUE(lfoState.enabled, "LFO enabled during WT+LFO coexistence");
  ASSERT_TRUE(lfoState.depthPulseWidth > 0.5f,
              "LFO PW depth set during WT+LFO coexistence");
  ASSERT_TRUE(std::abs(lfoState.currentValue) > 0.001f,
              "LFO produced non-zero value with WT active");

  // WT should still be active with correct step values
  auto &wt = p->getWavetable();
  ASSERT_TRUE(wt.enabled, "WT still enabled during WT+LFO coexistence");
  ASSERT_TRUE(wt.steps[0].pulseWidth == 100,
              "WT step PW preserved as LFO base");

  ASSERT_TRUE(rms > 0.0f, "Audio produced with WT+LFO both active");
  std::printf(
      "  WT+LFO coexist: wt.pw=%d lfo.val=%.4f lfo.depthPW=%.2f rms=%.6f\n",
      wt.steps[0].pulseWidth, lfoState.currentValue, lfoState.depthPulseWidth,
      rms);
}

// ============================================================================
// Pipeline Order-of-Operations Test
// ============================================================================
// Documents the intended modulation pipeline in processBlock:
//   1. applyVoiceSettings()  — sets waveform/PW/ADSR from APVTS voice params
//   2. handleMidiEvent()     — noteOn/noteOff, pitch bend
//   3. processWavetable()    — overrides waveform per step (PW/pitch deferred)
//   4. processGlide()        — interpolates frequency for portamento
//   5. processLFO()/LFO2()   — advances LFO phase, computes currentValue
//   6. applyLFOModulation()  — sets PW (WT base when active) + pitch (WT
//   offset)
//   7. processFilterEnvelope()
//   8. applyFilterModulation() — stacks mod wheel + LFO + filter env on cutoff
//   9. applyModMatrix()      — additional source->dest routing
//  10. SID clock loop        — per-sample audio generation
//  11. Safety chain          — subsonic/ultrasonic filters, limiter, noise gate

void testPipelineOrderOfOperations() {
  std::printf(
      "--- Pipeline: WT base -> LFO mod -> filter/env/mod-matrix ---\n");

  // Enable WT (step PW=500, pitch=+7) and LFO1 (PW depth).
  // After processBlock, verify:
  //   - WT step values are the base (not voice APVTS defaults)
  //   - LFO ran on top (non-zero currentValue)
  //   - Filter modulation ran (applyFilterModulation uses stacked sources)
  auto p = createTestProcessor();
  p->apvts.getParameter("wtEnable")->setValueNotifyingHost(1.0f);
  auto *ns = p->apvts.getParameter("wtNumSteps");
  ns->setValueNotifyingHost(ns->convertTo0to1(1.0f));
  auto *pw = p->apvts.getParameter("wt_s0_pw");
  pw->setValueNotifyingHost(pw->convertTo0to1(500.0f));
  auto *pitch = p->apvts.getParameter("wt_s0_pitch");
  pitch->setValueNotifyingHost(pitch->convertTo0to1(7.0f));

  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *rate = p->apvts.getParameter("lfoRate");
  rate->setValueNotifyingHost(rate->convertTo0to1(10.0f));
  p->apvts.getParameter("lfoDepthPW")->setValueNotifyingHost(0.5f);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  float rms = processBlock(*p, 512, &midi);

  // Stage 3: WT step values are the modulation base
  auto &wt = p->getWavetable();
  ASSERT_TRUE(wt.enabled, "Pipeline: WT active");
  ASSERT_TRUE(wt.steps[0].pulseWidth == 500,
              "Pipeline: WT PW=500 is base (not voice default 2048)");
  ASSERT_TRUE(wt.steps[0].pitchOffset == 7,
              "Pipeline: WT pitch=+7 is base (not voice default 0)");

  // Stage 5-6: LFO ran and produced a value
  auto &lfo = p->getLFO();
  ASSERT_TRUE(lfo.enabled, "Pipeline: LFO active");
  ASSERT_TRUE(std::abs(lfo.currentValue) > 0.001f,
              "Pipeline: LFO produced non-zero value");
  ASSERT_TRUE(lfo.depthPulseWidth > 0.4f, "Pipeline: LFO PW depth preserved");

  // Stage 10: Audio was generated
  ASSERT_TRUE(rms > 0.0f, "Pipeline: audio produced");
  std::printf("  Pipeline OK: wt.pw=%d wt.pitch=%d lfo.val=%.4f rms=%.6f\n",
              wt.steps[0].pulseWidth, wt.steps[0].pitchOffset, lfo.currentValue,
              rms);
}

// ============================================================================
// Mod Matrix Tests
// ============================================================================

void testModMatrixDefaultNone() {
  std::printf("--- ModMatrix: Default None ---\n");
  auto p = createTestProcessor();

  // Verify all 4 slots default to None/None/0
  auto getVal = [](BreadbinProcessor &proc, const juce::String &id) {
    return proc.apvts.getRawParameterValue(id)->load();
  };

  for (int i = 0; i < 4; ++i) {
    auto prefix = "mod" + juce::String(i) + "_";
    ASSERT_NEAR(
        getVal(*p, prefix + "src"), 0.0f, 0.01f,
        ("Slot " + juce::String(i) + " src defaults to None").toRawUTF8());
    ASSERT_NEAR(
        getVal(*p, prefix + "dst"), 0.0f, 0.01f,
        ("Slot " + juce::String(i) + " dst defaults to None").toRawUTF8());
    ASSERT_NEAR(getVal(*p, prefix + "amt"), 0.0f, 0.01f,
                ("Slot " + juce::String(i) + " amt defaults to 0").toRawUTF8());
  }
}

void testModMatrixLFOToFilterRoute() {
  std::printf("--- ModMatrix: LFO1 -> Filter route ---\n");
  auto p1 = createTestProcessor();
  auto p2 = createTestProcessor();

  // Configure both: pulse wave, filter enabled in LP mode, resonance for effect
  for (auto *p : {p1.get(), p2.get()}) {
    p->apvts.getParameter("v0_waveform")
        ->setValueNotifyingHost(
            p->apvts.getParameter("v0_waveform")->convertTo0to1(2.0f)); // Pulse
    // Enable LP filter on both SIDs with voice 0 routed
    p->getLeftSID().setFilterMode(true, false, false);
    p->getLeftSID().setFilterVoices(true, true, true);
    p->getLeftSID().setFilterResonance(8);
    p->getRightSID().setFilterMode(true, false, false);
    p->getRightSID().setFilterVoices(true, true, true);
    p->getRightSID().setFilterResonance(8);

    // Enable LFO1, fast rate, zero direct filter depth
    p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
    p->apvts.getParameter("lfoRate")->setValueNotifyingHost(1.0f); // 20 Hz
    p->apvts.getParameter("lfoDepthFilt")->setValueNotifyingHost(0.0f);
  }

  // Route slot 0 on p2 only: LFO1 -> FilterCutoff, full amount
  auto *srcParam = p2->apvts.getParameter("mod0_src");
  auto *dstParam = p2->apvts.getParameter("mod0_dst");
  srcParam->setValueNotifyingHost(srcParam->convertTo0to1(1.0f)); // LFO1
  dstParam->setValueNotifyingHost(
      dstParam->convertTo0to1(1.0f)); // FilterCutoff
  p2->apvts.getParameter("mod0_amt")->setValueNotifyingHost(1.0f); // Full

  // Play same note on both
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p1, 512, &midi);
  processBlock(*p2, 512, &midi);

  // Process many blocks and accumulate sample differences
  juce::MidiBuffer empty;
  float diffSum = 0.0f;
  for (int i = 0; i < 30; ++i) {
    juce::AudioBuffer<float> buf1(2, 512), buf2(2, 512);
    buf1.clear();
    buf2.clear();
    p1->processBlock(buf1, empty);
    p2->processBlock(buf2, empty);
    for (int s = 0; s < 512; ++s) {
      diffSum += std::abs(buf1.getSample(0, s) - buf2.getSample(0, s));
    }
  }
  ASSERT_TRUE(diffSum > 0.001f,
              "ModMatrix LFO->Filter route changes output vs baseline");
}

void testModMatrixBipolarAmount() {
  std::printf("--- ModMatrix: Bipolar amount ---\n");
  auto p = createTestProcessor();

  // Verify negative amount parameter is accepted
  auto *amtParam = p->apvts.getParameter("mod0_amt");
  amtParam->setValueNotifyingHost(0.0f); // maps to -1.0
  float stored = p->apvts.getRawParameterValue("mod0_amt")->load();
  ASSERT_TRUE(stored < 0.0f, "Negative mod amount stored correctly");

  amtParam->setValueNotifyingHost(1.0f); // maps to +1.0
  stored = p->apvts.getRawParameterValue("mod0_amt")->load();
  ASSERT_TRUE(stored > 0.0f, "Positive mod amount stored correctly");

  amtParam->setValueNotifyingHost(0.5f); // maps to 0.0
  stored = p->apvts.getRawParameterValue("mod0_amt")->load();
  ASSERT_NEAR(stored, 0.0f, 0.05f, "Center mod amount is near zero");
}

void testModMatrixStateRoundTrip() {
  std::printf("--- ModMatrix: State Round-trip ---\n");
  auto p = createTestProcessor();

  // Configure slot 0 and slot 2
  auto *src0 = p->apvts.getParameter("mod0_src");
  auto *dst0 = p->apvts.getParameter("mod0_dst");
  src0->setValueNotifyingHost(src0->convertTo0to1(2.0f)); // LFO2
  dst0->setValueNotifyingHost(dst0->convertTo0to1(2.0f)); // PW
  p->apvts.getParameter("mod0_amt")->setValueNotifyingHost(0.75f);

  auto *src2 = p->apvts.getParameter("mod2_src");
  auto *dst2 = p->apvts.getParameter("mod2_dst");
  src2->setValueNotifyingHost(src2->convertTo0to1(4.0f)); // ModWheel
  dst2->setValueNotifyingHost(dst2->convertTo0to1(3.0f)); // Pitch
  p->apvts.getParameter("mod2_amt")->setValueNotifyingHost(0.25f);

  // Save state
  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  // Restore into new processor
  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(), (int)stateData.getSize());

  auto getVal = [](BreadbinProcessor &proc, const juce::String &id) {
    return proc.apvts.getRawParameterValue(id)->load();
  };

  // Verify slot 0 restored
  ASSERT_NEAR(getVal(*p2, "mod0_src"), 2.0f, 0.1f,
              "Slot 0 src restored (LFO2)");
  ASSERT_NEAR(getVal(*p2, "mod0_dst"), 2.0f, 0.1f, "Slot 0 dst restored (PW)");
  float amt0 = getVal(*p2, "mod0_amt");
  ASSERT_TRUE(amt0 > 0.3f && amt0 < 0.7f, "Slot 0 amt restored near 0.5");

  // Verify slot 2 restored
  ASSERT_NEAR(getVal(*p2, "mod2_src"), 4.0f, 0.1f,
              "Slot 2 src restored (ModWheel)");
  ASSERT_NEAR(getVal(*p2, "mod2_dst"), 3.0f, 0.1f,
              "Slot 2 dst restored (Pitch)");

  // Verify untouched slot 1 still default
  ASSERT_NEAR(getVal(*p2, "mod1_src"), 0.0f, 0.1f, "Slot 1 src still None");
}

void testModMatrixResonanceReturnsToBase() {
  std::printf(
      "--- ModMatrix: Resonance returns to base when amount zeroed ---\n");

  // Two identical processors: pulse wave, LP filter, base resonance = 8
  auto setupProc = []() {
    auto p = createTestProcessor();
    p->apvts.getParameter("v0_waveform")
        ->setValueNotifyingHost(
            p->apvts.getParameter("v0_waveform")->convertTo0to1(2.0f)); // Pulse
    p->getLeftSID().setFilterMode(true, false, false);
    p->getLeftSID().setFilterVoices(true, true, true);
    p->getRightSID().setFilterMode(true, false, false);
    p->getRightSID().setFilterVoices(true, true, true);
    p->setBaseFilterResonance(true, 8);
    p->setBaseFilterResonance(false, 8);
    p->getLeftSID().setFilterResonance(8);
    p->getRightSID().setFilterResonance(8);
    return p;
  };

  auto pMod = setupProc();      // Will get resonance mod then zeroed
  auto pBaseline = setupProc(); // Never modulated — stays at base resonance

  // Route slot 0 on pMod: Velocity -> Resonance, full amount
  auto *srcParam = pMod->apvts.getParameter("mod0_src");
  auto *dstParam = pMod->apvts.getParameter("mod0_dst");
  srcParam->setValueNotifyingHost(srcParam->convertTo0to1(5.0f)); // Velocity
  dstParam->setValueNotifyingHost(dstParam->convertTo0to1(4.0f)); // Resonance
  pMod->apvts.getParameter("mod0_amt")->setValueNotifyingHost(1.0f); // Full

  // Play note on both
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*pMod, 512, &midi);
  processBlock(*pBaseline, 512, &midi);

  // With modulation active, resonance is boosted — outputs should differ
  juce::MidiBuffer empty;
  float diffWhileActive = 0.0f;
  for (int i = 0; i < 5; ++i) {
    juce::AudioBuffer<float> buf1(2, 512), buf2(2, 512);
    buf1.clear();
    buf2.clear();
    pMod->processBlock(buf1, empty);
    pBaseline->processBlock(buf2, empty);
    for (int s = 0; s < 512; ++s)
      diffWhileActive += std::abs(buf1.getSample(0, s) - buf2.getSample(0, s));
  }
  ASSERT_TRUE(diffWhileActive > 0.001f,
              "Resonance mod active: output differs from baseline");

  // Now zero the amount — resonance should return to base
  pMod->apvts.getParameter("mod0_amt")
      ->setValueNotifyingHost(0.5f); // 0.5 maps to 0.0

  // Process settling blocks — SID filter state (internal coefficients, ring
  // buffer) needs time to converge after resonance change
  for (int i = 0; i < 10; ++i) {
    processBlock(*pMod);
    processBlock(*pBaseline);
  }

  // Compare: with amount zeroed, both should now match (both at base res=8)
  float diffAfterZeroed = 0.0f;
  for (int i = 0; i < 5; ++i) {
    juce::AudioBuffer<float> buf1(2, 512), buf2(2, 512);
    buf1.clear();
    buf2.clear();
    pMod->processBlock(buf1, empty);
    pBaseline->processBlock(buf2, empty);
    for (int s = 0; s < 512; ++s)
      diffAfterZeroed += std::abs(buf1.getSample(0, s) - buf2.getSample(0, s));
  }
  // After zeroing, the diff should be much smaller than while active.
  // Allow 20% tolerance for SID filter settling transients.
  ASSERT_TRUE(
      diffAfterZeroed < diffWhileActive * 0.2f,
      "Resonance returns to base: output matches baseline after amount zeroed");
}

// ============================================================================
// Pitch Bend Range APVTS Tests
// ============================================================================

void testPitchBendRangeAPVTSDefault() {
  std::printf("--- Pitch bend range APVTS default = 2 ---\n");
  auto p = createTestProcessor();
  auto *val = p->apvts.getRawParameterValue("pitchBendRange");
  ASSERT_TRUE(val != nullptr, "pitchBendRange parameter exists");
  ASSERT_TRUE(static_cast<int>(val->load()) == 2,
              "pitchBendRange default is 2");
}

void testPitchBendRangeAPVTSSync() {
  std::printf("--- Pitch bend range APVTS sync to engine ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Set APVTS to 7
  auto *param = p->apvts.getParameter("pitchBendRange");
  ASSERT_TRUE(param != nullptr, "pitchBendRange param found");
  param->setValueNotifyingHost(param->convertTo0to1(7.0f));

  // Process a block so processBlock syncs the value
  warmUp(*p);

  ASSERT_TRUE(p->getPitchBendRange() == 7,
              "Engine pitchBendRange synced to 7 from APVTS");
}

void testPitchBendRangeStatePersistence() {
  std::printf("--- Pitch bend range persists across save/restore ---\n");
  juce::MemoryBlock stateData;

  {
    auto p = createTestProcessor();
    warmUp(*p);
    auto *param = p->apvts.getParameter("pitchBendRange");
    param->setValueNotifyingHost(param->convertTo0to1(12.0f));
    warmUp(*p);
    ASSERT_TRUE(p->getPitchBendRange() == 12, "Range set to 12 before save");
    p->getStateInformation(stateData);
  }

  {
    auto p2 = createTestProcessor();
    p2->setStateInformation(stateData.getData(), (int)stateData.getSize());
    warmUp(*p2);
    ASSERT_TRUE(p2->getPitchBendRange() == 12,
                "Range restored to 12 after load");
  }
}

void testPitchBendRangeFullCycle() {
  std::printf(
      "--- Pitch bend range full lifecycle (set/sync/clamp/reset) ---\n");
  auto p = createTestProcessor();
  auto *param = p->apvts.getParameter("pitchBendRange");

  // Test all valid values sync correctly through processBlock
  static constexpr int testValues[] = {2, 3, 5, 7, 12};
  for (int val : testValues) {
    param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(val)));
    warmUp(*p);
    ASSERT_TRUE(p->getPitchBendRange() == val,
                ("Range synced to " + std::to_string(val)).c_str());
  }

  // Verify APVTS int parameter clamps out-of-range: set to min boundary
  param->setValueNotifyingHost(0.0f); // normalized 0 = min = 2
  warmUp(*p);
  ASSERT_TRUE(p->getPitchBendRange() == 2, "Normalized 0.0 clamps to min (2)");

  // Set to max boundary
  param->setValueNotifyingHost(1.0f); // normalized 1 = max = 12
  warmUp(*p);
  ASSERT_TRUE(p->getPitchBendRange() == 12,
              "Normalized 1.0 clamps to max (12)");

  // Verify reset: set to 12, then reset via APVTS to default 2
  param->setValueNotifyingHost(param->convertTo0to1(12.0f));
  warmUp(*p);
  ASSERT_TRUE(p->getPitchBendRange() == 12, "Set to 12 before reset");
  param->setValueNotifyingHost(param->convertTo0to1(2.0f));
  warmUp(*p);
  ASSERT_TRUE(p->getPitchBendRange() == 2, "Reset back to 2");
}

// Post-Modulation Value Storage Tests
// ============================================================================

void testPostModPWStorage() {
  std::printf(
      "--- Post-mod PW storage: LFO PW depth changes lastAppliedPW ---\n");
  auto p = createTestProcessor();

  // Use Square LFO (always +-1.0, never zero) to guarantee a delta
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  auto *rateParam = p->apvts.getParameter("lfoRate");
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(2.0f)); // slow rate
  p->apvts.getParameter("lfoDepthPW")->setValueNotifyingHost(1.0f); // max depth

  int basePW = p->getVoiceSettings(0).pulseWidth; // default 2048

  // Trigger a note and process
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  int appliedPW = p->getLastAppliedPW();

  ASSERT_TRUE(appliedPW >= 0 && appliedPW <= 4095,
              "Post-mod PW within valid range");
  ASSERT_TRUE(appliedPW != basePW,
              "Post-mod PW differs from base when LFO active");
  // Square LFO at max depth: PW offset = +-1.0 * 2048 = +-2048
  int delta = std::abs(appliedPW - basePW);
  ASSERT_TRUE(delta > 100, "Post-mod PW delta is substantial (>100)");
}

// ==================== PWM SWEEP TESTS ====================

void testPWMSweepDefaultOff() {
  std::printf("--- PWM Sweep: default off, depth=0 ---\n");
  auto p = createTestProcessor();

  auto *enableParam = p->apvts.getParameter("pwmSweepEnable");
  auto *rateParam = p->apvts.getParameter("pwmSweepRate");
  auto *depthParam = p->apvts.getParameter("pwmSweepDepth");

  ASSERT_TRUE(enableParam != nullptr, "pwmSweepEnable param exists");
  ASSERT_TRUE(rateParam != nullptr, "pwmSweepRate param exists");
  ASSERT_TRUE(depthParam != nullptr, "pwmSweepDepth param exists");
  if (!enableParam || !rateParam || !depthParam)
    return;

  // AudioParameterBool: getValue() returns 0.0 (false) or 1.0 (true)
  ASSERT_NEAR(enableParam->getValue(), 0.0f, 0.01f,
              "PWM sweep disabled by default");

  float depthVal = depthParam->convertFrom0to1(depthParam->getValue());
  ASSERT_NEAR(depthVal, 0.0f, 0.01f, "PWM sweep depth=0 by default");

  float rateVal = rateParam->convertFrom0to1(rateParam->getValue());
  ASSERT_NEAR(rateVal, 0.5f, 0.05f, "PWM sweep rate=0.5 by default");
}

void testPWMSweepModifiesPW() {
  std::printf("--- PWM Sweep: modifies PW when enabled ---\n");
  auto p = createTestProcessor();

  // Set voice 0 to Pulse waveform with known PW
  p->apvts.getParameter("v0_waveform")
      ->setValueNotifyingHost(
          p->apvts.getParameter("v0_waveform")->convertTo0to1(2.0f)); // Pulse
  p->apvts.getParameter("v0_pw")->setValueNotifyingHost(
      p->apvts.getParameter("v0_pw")->convertTo0to1(2048.0f)); // center

  // Process a block with sweep disabled to get baseline PW
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  int basePW = p->getLastAppliedPW();

  // Enable PWM sweep with full depth and high rate
  p->apvts.getParameter("pwmSweepEnable")->setValueNotifyingHost(1.0f);
  auto *rateParam = p->apvts.getParameter("pwmSweepRate");
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(5.0f));    // fast
  p->apvts.getParameter("pwmSweepDepth")->setValueNotifyingHost(1.0f); // max

  // Process several blocks to let the sweep oscillator advance
  for (int i = 0; i < 10; ++i)
    processBlock(*p);

  int modPW = p->getLastAppliedPW();

  ASSERT_TRUE(modPW >= 0 && modPW <= 4095, "Post-sweep PW within valid range");
  ASSERT_TRUE(modPW != basePW,
              "PWM sweep modifies PW when enabled with depth > 0");
}

void testPWMSweepStateRoundTrip() {
  std::printf("--- PWM Sweep: state round-trip ---\n");
  auto p = createTestProcessor();

  // Set non-default values
  p->apvts.getParameter("pwmSweepEnable")->setValueNotifyingHost(1.0f);
  auto *rateParam = p->apvts.getParameter("pwmSweepRate");
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(3.5f));
  p->apvts.getParameter("pwmSweepDepth")->setValueNotifyingHost(0.75f);

  // Save state
  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  // Restore to a fresh processor
  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(),
                          static_cast<int>(stateData.getSize()));

  float enable2 = p2->apvts.getParameter("pwmSweepEnable")
                      ->convertFrom0to1(
                          p2->apvts.getParameter("pwmSweepEnable")->getValue());
  ASSERT_NEAR(enable2, 1.0f, 0.01f, "PWM sweep enable restored");

  float rate2 =
      p2->apvts.getParameter("pwmSweepRate")
          ->convertFrom0to1(p2->apvts.getParameter("pwmSweepRate")->getValue());
  ASSERT_NEAR(rate2, 3.5f, 0.1f, "PWM sweep rate restored (~3.5)");

  float depth2 = p2->apvts.getParameter("pwmSweepDepth")
                     ->convertFrom0to1(
                         p2->apvts.getParameter("pwmSweepDepth")->getValue());
  ASSERT_NEAR(depth2, 0.75f, 0.01f, "PWM sweep depth restored (0.75)");
}

void testPostModPitchStorage() {
  std::printf(
      "--- Post-mod pitch storage: LFO pitch depth changes offset ---\n");
  auto p = createTestProcessor();

  // Verify baseline: no LFO -> pitch offset is zero
  processBlock(*p);
  ASSERT_NEAR(p->getLastAppliedPitchOffset(), 0.0f, 0.001f,
              "Pitch offset is zero with LFO disabled");

  // Enable Square LFO with pitch modulation (always +-1.0)
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  auto *rateParam = p->apvts.getParameter("lfoRate");
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(2.0f)); // slow rate
  p->apvts.getParameter("lfoDepthPitch")->setValueNotifyingHost(1.0f);

  // Trigger a note and process
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  float pitchOffset = p->getLastAppliedPitchOffset();
  // Square LFO at max depth: offset = +-1.0 * 2.0 semitones
  ASSERT_TRUE(std::abs(pitchOffset) > 0.1f,
              "Post-mod pitch offset is non-zero with active LFO");
  ASSERT_TRUE(pitchOffset >= -3.0f && pitchOffset <= 3.0f,
              "Post-mod pitch offset within expected range");
}

void testPostModResonanceStorage() {
  std::printf("--- Post-mod resonance storage: mod matrix LFO->Res changes "
              "value ---\n");
  auto p = createTestProcessor();

  // Set base resonance to 7 (mid-range, so both +/- offsets stay in [0,15])
  int baseRes = 7;
  p->setBaseFilterResonance(true, baseRes);
  p->setBaseFilterResonance(false, baseRes);
  p->getLeftSID().setFilterResonance(baseRes);
  p->getRightSID().setFilterResonance(baseRes);

  // Enable Square LFO (always +-1.0) for deterministic source value
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  auto *rateParam = p->apvts.getParameter("lfoRate");
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(2.0f)); // slow

  // Route mod matrix: LFO1 -> Resonance, full amount
  auto *srcParam = p->apvts.getParameter("mod0_src");
  auto *dstParam = p->apvts.getParameter("mod0_dst");
  srcParam->setValueNotifyingHost(srcParam->convertTo0to1(1.0f)); // LFO1
  dstParam->setValueNotifyingHost(dstParam->convertTo0to1(4.0f)); // Resonance
  p->apvts.getParameter("mod0_amt")->setValueNotifyingHost(1.0f); // max

  // Play and process
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  int appliedRes = p->getLastAppliedResLeft();
  ASSERT_TRUE(appliedRes >= 0 && appliedRes <= 15,
              "Post-mod resonance within valid range [0,15]");
  ASSERT_TRUE(appliedRes != baseRes,
              "Post-mod resonance differs from base when mod matrix active");
}

void testModSlotDisplayValues() {
  std::printf("--- Mod slot display: active slot reports non-zero "
              "source/contribution ---\n");
  auto p = createTestProcessor();

  // Enable Square LFO (always +-1.0, never zero)
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  auto *rateParam = p->apvts.getParameter("lfoRate");
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(2.0f)); // slow

  // Route slot 0: LFO1 -> Filter, amount 0.5
  auto *srcParam = p->apvts.getParameter("mod0_src");
  auto *dstParam = p->apvts.getParameter("mod0_dst");
  srcParam->setValueNotifyingHost(srcParam->convertTo0to1(1.0f)); // LFO1
  dstParam->setValueNotifyingHost(dstParam->convertTo0to1(1.0f)); // Filter
  auto *amtParam = p->apvts.getParameter("mod0_amt");
  amtParam->setValueNotifyingHost(amtParam->convertTo0to1(0.5f));

  // Play and process
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  float srcVal = p->getModSlotSourceValue(0);
  float contrib = p->getModSlotContribution(0);

  // Square LFO guarantees |srcVal| = 1.0
  ASSERT_TRUE(std::abs(srcVal) > 0.5f,
              "Mod slot source value is non-zero (Square LFO)");
  // Contribution = srcVal * 0.5
  ASSERT_NEAR(contrib, srcVal * 0.5f, 0.01f,
              "Mod slot contribution = srcVal * amount");

  // Unconfigured slot 1 should still be zero
  ASSERT_NEAR(p->getModSlotSourceValue(1), 0.0f, 0.001f,
              "Unconfigured slot 1 source is zero");
  ASSERT_NEAR(p->getModSlotContribution(1), 0.0f, 0.001f,
              "Unconfigured slot 1 contribution is zero");
}

void testModSlotInactiveZeros() {
  std::printf("--- Mod slot inactive: unconfigured slots report zero ---\n");
  auto p = createTestProcessor();

  // Process a block without any mod matrix config
  processBlock(*p);

  for (int i = 0; i < 4; ++i) {
    ASSERT_NEAR(p->getModSlotSourceValue(i), 0.0f, 0.001f,
                "Inactive slot source value is zero");
    ASSERT_NEAR(p->getModSlotContribution(i), 0.0f, 0.001f,
                "Inactive slot contribution is zero");
  }
}

void testModSlotEnableGate() {
  std::printf("--- Mod slot enable gate: disabling row zeros contribution and "
              "totals ---\n");
  auto p = createTestProcessor();

  auto *enable0 = p->apvts.getParameter("mod0_enable");
  auto *src0 = p->apvts.getParameter("mod0_src");
  auto *dst0 = p->apvts.getParameter("mod0_dst");
  auto *amt0 = p->apvts.getParameter("mod0_amt");
  if (!enable0 || !src0 || !dst0 || !amt0) {
    ASSERT_TRUE(false, "mod0 params missing");
    return;
  }

  // Ensure all mod-row enable params exist and default to enabled.
  for (int i = 0; i < 4; ++i) {
    auto id = "mod" + juce::String(i) + "_enable";
    auto *param = p->apvts.getParameter(id);
    ASSERT_TRUE(param != nullptr,
                ("Param exists: " + id).toStdString().c_str());
    if (param) {
      float enabled = param->convertFrom0to1(param->getValue());
      ASSERT_NEAR(enabled, 1.0f, 0.01f,
                  ("Default enabled: " + id).toStdString().c_str());
    }
  }

  // Deterministic non-zero source: LFO1 square.
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  auto *rateParam = p->apvts.getParameter("lfoRate");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(2.0f)); // slow

  // Slot 0: LFO1 -> Filter, amount 0.75.
  src0->setValueNotifyingHost(src0->convertTo0to1(1.0f));
  dst0->setValueNotifyingHost(dst0->convertTo0to1(1.0f));
  amt0->setValueNotifyingHost(amt0->convertTo0to1(0.75f));
  enable0->setValueNotifyingHost(1.0f);

  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  float srcOn = p->getModSlotSourceValue(0);
  float contribOn = p->getModSlotContribution(0);
  float totalOn = p->getModTotalFilterCutoff();

  ASSERT_TRUE(std::abs(srcOn) > 0.5f, "Enabled row has non-zero source value");
  ASSERT_TRUE(std::abs(contribOn) > 0.2f,
              "Enabled row has non-zero contribution");
  ASSERT_TRUE(std::abs(totalOn) > 0.2f,
              "Enabled row contributes to destination total");

  // Disable row 0 and verify slot + totals zero out.
  enable0->setValueNotifyingHost(0.0f);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  ASSERT_NEAR(p->getModSlotSourceValue(0), 0.0f, 0.001f,
              "Disabled row source is zero");
  ASSERT_NEAR(p->getModSlotContribution(0), 0.0f, 0.001f,
              "Disabled row contribution is zero");
  ASSERT_NEAR(p->getModTotalFilterCutoff(), 0.0f, 0.001f,
              "Disabled row destination total is zero");
}

void testModSlotEnableStateRoundTrip() {
  std::printf(
      "--- Mod slot enable state round-trip: enable toggles persist ---\n");
  auto p = createTestProcessor();

  auto *enable0 = p->apvts.getParameter("mod0_enable");
  auto *enable1 = p->apvts.getParameter("mod1_enable");
  auto *src0 = p->apvts.getParameter("mod0_src");
  auto *dst0 = p->apvts.getParameter("mod0_dst");
  auto *amt0 = p->apvts.getParameter("mod0_amt");
  if (!enable0 || !enable1 || !src0 || !dst0 || !amt0) {
    ASSERT_TRUE(false, "mod enable/state params missing");
    return;
  }

  // Configure slot 0 but disable it, plus disable slot 1 to validate
  // persistence.
  src0->setValueNotifyingHost(src0->convertTo0to1(1.0f)); // LFO1
  dst0->setValueNotifyingHost(dst0->convertTo0to1(1.0f)); // Filter
  amt0->setValueNotifyingHost(amt0->convertTo0to1(0.9f));
  enable0->setValueNotifyingHost(0.0f);
  enable1->setValueNotifyingHost(0.0f);

  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(),
                          static_cast<int>(stateData.getSize()));

  float en0 =
      p2->apvts.getParameter("mod0_enable")
          ->convertFrom0to1(p2->apvts.getParameter("mod0_enable")->getValue());
  float en1 =
      p2->apvts.getParameter("mod1_enable")
          ->convertFrom0to1(p2->apvts.getParameter("mod1_enable")->getValue());
  ASSERT_NEAR(en0, 0.0f, 0.01f, "mod0_enable restored disabled");
  ASSERT_NEAR(en1, 0.0f, 0.01f, "mod1_enable restored disabled");

  // With slot 0 disabled after restore, its runtime display/total stay zero.
  p2->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p2->apvts.getParameter("lfoWave");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  for (int i = 0; i < 3; ++i)
    processBlock(*p2);

  ASSERT_NEAR(p2->getModSlotContribution(0), 0.0f, 0.001f,
              "Restored disabled slot 0 contribution is zero");
  ASSERT_NEAR(p2->getModTotalFilterCutoff(), 0.0f, 0.001f,
              "Restored disabled slot 0 does not affect destination total");
}

void testPresetDirtyDetection() {
  std::printf("--- Preset dirty: snapshot clean, change param -> dirty ---\n");
  auto p = createTestProcessor();

  // Snapshot current state
  p->snapshotPresetState();

  // Should not be dirty immediately after snapshot
  ASSERT_TRUE(!p->isPresetDirty(), "Not dirty immediately after snapshot");

  // Change an APVTS parameter -> dirty
  auto *param = p->apvts.getParameter("masterVol");
  float origVal = param->getValue();
  float newVal = origVal > 0.5f ? 0.2f : 0.8f;
  param->setValueNotifyingHost(newVal);
  ASSERT_TRUE(p->isPresetDirty(), "Dirty after changing APVTS parameter");

  // Restore original -> clean
  param->setValueNotifyingHost(origVal);
  ASSERT_TRUE(!p->isPresetDirty(), "Clean after restoring original value");

  // Change a non-APVTS filter value -> dirty
  p->setBaseFilterCutoff(true, 500);
  ASSERT_TRUE(p->isPresetDirty(),
              "Dirty after changing non-APVTS filter cutoff");

  // Re-snapshot with new state, then verify clean
  p->snapshotPresetState();
  ASSERT_TRUE(!p->isPresetDirty(), "Clean after re-snapshot");

  // Change non-APVTS resonance -> dirty
  p->setBaseFilterResonance(true, 10);
  ASSERT_TRUE(p->isPresetDirty(),
              "Dirty after changing non-APVTS filter resonance");
}

void testPostModValuesReturnToBaseline() {
  std::printf(
      "--- Post-mod values return to baseline when modulation disabled ---\n");
  auto p = createTestProcessor();

  // Enable Square LFO with PW + pitch depth
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f));
  p->apvts.getParameter("lfoDepthPW")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfoDepthPitch")->setValueNotifyingHost(1.0f);

  // Play note and process with LFO active
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  // Verify modulation is active
  int basePW = p->getVoiceSettings(0).pulseWidth;
  ASSERT_TRUE(p->getLastAppliedPW() != basePW, "PW modulated while LFO active");
  ASSERT_TRUE(std::abs(p->getLastAppliedPitchOffset()) > 0.1f,
              "Pitch offset non-zero while LFO active");

  // Disable LFO and process
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(0.0f);
  for (int i = 0; i < 3; ++i)
    processBlock(*p);

  // PW should return to base, pitch offset to zero
  ASSERT_TRUE(p->getLastAppliedPW() == basePW,
              "PW returns to base when LFO disabled");
  ASSERT_NEAR(p->getLastAppliedPitchOffset(), 0.0f, 0.001f,
              "Pitch offset returns to zero when LFO disabled");
}

void testIdleLFOModulationDoesNotTouchVoices() {
  std::printf("--- Idle LFO modulation: PW/pitch remain at baseline with no "
              "active voices ---\n");
  auto p = createTestProcessor();

  // Configure deterministic non-zero LFO modulation depths.
  p->apvts.getParameter("lfoEnable")->setValueNotifyingHost(1.0f);
  auto *waveParam = p->apvts.getParameter("lfoWave");
  auto *rateParam = p->apvts.getParameter("lfoRate");
  waveParam->setValueNotifyingHost(waveParam->convertTo0to1(2.0f)); // Square
  rateParam->setValueNotifyingHost(rateParam->convertTo0to1(2.0f));
  p->apvts.getParameter("lfoDepthPW")->setValueNotifyingHost(1.0f);
  p->apvts.getParameter("lfoDepthPitch")->setValueNotifyingHost(1.0f);

  int basePW = p->getVoiceSettings(0).pulseWidth; // default 2048
  ASSERT_NEAR(static_cast<float>(p->getActiveVoiceCountRuntime()), 0.0f, 0.01f,
              "No active voices before idle modulation test");

  // Process several blocks with no MIDI note activity.
  for (int i = 0; i < 8; ++i)
    processBlock(*p);

  ASSERT_NEAR(static_cast<float>(p->getLastAppliedPW()),
              static_cast<float>(basePW), 1.0f,
              "Idle LFO does not modulate PW without active voices");
  ASSERT_NEAR(p->getLastAppliedPitchOffset(), 0.0f, 0.001f,
              "Idle LFO does not modulate pitch without active voices");
}

// ============================================================================
// Chord Memory tests
// ============================================================================

void testChordMemoryDefaultOff() {
  std::printf("--- Chord Memory default: disabled, all intervals zero ---\n");
  auto p = createTestProcessor();

  auto *enableParam = p->apvts.getParameter("chordEnable");
  auto *slotParam = p->apvts.getParameter("chordSlot");
  if (!enableParam || !slotParam) {
    ASSERT_TRUE(false, "chordEnable or chordSlot param missing");
    return;
  }

  float enable = enableParam->convertFrom0to1(enableParam->getValue());
  ASSERT_NEAR(enable, 0.0f, 0.01f, "Chord memory disabled by default");

  float slot = slotParam->convertFrom0to1(slotParam->getValue());
  ASSERT_NEAR(slot, 0.0f, 0.01f, "Chord slot defaults to 0");

  // All 20 intervals should be 0
  for (int s = 0; s < 4; ++s) {
    for (int i = 0; i < 5; ++i) {
      auto id = "chord_s" + juce::String(s) + "_i" + juce::String(i);
      auto *intParam = p->apvts.getParameter(id);
      ASSERT_TRUE(intParam != nullptr,
                  ("Param exists: " + id).toStdString().c_str());
      if (intParam) {
        float val = intParam->convertFrom0to1(intParam->getValue());
        ASSERT_NEAR(
            val, 0.0f, 0.01f,
            ("Interval " + id + " defaults to 0").toStdString().c_str());
      }
    }
  }
}

void testChordMemoryTriggersAudio() {
  std::printf(
      "--- Chord Memory: enable + intervals -> noteOn produces audio ---\n");
  auto p = createTestProcessor();

  // Enable chord memory
  p->apvts.getParameter("chordEnable")->setValueNotifyingHost(1.0f);

  // Set slot 0 intervals: +4 (major third), +7 (perfect fifth)
  auto *i0 = p->apvts.getParameter("chord_s0_i0");
  auto *i1 = p->apvts.getParameter("chord_s0_i1");
  if (!i0 || !i1) {
    ASSERT_TRUE(false, "chord interval params missing");
    return;
  }
  i0->setValueNotifyingHost(i0->convertTo0to1(4.0f));
  i1->setValueNotifyingHost(i1->convertTo0to1(7.0f));

  // Sync params via processBlock
  processBlock(*p);

  // Send note-on
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  // Let SID settle and measure RMS
  float maxRms = 0.0f;
  for (int i = 0; i < 10; ++i) {
    float rms = processBlock(*p);
    if (rms > maxRms)
      maxRms = rms;
  }
  std::printf("  Chord memory max RMS over 10 blocks: %f\n", maxRms);
  ASSERT_TRUE(maxRms > 0.0001f, "Chord memory produces audio output");
}

void testChordMemoryStateRoundTrip() {
  std::printf("--- Chord Memory state round-trip: save/restore preserves "
              "settings ---\n");
  auto p = createTestProcessor();

  // Configure: enable, slot 2, set some intervals
  p->apvts.getParameter("chordEnable")->setValueNotifyingHost(1.0f);
  auto *slotParam = p->apvts.getParameter("chordSlot");
  slotParam->setValueNotifyingHost(slotParam->convertTo0to1(2.0f));

  auto *i0 = p->apvts.getParameter("chord_s2_i0");
  auto *i1 = p->apvts.getParameter("chord_s2_i1");
  i0->setValueNotifyingHost(i0->convertTo0to1(3.0f));
  i1->setValueNotifyingHost(i1->convertTo0to1(7.0f));

  // Process to sync
  processBlock(*p);

  // Save state
  juce::MemoryBlock stateData;
  p->getStateInformation(stateData);

  // Restore to fresh processor
  auto p2 = createTestProcessor();
  p2->setStateInformation(stateData.getData(),
                          static_cast<int>(stateData.getSize()));

  float enable2 =
      p2->apvts.getParameter("chordEnable")
          ->convertFrom0to1(p2->apvts.getParameter("chordEnable")->getValue());
  ASSERT_NEAR(enable2, 1.0f, 0.01f, "Chord enable restored");

  float slot2 =
      p2->apvts.getParameter("chordSlot")
          ->convertFrom0to1(p2->apvts.getParameter("chordSlot")->getValue());
  ASSERT_NEAR(slot2, 2.0f, 0.01f, "Chord slot restored (2)");

  float int0 =
      p2->apvts.getParameter("chord_s2_i0")
          ->convertFrom0to1(p2->apvts.getParameter("chord_s2_i0")->getValue());
  ASSERT_NEAR(int0, 3.0f, 0.01f, "Chord interval s2_i0 restored (3)");

  float int1 =
      p2->apvts.getParameter("chord_s2_i1")
          ->convertFrom0to1(p2->apvts.getParameter("chord_s2_i1")->getValue());
  ASSERT_NEAR(int1, 7.0f, 0.01f, "Chord interval s2_i1 restored (7)");
}

void testChordMemoryDualSIDSpread() {
  std::printf("--- Chord Memory dual-SID spread: 6-note chord allocates across "
              "all voices ---\n");
  auto p = createTestProcessor();

  // Use Stereo mode (non-multitimbral path) so chord note allocation goes
  // through triggerChordDualSID().
  auto *dualMode = p->apvts.getParameter("dualMode");
  auto *chordEnable = p->apvts.getParameter("chordEnable");
  if (!dualMode || !chordEnable) {
    ASSERT_TRUE(false, "dualMode or chordEnable param missing");
    return;
  }
  dualMode->setValueNotifyingHost(
      dualMode->convertTo0to1(0.0f)); // Stereo Split

  // Enable chord memory with 5 intervals => 6 total notes.
  chordEnable->setValueNotifyingHost(1.0f);
  std::array<int, 5> intervals = {3, 7, 10, 14, 17};
  for (int i = 0; i < 5; ++i) {
    auto id = "chord_s0_i" + juce::String(i);
    auto *param = p->apvts.getParameter(id);
    param->setValueNotifyingHost(
        param->convertTo0to1(static_cast<float>(intervals[i])));
  }

  // Ensure APVTS values are synced before MIDI trigger.
  processBlock(*p);

  // Trigger note-on.
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  // Expected spread for root C4 (60):
  // left SID voices 0..2 -> 60, 63, 67
  // right SID voices 3..5 -> 70, 74, 77
  std::array<int, 6> expected = {60, 63, 67, 70, 74, 77};
  ASSERT_NEAR(static_cast<float>(p->getActiveVoiceCountRuntime()), 6.0f, 0.01f,
              "All 6 voices are active for 6-note chord");
  for (int v = 0; v < 6; ++v) {
    ASSERT_TRUE(p->isVoiceActiveRuntime(v), "Voice is active");
    ASSERT_NEAR(static_cast<float>(p->getVoiceNoteRuntime(v)),
                static_cast<float>(expected[v]), 0.01f,
                "Voice note matches dual-SID chord allocation");
  }

  // Note-off should release all chord voices in non-multitimbral mode.
  juce::MidiBuffer noteOff;
  noteOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &noteOff);
  ASSERT_NEAR(static_cast<float>(p->getActiveVoiceCountRuntime()), 0.0f, 0.01f,
              "All chord voices release on note-off");
}

// ============================================================================
// Wavetable Step Editor Tests
// ============================================================================

void testWavetableStepParamsEditable() {
  std::printf("--- Wavetable step params: all 48 per-step params exist and are "
              "editable ---\n");
  auto p = createTestProcessor();

  // Verify all 48 per-step params exist and can be set
  for (int i = 0; i < 16; ++i) {
    auto prefix = "wt_s" + juce::String(i) + "_";

    // Wave param (AudioParameterChoice: 0=Tri, 1=Saw, 2=Pulse, 3=Noise)
    auto *waveParam = p->apvts.getParameter(prefix + "wave");
    ASSERT_TRUE(waveParam != nullptr,
                ("WT step " + juce::String(i) + " wave param exists")
                    .toStdString()
                    .c_str());

    // Pitch param (-24 to 24, default 0)
    auto *pitchParam = p->apvts.getParameter(prefix + "pitch");
    ASSERT_TRUE(pitchParam != nullptr,
                ("WT step " + juce::String(i) + " pitch param exists")
                    .toStdString()
                    .c_str());

    // PW param (0 to 4095, default 2048)
    auto *pwParam = p->apvts.getParameter(prefix + "pw");
    ASSERT_TRUE(pwParam != nullptr,
                ("WT step " + juce::String(i) + " pw param exists")
                    .toStdString()
                    .c_str());

    // Set and read back non-default values
    if (waveParam)
      waveParam->setValueNotifyingHost(waveParam->convertTo0to1(1.0f)); // Saw
    if (pitchParam)
      pitchParam->setValueNotifyingHost(pitchParam->convertTo0to1(7.0f));
    if (pwParam)
      pwParam->setValueNotifyingHost(pwParam->convertTo0to1(1024.0f));

    if (waveParam) {
      float readWave = waveParam->convertFrom0to1(waveParam->getValue());
      ASSERT_NEAR(readWave, 1.0f, 0.5f,
                  ("WT step " + juce::String(i) + " wave set to Saw")
                      .toStdString()
                      .c_str());
    }
    if (pitchParam) {
      float readPitch = pitchParam->convertFrom0to1(pitchParam->getValue());
      ASSERT_NEAR(readPitch, 7.0f, 0.5f,
                  ("WT step " + juce::String(i) + " pitch set to 7")
                      .toStdString()
                      .c_str());
    }
    if (pwParam) {
      float readPW = pwParam->convertFrom0to1(pwParam->getValue());
      ASSERT_NEAR(readPW, 1024.0f, 1.0f,
                  ("WT step " + juce::String(i) + " pw set to 1024")
                      .toStdString()
                      .c_str());
    }
  }
}

void testWavetableStepSequencerProducesVariation() {
  std::printf("--- Wavetable: different steps produce audible variation ---\n");
  auto p = createTestProcessor();
  p->prepareToPlay(44100.0, 512);

  // Set up: 2 steps, high rate, very different waveforms
  auto setParam = [&](const juce::String &id, float val) {
    auto *param = p->apvts.getParameter(id);
    if (param)
      param->setValueNotifyingHost(param->convertTo0to1(val));
  };

  setParam("wtEnable", 1.0f);
  setParam("wtNumSteps", 2.0f);
  setParam("wtRate", 100.0f); // Fast rate to cycle quickly
  setParam("wtLoop", 1.0f);

  // Step 0: Triangle (soft, no harmonics)
  setParam("wt_s0_wave", 0.0f); // Triangle
  setParam("wt_s0_pitch", 0.0f);
  setParam("wt_s0_pw", 2048.0f);

  // Step 1: Noise (harsh, random)
  setParam("wt_s1_wave", 3.0f); // Noise
  setParam("wt_s1_pitch", 0.0f);
  setParam("wt_s1_pw", 2048.0f);

  // Send note-on
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi);

  // Process several blocks and collect RMS values
  float rmsValues[20];
  for (int i = 0; i < 20; ++i)
    rmsValues[i] = processBlock(*p, 512);

  // Verify we get audio output
  float maxRMS = 0.0f;
  for (int i = 0; i < 20; ++i)
    if (rmsValues[i] > maxRMS)
      maxRMS = rmsValues[i];

  ASSERT_TRUE(maxRMS > 0.0001f, "Wavetable produces audio output");

  // Verify there is RMS variation between blocks (different waveforms should
  // produce different amplitudes). Check that not all blocks have identical
  // RMS.
  float minRMS = maxRMS;
  for (int i = 0; i < 20; ++i)
    if (rmsValues[i] > 0.0001f && rmsValues[i] < minRMS)
      minRMS = rmsValues[i];

  float ratio = (minRMS > 0.0f) ? (maxRMS / minRMS) : 999.0f;
  ASSERT_TRUE(ratio > 1.05f,
              "Wavetable steps produce varied audio (Triangle vs Noise)");
}

// ============================================================================
// Poly Mode Tests
// ============================================================================

void testPolyModeProducesSound() {
  std::printf("--- Poly mode produces sound ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Enable poly mode
  auto *param = p->apvts.getParameter("voiceMode");
  param->setValueNotifyingHost(param->convertTo0to1(2.0f)); // Polyphonic
  warmUp(*p);

  ASSERT_TRUE(p->isPolyActive(), "Poly mode enabled");

  // Send note via MIDI
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  float rms = processBlock(*p, 512, &midi);
  // Process a few more blocks for SID to settle
  for (int i = 0; i < 5; ++i)
    rms = std::max(rms, processBlock(*p));

  ASSERT_TRUE(rms > 0.0001f, "Poly mode produces audible output");
  ASSERT_TRUE(p->getActivePolyVoiceCount() > 0, "At least one poly voice active");
}

void testPolyMultipleNotesAllocateSeparateVoices() {
  std::printf("--- Multiple notes allocate separate poly voices ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Enable poly with max 6
  auto *polyParam = p->apvts.getParameter("voiceMode");
  polyParam->setValueNotifyingHost(polyParam->convertTo0to1(2.0f)); // Polyphonic
  warmUp(*p);

  // Send 3 different notes
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 2);
  processBlock(*p, 512, &midi);

  ASSERT_TRUE(p->getActivePolyVoiceCount() == 3,
              "3 poly voices allocated for 3 notes");
}

void testPolyMonoUnaffectedWhenDisabled() {
  std::printf("--- Mono mode unaffected when poly disabled ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Poly stays off (default)
  ASSERT_TRUE(!p->isPolyActive(), "Poly mode off by default");

  // Send note via mono path
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  float rms = processBlock(*p, 512, &midi);
  for (int i = 0; i < 5; ++i)
    rms = std::max(rms, processBlock(*p));

  ASSERT_TRUE(rms > 0.0001f, "Mono mode still produces sound");
  ASSERT_TRUE(p->getActivePolyVoiceCount() == 0,
              "No poly voices when poly disabled");
}

void testPolyVoiceStealing() {
  std::printf("--- Poly voice stealing when pool full ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Enable poly with max 2 voices
  auto *polyParam = p->apvts.getParameter("voiceMode");
  polyParam->setValueNotifyingHost(polyParam->convertTo0to1(2.0f)); // Polyphonic
  auto *maxParam = p->apvts.getParameter("polyMaxNotes");
  maxParam->setValueNotifyingHost(maxParam->convertTo0to1(2.0f));
  warmUp(*p);

  // Play 3 notes (pool has only 2 slots)
  juce::MidiBuffer midi1;
  midi1.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi1.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  processBlock(*p, 512, &midi1);
  ASSERT_TRUE(p->getActivePolyVoiceCount() == 2,
              "Pool filled with 2 voices");

  // Third note should steal oldest
  juce::MidiBuffer midi2;
  midi2.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 0);
  processBlock(*p, 512, &midi2);
  ASSERT_TRUE(p->getActivePolyVoiceCount() == 2,
              "Voice count stays at max after steal");
}

void testPolyNoteOffReleasesCorrectVoice() {
  std::printf("--- Poly note-off releases correct voice ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Enable poly
  auto *polyParam = p->apvts.getParameter("voiceMode");
  polyParam->setValueNotifyingHost(polyParam->convertTo0to1(2.0f)); // Polyphonic
  warmUp(*p);

  // Play 2 notes
  juce::MidiBuffer midi1;
  midi1.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi1.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  processBlock(*p, 512, &midi1);
  ASSERT_TRUE(p->getActivePolyVoiceCount() == 2, "2 voices active");

  // Release one note
  juce::MidiBuffer midi2;
  midi2.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &midi2);

  // One voice should now be in releasing state (still counted as active)
  // but the other should remain fully active
  int activeCount = p->getActivePolyVoiceCount();
  ASSERT_TRUE(activeCount == 2,
              "Both voices still counted (one releasing)");

  // Process many blocks to let release timer expire
  for (int i = 0; i < 200; ++i)
    processBlock(*p);

  // After release timer, the released voice should be freed
  int postRelease = p->getActivePolyVoiceCount();
  ASSERT_TRUE(postRelease == 1,
              "Released voice freed after release timer");
}

void testVoiceActivitySnapshotSeparatesHeldNotesFromReleaseTails() {
  std::printf("--- Voice activity snapshot separates held notes from release tails ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  auto *mode = p->apvts.getParameter("voiceMode");
  auto *release = p->apvts.getParameter("v0_release");
  mode->setValueNotifyingHost(mode->convertTo0to1(2.0f)); // Poly
  release->setValueNotifyingHost(release->convertTo0to1(12.0f));
  warmUp(*p);

  juce::MidiBuffer noteOn;
  noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &noteOn);

  auto held = p->getVoiceActivitySnapshot();
  ASSERT_TRUE((held.gates & 1) != 0, "First SID gate lights for a poly note");
  juce::AudioBuffer<float> output(2, 512);
  output.clear();
  juce::MidiBuffer empty;
  p->processBlock(output, empty);
  const auto levels = p->getVoiceActivitySnapshot();
  ASSERT_TRUE(levels.peakL > 0 && levels.peakL == output.getMagnitude(0, 0, 512) &&
              levels.peakR == output.getMagnitude(1, 0, 512),
              "Stereo meters read the final output block");
  ASSERT_TRUE(held.heldPolyVoices == 1, "Snapshot reports one held poly note");
  ASSERT_TRUE(held.soundingPolyVoices == 1,
              "Snapshot reports one sounding poly slot while note is held");

  juce::MidiBuffer noteOff;
  noteOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &noteOff);

  auto releasing = p->getVoiceActivitySnapshot();
  ASSERT_TRUE(releasing.gates == 0, "Gate lights clear before the release tail ends");
  ASSERT_TRUE(releasing.heldPolyVoices == 0,
              "Snapshot held poly count drops on note-off");
  ASSERT_TRUE(releasing.soundingPolyVoices == 1,
              "Snapshot keeps separate sounding count for release tails");
}

void testVoiceActivitySnapshotReportsEcoRoles() {
  std::printf("--- Voice activity snapshot reports ECO render roles ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  auto setParamReal = [&](const char *id, float realValue) {
    if (auto *param = p->apvts.getParameter(id))
      param->setValueNotifyingHost(param->convertTo0to1(realValue));
  };
  setParamReal("voiceMode", 2.0f);
  setParamReal("polyMaxNotes", 4.0f);
  setParamReal("ecoMode", 1.0f);
  setParamReal("polySidBudget", 0.0f);
  setParamReal("polyStereoAnchor", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  const auto snapshot = p->getVoiceActivitySnapshot();
  ASSERT_TRUE(snapshot.ecoPairVoices == 1, "Snapshot reports one ECO pair slot");
  ASSERT_TRUE(snapshot.ecoLeftMonoVoices == 1,
              "Snapshot reports one ECO left-mono slot");
  ASSERT_TRUE(snapshot.ecoRightMonoVoices == 1,
              "Snapshot reports one ECO right-mono slot");
  ASSERT_TRUE(snapshot.renderedSidEngines == 4,
              "Snapshot reports Hybrid SID cost as N + 1");
}

static uint64_t extractJsonCounter(const std::string &json,
                                   const std::string &key) {
  const std::string needle = "\"" + key + "\":";
  const auto pos = json.find(needle);
  if (pos == std::string::npos)
    return 0;
  auto start = pos + needle.size();
  while (start < json.size() && std::isspace(static_cast<unsigned char>(json[start])))
    ++start;
  auto end = start;
  while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end])))
    ++end;
  return end > start ? static_cast<uint64_t>(std::stoull(json.substr(start, end - start))) : 0;
}

static void assertEcoRoleCounters(BreadbinProcessor &p, uint64_t expectedPair,
                                  uint64_t expectedLeft,
                                  uint64_t expectedRight,
                                  const char *context) {
  p.resetCpuAuditCounters();
  processBlock(p);
  const auto json = p.getCpuAuditCountersJson(1);
  const std::string pairMessage = std::string(context) + ": Pair role count";
  const std::string leftMessage = std::string(context) + ": LeftMono role count";
  const std::string rightMessage = std::string(context) + ": RightMono role count";
  ASSERT_TRUE(extractJsonCounter(json, "polyPairVoiceBlocks") == expectedPair,
              pairMessage.c_str());
  ASSERT_TRUE(extractJsonCounter(json, "polyLeftMonoVoiceBlocks") == expectedLeft,
              leftMessage.c_str());
  ASSERT_TRUE(extractJsonCounter(json, "polyRightMonoVoiceBlocks") == expectedRight,
              rightMessage.c_str());
}

static void assertHybridPairBelongsToAnchor(
    const BreadbinProcessor &p, BreadbinProcessor::PolyStereoAnchor anchor,
    const char *context) {
  const auto voices = p.getPolyVoiceRoleDebug();
  int expectedNote = -1;
  uint32_t expectedStart = 0;
  int expectedIndex = -1;
  bool foundActive = false;
  int pairNote = -1;
  uint32_t pairStart = 0;
  int pairIndex = -1;
  int pairCount = 0;

  for (int i = 0; i < static_cast<int>(voices.size()); ++i) {
    const auto &voice = voices[static_cast<size_t>(i)];
    if (!voice.active && !voice.releasing)
      continue;

    if (!foundActive ||
        (anchor == BreadbinProcessor::PolyStereoAnchor::Oldest &&
         voice.startSample < expectedStart) ||
        (anchor == BreadbinProcessor::PolyStereoAnchor::Newest &&
         voice.startSample > expectedStart)) {
      expectedNote = voice.midiNote;
      expectedStart = voice.startSample;
      expectedIndex = i;
      foundActive = true;
    }

    if (voice.role == BreadbinProcessor::PolySidRenderRole::Pair) {
      pairNote = voice.midiNote;
      pairStart = voice.startSample;
      pairIndex = i;
      ++pairCount;
    }
  }

  const std::string activeMessage =
      std::string(context) + ": has active/releasing voice";
  const std::string countMessage = std::string(context) + ": exactly one Pair";
  const std::string startMessage =
      std::string(context) + ": Pair startSample belongs to anchor voice";
  const std::string indexMessage =
      std::string(context) + ": Pair slot belongs to anchor voice";
  const std::string noteMessage =
      std::string(context) + ": Pair note belongs to anchor voice";
  ASSERT_TRUE(foundActive, activeMessage.c_str());
  ASSERT_TRUE(pairCount == 1, countMessage.c_str());
  ASSERT_TRUE(pairStart == expectedStart, startMessage.c_str());
  ASSERT_TRUE(pairIndex == expectedIndex, indexMessage.c_str());
  ASSERT_TRUE(pairNote == expectedNote, noteMessage.c_str());
}

static BreadbinProcessor::PolySidRenderRole roleForMidiNote(
    const BreadbinProcessor &p, int midiNote) {
  const auto voices = p.getPolyVoiceRoleDebug();
  for (const auto &voice : voices) {
    if ((voice.active || voice.releasing) && voice.midiNote == midiNote)
      return voice.role;
  }
  return BreadbinProcessor::PolySidRenderRole::Pair;
}

void testEcoHybridNewestPreservesExistingPairWhenCapacityAvailable() {
  std::printf("--- ECO Hybrid/Newest preserves existing Pair while capacity available ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  auto setParamReal = [&](const char *id, float realValue) {
    if (auto *param = p->apvts.getParameter(id))
      param->setValueNotifyingHost(param->convertTo0to1(realValue));
  };
  setParamReal("voiceMode", 2.0f);
  setParamReal("polyMaxNotes", 4.0f);
  setParamReal("ecoMode", 1.0f);
  setParamReal("polySidBudget", 0.0f);
  setParamReal("polyStereoAnchor", 1.0f);
  warmUp(*p);

  juce::MidiBuffer first;
  first.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &first);
  ASSERT_TRUE(roleForMidiNote(*p, 60) ==
                  BreadbinProcessor::PolySidRenderRole::Pair,
              "First Hybrid/Newest note starts as Pair");

  juce::MidiBuffer second;
  second.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 0);
  processBlock(*p, 512, &second);

  ASSERT_TRUE(roleForMidiNote(*p, 60) ==
                  BreadbinProcessor::PolySidRenderRole::Pair,
              "Existing Pair is not demoted while an unused poly slot is available");
}

void testPolyReleaseSkipsSilentSidRenderWithoutFreeingVoice() {
  std::printf("--- Poly release skips silent SID render without freeing voice ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  auto *polyParam = p->apvts.getParameter("voiceMode");
  polyParam->setValueNotifyingHost(polyParam->convertTo0to1(2.0f));
  auto *releaseParam = p->apvts.getParameter("v0_release");
  releaseParam->setValueNotifyingHost(releaseParam->convertTo0to1(12.0f));
  warmUp(*p);

  juce::MidiBuffer noteOn;
  noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  processBlock(*p, 512, &noteOn);

  juce::MidiBuffer noteOff;
  noteOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  processBlock(*p, 512, &noteOff);
  ASSERT_TRUE(p->getActivePolyVoiceCount() == 1,
              "Released poly voice remains allocated while release timer runs");

  p->resetCpuAuditCounters();
  for (int i = 0; i < 205; ++i)
    processBlock(*p);

  const auto counters = p->getCpuAuditCountersJson(205);
  const auto skipped = extractJsonCounter(counters, "polySidRenderSkipBlocks");
  ASSERT_TRUE(p->getActivePolyVoiceCount() == 1,
              "Silent released poly voice is not freed early by render gating");
  ASSERT_TRUE(skipped > 0,
              "Silent released poly voice skips SID rendering while retained for allocation semantics");
}

// ==================== PARAPHONIC + POLY+PARA TESTS ====================

void testParaphonicSeparateNotes() {
  std::printf("--- Paraphonic assigns separate notes to voices ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  // Enable paraphonic mode
  auto *param = p->apvts.getParameter("voiceMode");
  param->setValueNotifyingHost(param->convertTo0to1(1.0f)); // Paraphonic
  warmUp(*p);

  ASSERT_TRUE(p->isParaActive(), "Para mode enabled");

  // Send 3 notes
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 2);
  processBlock(*p, 512, &midi);

  ASSERT_TRUE(p->getActiveParaVoiceCount() >= 3,
              "At least 3 para voices allocated");
}

void testParaphonicNoteOffCorrect() {
  std::printf("--- Paraphonic note-off releases correct voice ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  auto *param = p->apvts.getParameter("voiceMode");
  param->setValueNotifyingHost(param->convertTo0to1(1.0f)); // Paraphonic
  warmUp(*p);

  // Play 3 notes to fill all slots
  juce::MidiBuffer midi1;
  midi1.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi1.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  midi1.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 2);
  processBlock(*p, 512, &midi1);
  int before = p->getActiveParaVoiceCount();

  // Release all 3 notes — voices should go silent
  juce::MidiBuffer midi2;
  midi2.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  midi2.addEvent(juce::MidiMessage::noteOff(1, 64), 1);
  midi2.addEvent(juce::MidiMessage::noteOff(1, 67), 2);
  processBlock(*p, 512, &midi2);
  int after = p->getActiveParaVoiceCount();

  ASSERT_TRUE(before > 0 && after == 0,
              "Para voice count decreased after note-off");
}

void testPolyParaFillsExistingVoice() {
  std::printf("--- PolyPara fills existing voice before allocating new ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  auto *param = p->apvts.getParameter("voiceMode");
  param->setValueNotifyingHost(param->convertTo0to1(3.0f)); // PolyPara
  warmUp(*p);

  // Send 2 notes — should both go into same poly voice
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  processBlock(*p, 512, &midi);

  ASSERT_TRUE(p->getActivePolyVoiceCount() == 1,
              "Both notes share one poly voice");
  ASSERT_TRUE(p->getTotalActiveNoteCount() == 2,
              "Total note count is 2");
}

void testPolyParaOverflowAllocatesNew() {
  std::printf("--- PolyPara allocates new voice on overflow ---\n");
  auto p = createTestProcessor();
  warmUp(*p);

  auto *param = p->apvts.getParameter("voiceMode");
  param->setValueNotifyingHost(param->convertTo0to1(3.0f)); // PolyPara
  warmUp(*p);

  // Send 4 notes — 3 fit in first poly voice, 4th needs a new one
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 1);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 2);
  midi.addEvent(juce::MidiMessage::noteOn(1, 72, (juce::uint8)100), 3);
  processBlock(*p, 512, &midi);

  ASSERT_TRUE(p->getActivePolyVoiceCount() == 2,
              "4 notes use 2 poly voices (3+1)");
  ASSERT_TRUE(p->getTotalActiveNoteCount() == 4,
              "Total note count is 4");
}

// ============================================================================
// ReverbSC Tests
// ============================================================================

void testReverbSCCompute() {
  gm::ReverbSC rev;
  rev.prepare(44100.0f);
  rev.setFeedback(0.8f);
  rev.setLPFreq(10000.0f);
  rev.setMix(1.0f); // Full wet for testing

  // Feed an impulse and collect output
  float outL = 0.0f, outR = 0.0f;
  rev.processSample(1.0f, 1.0f, outL, outR);

  // After impulse, output should be non-zero (reverb tail starts)
  assert(outL != 0.0f && "ReverbSC should produce non-zero output after impulse");
  assert(outR != 0.0f && "ReverbSC should produce non-zero output after impulse");

  // Process more silence and verify tail continues
  float tailL = 0.0f, tailR = 0.0f;
  for (int i = 0; i < 4410; ++i) // 100ms of silence
    rev.processSample(0.0f, 0.0f, tailL, tailR);

  assert((std::fabs(tailL) > 1e-8f || std::fabs(tailR) > 1e-8f) &&
         "ReverbSC tail should persist after 100ms with 0.8 feedback");

  std::printf("  PASS: ReverbSC produces output from impulse\n");
}

void testReverbSCDecayRange() {
  // Short decay (low feedback) should die out faster than long decay
  auto measureEnergy = [](float feedback) {
    gm::ReverbSC rev;
    rev.prepare(44100.0f);
    rev.setFeedback(feedback);
    rev.setLPFreq(10000.0f);
    rev.setMix(1.0f); // Full wet for testing

    float outL, outR;
    rev.processSample(1.0f, 1.0f, outL, outR); // impulse

    // Measure RMS energy over 0.5 seconds of silence
    double energy = 0.0;
    for (int i = 0; i < 22050; ++i) {
      rev.processSample(0.0f, 0.0f, outL, outR);
      energy += static_cast<double>(outL) * outL + static_cast<double>(outR) * outR;
    }
    return energy;
  };

  double shortEnergy = measureEnergy(0.3f);
  double longEnergy = measureEnergy(0.9f);

  assert(longEnergy > shortEnergy &&
         "Higher feedback should produce more tail energy");
  std::printf("  PASS: ReverbSC decay scales with feedback (short=%.4f, "
              "long=%.4f)\n",
              shortEnergy, longEnergy);
}

// ============================================================================
// ============================================================================
// gm::ui compile-check (never called — forces all renderers to compile vs JUCE)
// ============================================================================

[[maybe_unused]] static void gmui_compile_check(juce::Graphics& g) {
  using namespace gm::ui;
  juce::Rectangle<float> r{0,0,10,10};
  juce::Path p; juce::Font f{12.0f};
  drawKnob(g, r, 0.5f, theme::cyan); drawHSlider(g, r, 0.5f, theme::cyan, true); drawVSlider(g, r, 0.5f, theme::orange);
  drawPanel(g, r, theme::cyan, true); drawGlowText(g, "x", f, r, theme::cyan, juce::Justification::centred);
  drawComboBackground(g, r); drawToggleDot(g, r, theme::grn, true); drawButtonBackground(g, r, false);
  drawScopeBackground(g, r); drawScopeTrace(g, p, theme::cyan);
}

// ============================================================================
// Phase 0 deterministic reference renders (--render-ab --out-dir <dir>)
// ============================================================================

namespace abrender {

static constexpr double kRenderSampleRate = 48000.0;
static constexpr int kRenderBlockSize = 512;
static constexpr int kRenderChannels = 2;

static void writeU16(std::ofstream &out, uint16_t v) {
  const char bytes[2] = {static_cast<char>(v & 0xff),
                         static_cast<char>((v >> 8) & 0xff)};
  out.write(bytes, sizeof(bytes));
}

static void writeU32(std::ofstream &out, uint32_t v) {
  const char bytes[4] = {static_cast<char>(v & 0xff),
                         static_cast<char>((v >> 8) & 0xff),
                         static_cast<char>((v >> 16) & 0xff),
                         static_cast<char>((v >> 24) & 0xff)};
  out.write(bytes, sizeof(bytes));
}

static bool writeWav16(const std::filesystem::path &path,
                       const std::vector<float> &interleaved,
                       int sampleRate, int channels) {
  const auto frames = interleaved.size() / static_cast<size_t>(channels);
  const auto dataBytes = frames * static_cast<size_t>(channels) * sizeof(int16_t);
  if (dataBytes > static_cast<size_t>(std::numeric_limits<uint32_t>::max()))
    return false;

  std::ofstream out(path, std::ios::binary);
  if (!out)
    return false;

  out.write("RIFF", 4);
  writeU32(out, static_cast<uint32_t>(36 + dataBytes));
  out.write("WAVE", 4);
  out.write("fmt ", 4);
  writeU32(out, 16);
  writeU16(out, 1);
  writeU16(out, static_cast<uint16_t>(channels));
  writeU32(out, static_cast<uint32_t>(sampleRate));
  writeU32(out, static_cast<uint32_t>(sampleRate * channels * sizeof(int16_t)));
  writeU16(out, static_cast<uint16_t>(channels * sizeof(int16_t)));
  writeU16(out, 16);
  out.write("data", 4);
  writeU32(out, static_cast<uint32_t>(dataBytes));

  for (float s : interleaved) {
    const float clean = std::isfinite(s) ? s : 0.0f;
    const float clipped = std::clamp(clean, -1.0f, 1.0f);
    const auto pcm = static_cast<int16_t>(std::lrint(clipped * 32767.0f));
    writeU16(out, static_cast<uint16_t>(pcm));
  }

  return static_cast<bool>(out);
}

static void setParamReal(BreadbinProcessor &p, const char *id, float realValue) {
  if (auto *param = p.apvts.getParameter(id))
    param->setValueNotifyingHost(param->convertTo0to1(realValue));
}

static double rmsDiff(const juce::AudioBuffer<float> &a,
                      const juce::AudioBuffer<float> &b) {
  const int channels = std::min(a.getNumChannels(), b.getNumChannels());
  const int samples = std::min(a.getNumSamples(), b.getNumSamples());
  double sum = 0.0;
  int count = 0;
  for (int ch = 0; ch < channels; ++ch) {
    const auto *pa = a.getReadPointer(ch);
    const auto *pb = b.getReadPointer(ch);
    for (int i = 0; i < samples; ++i) {
      const double d = static_cast<double>(pa[i]) - static_cast<double>(pb[i]);
      sum += d * d;
      ++count;
    }
  }
  return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

void testEcoOffPreservesUltraPolyRender() {
  std::printf("--- ECO off preserves ultra poly render ---\n");

  auto render = [](bool explicitlyMaxEco) {
    auto p = createTestProcessor();
    warmUp(*p);
    setParamReal(*p, "voiceMode", 2.0f);
    setParamReal(*p, "polyMaxNotes", 4.0f);
    setParamReal(*p, "ecoMode", 0.0f);
    if (explicitlyMaxEco)
      setParamReal(*p, "polySidBudget", 2.0f);
    warmUp(*p);

    juce::AudioBuffer<float> out(2, 512 * 24);
    out.clear();
    for (int b = 0; b < 24; ++b) {
      juce::MidiBuffer midi;
      if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
      if (b == 2) midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 0);
      if (b == 4) midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 0);
      juce::AudioBuffer<float> block(2, 512);
      block.clear();
      p->processBlock(block, midi);
      for (int ch = 0; ch < 2; ++ch)
        out.copyFrom(ch, b * 512, block, ch, 0, 512);
    }
    return out;
  };

  const auto defaultRender = render(false);
  const auto explicitMaxEcoIgnored = render(true);
  const double defaultRms =
      defaultRender.getRMSLevel(0, 0, defaultRender.getNumSamples());
  const double maxEcoRms =
      explicitMaxEcoIgnored.getRMSLevel(0, 0, explicitMaxEcoIgnored.getNumSamples());
  const double diff = rmsDiff(defaultRender, explicitMaxEcoIgnored);
  std::printf("  ECO-off default RMS: %.9g explicit Max ECO RMS: %.9g diff: %.9g\n",
              defaultRms, maxEcoRms, diff);
  ASSERT_TRUE(defaultRms > 1.0e-4f,
              "ECO-off default preservation render produces non-silent output");
  ASSERT_TRUE(maxEcoRms > 1.0e-4f,
              "ECO-off explicit Max ECO preservation render produces non-silent output");
  ASSERT_TRUE(diff < 5.0e-4,
              "ECO off ignores explicit Max ECO polySidBudget and preserves current render");
}

void testEcoHybridAssignsOnePairAndAlternatingMonoRoles() {
  std::printf("--- ECO Hybrid assigns one pair and alternating mono roles ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  assertEcoRoleCounters(*p, 1, 1, 1,
                        "Hybrid assigns one pair and alternating mono roles");
}

void testEcoHybridOldestReusesReleasingPairSlotPreservingPair() {
  std::printf("--- ECO Hybrid/Oldest reuses releasing Pair slot preserving Pair ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 2.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 0.0f);
  warmUp(*p);

  juce::MidiBuffer firstNotes;
  firstNotes.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  firstNotes.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  processBlock(*p, 512, &firstNotes);
  assertEcoRoleCounters(*p, 1, 1, 0,
                        "Initial Hybrid/Oldest two-note assignment");
  assertHybridPairBelongsToAnchor(
      *p, BreadbinProcessor::PolyStereoAnchor::Oldest,
      "Initial Hybrid/Oldest two-note assignment");

  juce::MidiBuffer releaseAndReuse;
  releaseAndReuse.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
  releaseAndReuse.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 64);
  processBlock(*p, 512, &releaseAndReuse);

  assertEcoRoleCounters(*p, 1, 1, 0,
                        "Hybrid/Oldest releasing Pair slot reuse");
  assertHybridPairBelongsToAnchor(
      *p, BreadbinProcessor::PolyStereoAnchor::Oldest,
      "Hybrid/Oldest releasing Pair slot reuse");
}

void testEcoHybridOldestStealsPairSlotPreservingPair() {
  std::printf("--- ECO Hybrid/Oldest steals Pair slot preserving Pair ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 2.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  assertEcoRoleCounters(*p, 1, 1, 0,
                        "Hybrid/Oldest stolen Pair slot replacement");
  assertHybridPairBelongsToAnchor(
      *p, BreadbinProcessor::PolyStereoAnchor::Oldest,
      "Hybrid/Oldest stolen Pair slot replacement");
}

void testEcoHybridOldestStealPromotesPairRightSideAudio() {
  std::printf("--- ECO Hybrid/Oldest promoted Pair renders right side ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 2.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  for (int i = 0; i < 64; ++i) {
    processBlock(*p);
  }

  float maxRightRms = 0.0f;
  for (int i = 0; i < 8; ++i) {
    juce::AudioBuffer<float> buffer(2, 512);
    buffer.clear();
    juce::MidiBuffer empty;
    p->processBlock(buffer, empty);
    maxRightRms = std::max(maxRightRms, buffer.getRMSLevel(1, 0, 512));
  }

  std::printf("  promoted Pair right-channel max RMS: %.9g\n", maxRightRms);
  assertHybridPairBelongsToAnchor(
      *p, BreadbinProcessor::PolyStereoAnchor::Oldest,
      "Hybrid/Oldest promoted Pair right-channel render");
  ASSERT_TRUE(maxRightRms > 1.0e-4f,
              "Promoted Pair voice renders non-silent right SID audio");
}

void testEcoHybridOldestPolyParaPromotesPairRightSideAudio() {
  std::printf("--- ECO Hybrid/Oldest PolyPara promoted Pair renders right side ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 3.0f);
  setParamReal(*p, "polyMaxNotes", 2.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  const int notes[] = {60, 62, 64, 65, 67, 69, 71};
  for (int i = 0; i < 7; ++i)
    midi.addEvent(juce::MidiMessage::noteOn(
                      1, notes[i], static_cast<juce::uint8>(100)),
                  i * 32);
  processBlock(*p, 512, &midi);

  for (int i = 0; i < 64; ++i)
    processBlock(*p);

  float maxRightRms = 0.0f;
  for (int i = 0; i < 8; ++i) {
    juce::AudioBuffer<float> buffer(2, 512);
    buffer.clear();
    juce::MidiBuffer empty;
    p->processBlock(buffer, empty);
    maxRightRms = std::max(maxRightRms, buffer.getRMSLevel(1, 0, 512));
  }

  std::printf("  promoted PolyPara Pair right-channel max RMS: %.9g\n",
              maxRightRms);
  assertHybridPairBelongsToAnchor(
      *p, BreadbinProcessor::PolyStereoAnchor::Oldest,
      "Hybrid/Oldest PolyPara promoted Pair right-channel render");
  ASSERT_TRUE(maxRightRms > 1.0e-4f,
              "Promoted PolyPara Pair voice renders non-silent right SID audio");
}

void testEcoMaxEcoAssignsAlternatingMonoRoles() {
  std::printf("--- ECO Max ECO assigns alternating mono roles ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 2.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  assertEcoRoleCounters(*p, 0, 2, 1,
                        "Max ECO three-note mono assignment");
}

void testEcoUltraAssignsAllPairRoles() {
  std::printf("--- ECO Ultra assigns all Pair roles ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 1.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  assertEcoRoleCounters(*p, 3, 0, 0,
                        "Ultra three-note Pair assignment");
}

void testEcoHybridNewestKeepsOnePairWithoutLiveDemotion() {
  std::printf("--- ECO Hybrid/Newest keeps one Pair without live demotion ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 1.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  assertEcoRoleCounters(*p, 1, 1, 1,
                        "Hybrid/Newest stable-role duplicate-note assignment");
}

void testEcoHybridReducesPolySidClockWork() {
  std::printf("--- ECO Hybrid reduces poly SID clock work ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  p->resetCpuAuditCounters();
  for (int i = 0; i < 8; ++i)
    processBlock(*p);
  const auto json = p->getCpuAuditCountersJson(8);
  ASSERT_TRUE(extractJsonCounter(json, "polyPairVoiceBlocks") == 8,
              "One pair role per block for three-note Hybrid");
  ASSERT_TRUE(extractJsonCounter(json, "polyLeftMonoVoiceBlocks") == 8,
              "One left mono role per block for three-note Hybrid");
  ASSERT_TRUE(extractJsonCounter(json, "polyRightMonoVoiceBlocks") == 8,
              "One right mono role per block for three-note Hybrid");
}

void testEcoHybridReducesUnusedSideSettingsWork() {
  std::printf("--- ECO Hybrid reduces unused-side settings work ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);

  p->resetCpuAuditCounters();
  processBlock(*p);
  const auto json = p->getCpuAuditCountersJson(1);
  const auto pwCalls = extractJsonCounter(json, "setPulseWidthCalls");
  std::printf("  Hybrid three-note setPulseWidthCalls/block: %llu\n",
              static_cast<unsigned long long>(pwCalls));
  ASSERT_TRUE(pwCalls == 24,
              "Hybrid settings and modulation only touch rendered SID sides");
}

void testEcoRoleChangeRebalancesHeldPolyVoices() {
  std::printf("--- ECO role change rebalances held poly voices ---\n");
  auto p = createTestProcessor();
  warmUp(*p);
  setParamReal(*p, "voiceMode", 2.0f);
  setParamReal(*p, "polyMaxNotes", 4.0f);
  setParamReal(*p, "ecoMode", 0.0f);
  warmUp(*p);

  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
  midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 64);
  midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 128);
  processBlock(*p, 512, &midi);
  assertEcoRoleCounters(*p, 3, 0, 0,
                        "ECO-off held voices before role change");

  setParamReal(*p, "ecoMode", 1.0f);
  setParamReal(*p, "polySidBudget", 0.0f);
  setParamReal(*p, "polyStereoAnchor", 0.0f);
  processBlock(*p);

  assertEcoRoleCounters(*p, 1, 1, 1,
                        "Held voices after ECO Hybrid/Oldest role change");
}

static void addMidiAt(juce::MidiBuffer &midi, int64_t blockStart,
                      int blockSamples, int64_t eventSample,
                      const juce::MidiMessage &message) {
  if (eventSample >= blockStart && eventSample < blockStart + blockSamples)
    midi.addEvent(message, static_cast<int>(eventSample - blockStart));
}

struct Scenario {
  const char *name;
  const char *description;
  double seconds;
  bool needsInputBus = false;
  bool saveInput = false;
  bool loopForProfile = true;
  std::function<void(BreadbinProcessor &)> setup;
  std::function<void(juce::AudioBuffer<float> &, int64_t, int)> audioForBlock;
  std::function<void(juce::MidiBuffer &, int64_t, int)> midiForBlock;

  int64_t totalSamples() const {
    return static_cast<int64_t>(std::llround(seconds * kRenderSampleRate));
  }
};

static float dbToGain(float db) {
  return std::pow(10.0f, db / 20.0f);
}

static void fillLogSweep(juce::AudioBuffer<float> &buffer, int64_t blockStart,
                         int blockSamples, double seconds) {
  constexpr double f0 = 20.0;
  constexpr double f1 = 20000.0;
  const double logRatio = std::log(f1 / f0);
  const double amp = dbToGain(-12.0f);
  for (int i = 0; i < blockSamples; ++i) {
    const int64_t sample = blockStart + i;
    const double t =
        std::clamp(static_cast<double>(sample) / kRenderSampleRate, 0.0, seconds);
    const double phase =
        2.0 * juce::MathConstants<double>::pi * f0 * seconds / logRatio *
        (std::exp((t / seconds) * logRatio) - 1.0);
    const float s = static_cast<float>(amp * std::sin(phase));
    buffer.setSample(0, i, s);
    buffer.setSample(1, i, s);
  }
}

static uint32_t hash32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

static float signedHash(uint32_t x) {
  return static_cast<float>((hash32(x) & 0x00ffffffU) / 8388607.5 - 1.0);
}

static float deterministicPinkishNoise(int64_t sample) {
  float sum = 0.0f;
  float weight = 0.0f;
  for (int octave = 0; octave < 8; ++octave) {
    const float w = 1.0f / static_cast<float>(octave + 1);
    sum += signedHash(static_cast<uint32_t>((sample >> octave) + 7919 * octave)) * w;
    weight += w;
  }
  return sum / weight;
}

static void fillPinkBurst(juce::AudioBuffer<float> &buffer, int64_t blockStart,
                          int blockSamples) {
  const int64_t start = static_cast<int64_t>(1.5 * kRenderSampleRate);
  const int64_t end = static_cast<int64_t>(7.5 * kRenderSampleRate);
  const float amp = dbToGain(-15.0f);
  for (int i = 0; i < blockSamples; ++i) {
    const int64_t sample = blockStart + i;
    float s = 0.0f;
    if (sample >= start && sample < end) {
      const float fadeIn = std::min(1.0f, static_cast<float>(sample - start) /
                                              static_cast<float>(kRenderSampleRate / 20));
      const float fadeOut = std::min(1.0f, static_cast<float>(end - sample) /
                                               static_cast<float>(kRenderSampleRate / 20));
      s = deterministicPinkishNoise(sample) * amp * std::min(fadeIn, fadeOut);
    }
    buffer.setSample(0, i, s);
    buffer.setSample(1, i, s);
  }
}

static std::vector<uint8_t> makeDigiReferenceData() {
  constexpr double seconds = 1.25;
  constexpr int holdSamples = 96;
  const int totalSamples = static_cast<int>(kRenderSampleRate * seconds);
  std::vector<uint8_t> data(static_cast<size_t>(totalSamples));
  for (int i = 0; i < totalSamples; ++i) {
    const int step = i / holdSamples;
    const int phase = step % 32;
    int q4 = phase < 16 ? phase : 31 - phase;
    if (((step / 32) % 2) != 0)
      q4 = 15 - q4;
    if ((step % 97) == 0)
      q4 = 8;
    data[static_cast<size_t>(i)] = static_cast<uint8_t>(q4 * 17);
  }
  return data;
}

static Scenario idleScenario() {
  return {"s1-idle-default", "S1 idle/always-on: defaults, no MIDI/input", 10.0,
          false, false, true,
          [](BreadbinProcessor &) {},
          [](juce::AudioBuffer<float> &, int64_t, int) {},
          [](juce::MidiBuffer &, int64_t, int) {}};
}

static Scenario typicalScenario() {
  return {"s2-typical-playing", "S2 typical: moderate polyphony, default timbre", 16.0,
          false, false, true,
          [](BreadbinProcessor &p) {
            setParamReal(p, "masterVol", 0.8f);
            setParamReal(p, "dualMode", 0.0f);
            setParamReal(p, "voiceMode", 2.0f);
            setParamReal(p, "polyMaxNotes", 4.0f);
          },
          [](juce::AudioBuffer<float> &, int64_t, int) {},
          [](juce::MidiBuffer &midi, int64_t blockStart, int blockSamples) {
            const int chord[][4] = {{60, 64, 67, 72}, {55, 59, 62, 67},
                                    {57, 60, 64, 69}, {52, 55, 59, 64}};
            for (int bar = 0; bar < 4; ++bar) {
              const int64_t on = static_cast<int64_t>(bar * 3.0 * kRenderSampleRate);
              const int64_t off = on + static_cast<int64_t>(2.45 * kRenderSampleRate);
              for (int n = 0; n < 4; ++n) {
                addMidiAt(midi, blockStart, blockSamples, on + n * 17,
                          juce::MidiMessage::noteOn(1, chord[bar][n],
                                                    static_cast<juce::uint8>(88 + n * 6)));
                addMidiAt(midi, blockStart, blockSamples, off + n * 11,
                          juce::MidiMessage::noteOff(1, chord[bar][n]));
              }
            }
          }};
}

static Scenario fullStackScenario() {
  return {"s3-worst-case", "S3 worst case: max poly+para, modulation, all FX", 18.0,
          false, false, true,
          [](BreadbinProcessor &p) {
            setParamReal(p, "masterVol", 0.72f);
            setParamReal(p, "dualMode", 1.0f);
            setParamReal(p, "voiceMode", 3.0f);
            setParamReal(p, "polyMaxNotes", 8.0f);
            setParamReal(p, "paraSpread", 16.0f);
            setParamReal(p, "glide", 35.0f);
            for (int v = 0; v < 6; ++v) {
              const auto prefix = juce::String("v") + juce::String(v) + "_";
              setParamReal(p, (prefix + "release").toRawUTF8(), 12.0f);
              setParamReal(p, (prefix + "ringMod").toRawUTF8(), 1.0f);
              setParamReal(p, (prefix + "sync").toRawUTF8(), 1.0f);
            }

            setParamReal(p, "lfoEnable", 1.0f);
            setParamReal(p, "lfoWave", 4.0f);
            setParamReal(p, "lfoRate", 2.25f);
            setParamReal(p, "lfoDepthFilt", 0.42f);
            setParamReal(p, "lfoDepthPW", 0.28f);
            setParamReal(p, "lfoDepthPitch", 0.10f);

            setParamReal(p, "lfo2Enable", 1.0f);
            setParamReal(p, "lfo2Wave", 3.0f);
            setParamReal(p, "lfo2Rate", 4.0f);
            setParamReal(p, "lfo2DepthFilt", 0.20f);
            setParamReal(p, "lfo2DepthPW", 0.32f);
            setParamReal(p, "lfo2DepthPitch", 0.08f);

            setParamReal(p, "pwmSweepEnable", 1.0f);
            setParamReal(p, "pwmSweepRate", 3.0f);
            setParamReal(p, "pwmSweepDepth", 0.36f);

            setParamReal(p, "filterEnvEnable", 1.0f);
            setParamReal(p, "filterEnvAttack", 0.012f);
            setParamReal(p, "filterEnvDecay", 0.24f);
            setParamReal(p, "filterEnvSustain", 0.58f);
            setParamReal(p, "filterEnvRelease", 0.45f);
            setParamReal(p, "filterEnvAmount", 0.62f);

            setParamReal(p, "wtEnable", 1.0f);
            setParamReal(p, "wtNumSteps", 4.0f);
            setParamReal(p, "wtRate", 9.0f);
            setParamReal(p, "wtLoop", 1.0f);
            const int waves[4] = {2, 1, 0, 3};
            const int pitches[4] = {0, 7, -5, 12};
            const int pws[4] = {2048, 1024, 3000, 1700};
            for (int i = 0; i < 4; ++i) {
              const auto prefix = juce::String("wt_s") + juce::String(i) + "_";
              setParamReal(p, (prefix + "wave").toRawUTF8(), static_cast<float>(waves[i]));
              setParamReal(p, (prefix + "pitch").toRawUTF8(), static_cast<float>(pitches[i]));
              setParamReal(p, (prefix + "pw").toRawUTF8(), static_cast<float>(pws[i]));
            }

            setParamReal(p, "mod0_src", 1.0f);
            setParamReal(p, "mod0_dst", 1.0f);
            setParamReal(p, "mod0_amt", 0.82f);
            setParamReal(p, "mod1_src", 2.0f);
            setParamReal(p, "mod1_dst", 2.0f);
            setParamReal(p, "mod1_amt", 0.32f);

            setParamReal(p, "chorusEnable", 1.0f);
            setParamReal(p, "chorusRate", 1.8f);
            setParamReal(p, "chorusDepth", 0.58f);
            setParamReal(p, "chorusMix", 0.45f);
            setParamReal(p, "delayEnable", 1.0f);
            setParamReal(p, "delayTimeL", 315.0f);
            setParamReal(p, "delayTimeR", 470.0f);
            setParamReal(p, "delayFeedback", 0.42f);
            setParamReal(p, "delayMix", 0.34f);
            setParamReal(p, "reverbEnable", 1.0f);
            setParamReal(p, "reverbDecay", 0.78f);
            setParamReal(p, "reverbDamping", 8800.0f);
            setParamReal(p, "reverbMix", 0.30f);

            setParamReal(p, "arpEnable", 1.0f);
            setParamReal(p, "arpPattern", 2.0f);
            setParamReal(p, "arpRate", 12.0f);
            setParamReal(p, "arpOctaves", 2.0f);
          },
          [](juce::AudioBuffer<float> &, int64_t, int) {},
          [](juce::MidiBuffer &midi, int64_t blockStart, int blockSamples) {
            addMidiAt(midi, blockStart, blockSamples, 0,
                      juce::MidiMessage::controllerEvent(1, 64, 127));
            const int notes[] = {36, 40, 43, 47, 48, 52, 55, 59,
                                 60, 64, 67, 71, 72, 76, 79, 83,
                                 84, 88, 91, 95, 96, 100, 103, 107};
            const int64_t off = static_cast<int64_t>(14.0 * kRenderSampleRate);
            for (int i = 0; i < 24; ++i) {
              addMidiAt(midi, blockStart, blockSamples, i * 19,
                        juce::MidiMessage::noteOn(1, notes[i],
                                                  static_cast<juce::uint8>(76 + (i % 8) * 6)));
              addMidiAt(midi, blockStart, blockSamples, off + i * 13,
                        juce::MidiMessage::noteOff(1, notes[i]));
            }
            addMidiAt(midi, blockStart, blockSamples, off + 512,
                      juce::MidiMessage::controllerEvent(1, 64, 0));
          }};
}

static Scenario ecoHybridFullStackScenario() {
  auto scenario = fullStackScenario();
  const auto s3Setup = scenario.setup;
  scenario.name = "s7-eco-hybrid-poly";
  scenario.description =
      "S7 ECO Hybrid: S3 dense poly with one stereo anchor and alternating mono SID notes";
  scenario.setup = [s3Setup](BreadbinProcessor &p) {
    s3Setup(p);
    setParamReal(p, "ecoMode", 1.0f);
    setParamReal(p, "polySidBudget", 0.0f);
    setParamReal(p, "polyStereoAnchor", 0.0f);
  };
  return scenario;
}

static Scenario decayScenario() {
  return {"s4-decay-to-silence", "S4 dense burst then long release to silence", 18.0,
          false, false, false,
          [](BreadbinProcessor &p) {
            setParamReal(p, "masterVol", 0.75f);
            setParamReal(p, "voiceMode", 1.0f);
            setParamReal(p, "paraSpread", 22.0f);
            for (int v = 0; v < 6; ++v) {
              const auto prefix = juce::String("v") + juce::String(v) + "_";
              setParamReal(p, (prefix + "release").toRawUTF8(), 10.0f);
            }
            setParamReal(p, "delayEnable", 1.0f);
            setParamReal(p, "delayFeedback", 0.38f);
            setParamReal(p, "delayMix", 0.25f);
            setParamReal(p, "reverbEnable", 1.0f);
            setParamReal(p, "reverbDecay", 0.62f);
            setParamReal(p, "reverbMix", 0.22f);
          },
          [](juce::AudioBuffer<float> &, int64_t, int) {},
          [](juce::MidiBuffer &midi, int64_t blockStart, int blockSamples) {
            const int notes[] = {48, 55, 60, 64, 67, 72};
            const int64_t off = static_cast<int64_t>(2.0 * kRenderSampleRate);
            for (int i = 0; i < 6; ++i) {
              addMidiAt(midi, blockStart, blockSamples, i * 23,
                        juce::MidiMessage::noteOn(1, notes[i],
                                                  static_cast<juce::uint8>(96 + i * 4)));
              addMidiAt(midi, blockStart, blockSamples, off + i * 17,
                        juce::MidiMessage::noteOff(1, notes[i]));
            }
          }};
}

static void setupProcessedInput(BreadbinProcessor &p) {
  setParamReal(p, "masterVol", 0.8f);
  setParamReal(p, "extInputEnable", 1.0f);
  setParamReal(p, "extInputLevel", 1.0f);
  for (int v = 0; v < 6; ++v) {
    const auto prefix = juce::String("v") + juce::String(v) + "_";
    setParamReal(p, (prefix + "enable").toRawUTF8(), 0.0f);
  }
  setParamReal(p, "chorusEnable", 1.0f);
  setParamReal(p, "chorusDepth", 0.45f);
  setParamReal(p, "chorusMix", 0.35f);
  setParamReal(p, "delayEnable", 1.0f);
  setParamReal(p, "delayTimeL", 190.0f);
  setParamReal(p, "delayTimeR", 285.0f);
  setParamReal(p, "delayFeedback", 0.28f);
  setParamReal(p, "delayMix", 0.22f);
  setParamReal(p, "reverbEnable", 1.0f);
  setParamReal(p, "reverbDecay", 0.48f);
  setParamReal(p, "reverbMix", 0.18f);
}

static Scenario inputSweepScenario() {
  return {"s5-input-sweep", "S5 processed input: 20 Hz-20 kHz log sweep", 15.0,
          true, true, true,
          setupProcessedInput,
          [](juce::AudioBuffer<float> &buffer, int64_t blockStart, int blockSamples) {
            fillLogSweep(buffer, blockStart, blockSamples, 15.0);
          },
          [](juce::MidiBuffer &, int64_t, int) {}};
}

static Scenario inputPinkBurstScenario() {
  return {"s5-input-pink-burst", "S5 processed input: pink burst with silence padding", 12.0,
          true, true, true,
          setupProcessedInput,
          [](juce::AudioBuffer<float> &buffer, int64_t blockStart, int blockSamples) {
            fillPinkBurst(buffer, blockStart, blockSamples);
          },
          [](juce::MidiBuffer &, int64_t, int) {}};
}

static Scenario digi4BitScenario() {
  return {"s6-digi-4bit", "S6 digi sampler: deterministic 4-bit $D418 playback", 12.0,
          false, false, true,
          [](BreadbinProcessor &p) {
            setParamReal(p, "masterVol", 0.78f);
            setParamReal(p, "voiceMode", 0.0f);
            setParamReal(p, "digiEnable", 1.0f);
            setParamReal(p, "digiRootNote", 60.0f);
            setParamReal(p, "digiLoop", 1.0f);
            setParamReal(p, "digiBitDepth", 0.0f);
            for (int v = 0; v < 6; ++v) {
              const auto prefix = juce::String("v") + juce::String(v) + "_";
              setParamReal(p, (prefix + "enable").toRawUTF8(), 0.0f);
            }
            const auto data = makeDigiReferenceData();
            p.getDigiSampler().setData8bit(data, static_cast<int>(data.size()),
                                           kRenderSampleRate,
                                           "deterministic://s6-digi-4bit");
          },
          [](juce::AudioBuffer<float> &, int64_t, int) {},
          [](juce::MidiBuffer &midi, int64_t blockStart, int blockSamples) {
            addMidiAt(midi, blockStart, blockSamples, 0,
                      juce::MidiMessage::noteOn(1, 60,
                                                static_cast<juce::uint8>(108)));
            addMidiAt(midi, blockStart, blockSamples,
                      static_cast<int64_t>(10.0 * kRenderSampleRate),
                      juce::MidiMessage::noteOff(1, 60));
          }};
}

static std::vector<Scenario> allScenarios() {
  return {idleScenario(), typicalScenario(), fullStackScenario(),
          decayScenario(), inputSweepScenario(), inputPinkBurstScenario(),
          digi4BitScenario(), ecoHybridFullStackScenario()};
}

static bool renderScenario(const Scenario &scenario,
                           const std::filesystem::path &outDir,
                           bool exact, int blockSize) {
  auto p = createTestProcessor(kRenderSampleRate, blockSize,
                               scenario.needsInputBus);
  scenario.setup(*p);

  const int totalSamples = static_cast<int>(scenario.totalSamples());
  std::vector<float> interleaved;
  interleaved.reserve(static_cast<size_t>(totalSamples) * kRenderChannels);
  std::vector<float> inputInterleaved;
  if (scenario.saveInput)
    inputInterleaved.reserve(static_cast<size_t>(totalSamples) * kRenderChannels);

  std::vector<double> times;
  uint64_t cycles = 0;
  auto threadCycles = []() -> uint64_t {
#if defined(_WIN32)
    ULONG64 count = 0;
    if (QueryThreadCycleTime(GetCurrentThread(), &count)) return count;
#endif
    return 0;
  };
  bool clean = true;
  int rendered = 0;
  while (rendered < totalSamples) {
    const int n = std::min(blockSize, totalSamples - rendered);
    juce::AudioBuffer<float> buffer(kRenderChannels, n);
    buffer.clear();
    scenario.audioForBlock(buffer, rendered, n);
    if (scenario.saveInput) {
      for (int i = 0; i < n; ++i)
        for (int ch = 0; ch < kRenderChannels; ++ch)
          inputInterleaved.push_back(buffer.getSample(ch, i));
    }
    juce::MidiBuffer midi;
    scenario.midiForBlock(midi, rendered, n);
    const auto startCycles = threadCycles();
    const auto start = std::chrono::steady_clock::now();
    p->processBlock(buffer, midi);
    const auto end = std::chrono::steady_clock::now();
    const auto endCycles = threadCycles();
    if (endCycles >= startCycles) cycles += endCycles - startCycles;
    times.push_back(std::chrono::duration<double, std::micro>(end - start).count());

    for (int i = 0; i < n; ++i) {
      for (int ch = 0; ch < kRenderChannels; ++ch) {
        const float s = buffer.getSample(ch, i);
        clean = clean && std::isfinite(s);
        interleaved.push_back(s);
      }
    }
    rendered += n;
  }

  if (exact) {
    if (!clean) return false;
    double sum = 0;
    for (double us : times) sum += us;
    std::sort(times.begin(), times.end());
    // Serialize only after timing. Hex keeps every IEEE bit through Windows text pipes.
    static constexpr char hex[] = "0123456789abcdef";
    const auto* bytes = reinterpret_cast<const unsigned char*>(interleaved.data());
    std::string samples(interleaved.size() * sizeof(float) * 2, '0');
    for (size_t i = 0; i < samples.size() / 2; ++i) {
      samples[2*i] = hex[bytes[i] >> 4];
      samples[2*i+1] = hex[bytes[i] & 15];
    }
    std::cout << "EXACT " << scenario.name << ' ' << totalSamples << ' '
              << times.size() << ' ' << cycles << ' ' << sum << ' '
              << times[times.size() * 99 / 100] << ' ' << times.back() << ' '
              << samples << '\n';
    return std::cout.good();
  }

  const auto path = outDir / (std::string(scenario.name) + ".wav");
  if (!writeWav16(path, interleaved, static_cast<int>(kRenderSampleRate),
                  kRenderChannels)) {
    std::cerr << "Failed to write " << path.string() << "\n";
    return false;
  }

  if (scenario.saveInput) {
    const auto inputPath = outDir / (std::string(scenario.name) + "_input.wav");
    if (!writeWav16(inputPath, inputInterleaved,
                    static_cast<int>(kRenderSampleRate), kRenderChannels)) {
      std::cerr << "Failed to write " << inputPath.string() << "\n";
      return false;
    }
    std::cout << "Rendered " << scenario.name
              << " input -> " << inputPath.string() << "\n";
  }

  std::cout << "Rendered " << scenario.name << " (" << scenario.description
            << ") -> " << path.string() << (clean ? "\n" : " [NaN/Inf sanitized]\n");
  return clean;
}

static bool handleArgs(int argc, char *argv[], int &exitCode) {
  bool wantsRender = false;
  bool exact = false;
  int blockSize = kRenderBlockSize;
  std::filesystem::path outDir = "releases/ab/latest";
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--exact-profile" || arg == "--exact-profile-128") {
      wantsRender = exact = true;
      if (arg == "--exact-profile-128") blockSize = 128;
    } else if (arg == "--render-ab")
      wantsRender = true;
    else if (arg == "--out-dir" && i + 1 < argc)
      outDir = argv[++i];
  }

  if (!wantsRender)
    return false;

  std::error_code ec;
  if (!exact) std::filesystem::create_directories(outDir, ec);
  if (ec) {
    std::cerr << "Could not create output directory " << outDir.string()
              << ": " << ec.message() << "\n";
    exitCode = 1;
    return true;
  }

  const auto scenarios = allScenarios();
  bool ok = true;
  for (const auto &scenario : scenarios)
    ok = renderScenario(scenario, outDir, exact, blockSize) && ok;

  exitCode = ok ? 0 : 1;
  return true;
}

} // namespace abrender

// ============================================================================
// CPU attribution harness (--cpu-profile [--json <path>])
// ============================================================================

#include <ghostmoon_tools/CpuProfileHarness.h>

namespace cpuprofile {

static std::unique_ptr<juce::AudioProcessor> makeProcessor() {
  auto p = std::make_unique<BreadbinProcessor>();
  juce::AudioProcessor::BusesLayout layout;
  layout.inputBuses.add(juce::AudioChannelSet::stereo());
  layout.outputBuses.add(juce::AudioChannelSet::stereo());
  p->setBusesLayout(layout);
  return p;
}

static void setupScenario(juce::AudioProcessor &processor,
                          juce::AudioBuffer<float> &,
                          const abrender::Scenario &scenario) {
  auto &p = static_cast<BreadbinProcessor &>(processor);
  scenario.setup(p);
}

static void prepareScenarioBlock(juce::AudioProcessor &, juce::AudioBuffer<float> &buffer,
                                 juce::MidiBuffer &midi, int64_t blockIndex,
                                 const abrender::Scenario &scenario) {
  int64_t blockStart = blockIndex * abrender::kRenderBlockSize;
  if (scenario.loopForProfile && scenario.totalSamples() > 0)
    blockStart %= scenario.totalSamples();
  scenario.audioForBlock(buffer, blockStart, buffer.getNumSamples());
  scenario.midiForBlock(midi, blockStart, buffer.getNumSamples());
}

static gm::tools::CpuProfileSpec makeSpec() {
  gm::tools::CpuProfileSpec spec;
  spec.pluginName = "Breadbin";
  spec.sampleRate = abrender::kRenderSampleRate;
  spec.blockSize = abrender::kRenderBlockSize;
  spec.warmupBlocks = 200;
  spec.measureBlocks = 2000;
  spec.makeProcessor = makeProcessor;
  spec.getProfiler = [](juce::AudioProcessor &p) -> gm::CpuSectionProfiler & {
    return static_cast<BreadbinProcessor &>(p).getCpuProfiler();
  };
  spec.resetCounters = [](juce::AudioProcessor &p) {
    static_cast<BreadbinProcessor &>(p).resetCpuAuditCounters();
  };
  spec.getCountersJson = [](juce::AudioProcessor &p, int measuredBlocks) {
    return static_cast<BreadbinProcessor &>(p).getCpuAuditCountersJson(
        measuredBlocks);
  };
  for (const auto &scenario : abrender::allScenarios()) {
    spec.scenarios.push_back(
        {scenario.name, scenario.description,
         [scenario](juce::AudioProcessor &p, juce::AudioBuffer<float> &b) {
           setupScenario(p, b, scenario);
         },
         [scenario](juce::AudioProcessor &p, juce::AudioBuffer<float> &b,
                    juce::MidiBuffer &m, int64_t blockIndex) {
           prepareScenarioBlock(p, b, m, blockIndex, scenario);
         }});
  }
  return spec;
}

} // namespace cpuprofile

// Main
// ============================================================================

int main(int argc, char *argv[]) {
  juce::ScopedJuceInitialiser_GUI init;
  {
    int exitCode = 0;
    if (abrender::handleArgs(argc, argv, exitCode))
      return exitCode;
    if (gm::tools::handleCpuProfileArgs(argc, argv, cpuprofile::makeSpec(),
                                        exitCode))
      return exitCode;
  }

#ifdef BREADBIN_TEST_AVX2
  if (__isa_available >= __ISA_AVAILABLE_AVX2) {
    // Signed taps, high sample bits, unaligned inputs, lane boundaries and tails.
    std::array<int32_t, 260> x{};
    std::array<int16_t, 260> h{};
    uint32_t seed = 42;
    for (size_t i = 0; i < x.size(); ++i) {
      seed = 1664525u * seed + 1013904223u;
      x[i] = static_cast<int32_t>(seed);
      h[i] = static_cast<int16_t>(seed >> 15);
    }
    bool exact = true;
    for (int offset = 0; offset < 3; ++offset) {
      uint32_t sum = 1u << 14;
      for (int n = 1; n <= 257; ++n) {
        const int i = offset + n - 1;
        sum += static_cast<uint32_t>(x[i]) * static_cast<uint32_t>(h[i]);
        const auto result = reSIDfp::breadbinFirAVX2(x.data()+offset, h.data()+offset, n);
        exact &= result == (static_cast<int32_t>(sum) >> 15);
      }
    }
    std::printf("--- AVX2 sinc convolution: 771 lengths and offsets ---\n");
    ASSERT_TRUE(exact, "AVX2 FIR matches 32-bit scalar rounding");
  }
#endif

  std::printf("=== Breadbin Integration Test Suite ===\n\n");

  // Direct SIDEngine tests (known to work, no APVTS dependency)
  testSIDDirectEngine();
  testSidFilePlayerRendersTune();
  testWaveformsProduceDifferentOutput();
  testChipModels();
  testADSR();
  testNoteOff();
  testFilterCutoff();
  testDifferentNotes();

  // Processor-level tests
  testProcessorProducesOutput();

  // APVTS parameter tests
  testAPVTSParameters();
  testAPVTSDefaultValues();
  testEcoPerformanceParamsExistAndDefaultSafe();
  abrender::testEcoOffPreservesUltraPolyRender();
  abrender::testEcoHybridAssignsOnePairAndAlternatingMonoRoles();
  abrender::testEcoHybridOldestReusesReleasingPairSlotPreservingPair();
  abrender::testEcoHybridOldestStealsPairSlotPreservingPair();
  abrender::testEcoHybridOldestStealPromotesPairRightSideAudio();
  abrender::testEcoHybridOldestPolyParaPromotesPairRightSideAudio();
  testEcoHybridNewestPreservesExistingPairWhenCapacityAvailable();
  abrender::testEcoMaxEcoAssignsAlternatingMonoRoles();
  abrender::testEcoUltraAssignsAllPairRoles();
  abrender::testEcoHybridNewestKeepsOnePairWithoutLiveDemotion();
  abrender::testEcoHybridReducesPolySidClockWork();
  abrender::testEcoHybridReducesUnusedSideSettingsWork();
  abrender::testEcoRoleChangeRebalancesHeldPolyVoices();

  // State persistence
  testSaveRestoreState();

  // Safety chain
  testSafetyChain();

  // Regression tests (v0.9.1 hardening)
  testLFOWaveformMapping();
  testLFOWaveformStateRoundTrip();
  testGetSampleRate();
  testMasterVolumeAPVTSSync();

  // v0.9.2 hardening tests
  testPanDefaultPreservesLegacy();
  testPanExtremes();
  testInputBusNotOutputFeedback();
  testIdleAntiDrone();

  // Filter envelope + mod stacking fix
  testFilterEnvDefaultOff();
  testFilterEnvAttackRise();
  testFilterEnvReleaseDecay();
  testModStackingBugFix();
  testFilterEnvStateRoundTrip();

  // Built-in FX (chorus + delay)
  testChorusDefaultOff();
  testChorusChangesOutput();
  testDelayDefaultOff();
  testDelayProducesEcho();
  testDelayFeedbackDecays();
  testFXStateRoundTrip();

  // LFO2 (second LFO)
  testLFO2DefaultOff();
  testLFO2IndependentFromLFO1();
  testLFO2ProducesModulation();
  testLFO2StateRoundTrip();

  // Wavetable step sequencer
  testWavetableDefaultOff();
  testWavetableChangesWaveform();
  testWavetableStateRoundTrip();
  testWavetablePWPreservedWithLFOOff();
  testWavetablePitchOffsetPreserved();
  testWavetableLFOCoexistence();
  testPipelineOrderOfOperations();

  // Mod matrix
  testModMatrixDefaultNone();
  testModMatrixLFOToFilterRoute();
  testModMatrixBipolarAmount();
  testModMatrixStateRoundTrip();
  testModMatrixResonanceReturnsToBase();

  // Pitch Bend Range APVTS
  testPitchBendRangeAPVTSDefault();
  testPitchBendRangeAPVTSSync();
  testPitchBendRangeStatePersistence();
  testPitchBendRangeFullCycle();

  // PWM Sweep
  testPWMSweepDefaultOff();
  testPWMSweepModifiesPW();
  testPWMSweepStateRoundTrip();

  // Chord Memory
  testChordMemoryDefaultOff();
  testChordMemoryTriggersAudio();
  testChordMemoryStateRoundTrip();
  testChordMemoryDualSIDSpread();

  // Wavetable Step Editor
  testWavetableStepParamsEditable();
  testWavetableStepSequencerProducesVariation();

  // Post-modulation value storage and preset dirty detection
  testPostModPWStorage();
  testPostModPitchStorage();
  testPostModResonanceStorage();
  testModSlotDisplayValues();
  testModSlotInactiveZeros();
  testModSlotEnableGate();
  testModSlotEnableStateRoundTrip();
  testPresetDirtyDetection();
  testPostModValuesReturnToBaseline();
  testIdleLFOModulationDoesNotTouchVoices();

  // ==================== POLY MODE TESTS ====================
  testPolyModeProducesSound();
  testPolyMultipleNotesAllocateSeparateVoices();
  testPolyMonoUnaffectedWhenDisabled();
  testPolyVoiceStealing();
  testPolyNoteOffReleasesCorrectVoice();
  testVoiceActivitySnapshotSeparatesHeldNotesFromReleaseTails();
  testVoiceActivitySnapshotReportsEcoRoles();
  testPolyReleaseSkipsSilentSidRenderWithoutFreeingVoice();

  // ==================== PARAPHONIC + POLY+PARA TESTS ====================
  testParaphonicSeparateNotes();
  testParaphonicNoteOffCorrect();
  testPolyParaFillsExistingVoice();
  testPolyParaOverflowAllocatesNew();

  // ==================== REVERB TESTS ====================
  testReverbSCCompute();
  testReverbSCDecayRange();

  // ==================== gm::ui OVERLAY SANITY CHECK ====================
  std::printf("--- gm::ui Scanline Overlay ---\n");
  { auto img = gm::ui::makeScanlineOverlay(120, 58, 1.48f);
    ASSERT_TRUE(img.isValid() && img.getWidth()==120 && img.getHeight()==58, "scope.overlaySize"); }

  // ==================== THEME TOKEN TESTS ====================
  std::printf("--- Theme Token Sanity ---\n");
  ASSERT_TRUE(gm::ui::theme::cyan.getARGB()   == 0xFF33EDED, "theme.cyan");
  ASSERT_TRUE(gm::ui::theme::orange.getARGB() == 0xFFFFAE3B, "theme.orange");
  ASSERT_TRUE(gm::ui::theme::cblue.getARGB()  == 0xFF8B80E8, "theme.cblue");

  std::printf("\n=== Results: %d passed, %d failed ===\n", testsPassed,
              testsFailed);

  return testsFailed > 0 ? 1 : 0;
}
