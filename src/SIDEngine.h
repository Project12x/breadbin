#pragma once

#include <array>
#include <cstdint>
#include <memory>

// Forward declare reSIDfp class
namespace reSIDfp {
class SID;
}

class SIDEngine {
public:
  enum class ChipModel {
    MOS6581,    // 0: Standard early 6581
    MOS6581R2,  // 1: Early revision, bright, weak combined waveforms
    MOS6581R3,  // 2: Most common 6581, slightly dark
    MOS6581R4,  // 3: Late revision, bright filter, strong combined waveforms
    MOS8580,    // 4: Standard 8580, clean
    MOS8580R5,  // 5: Late 8580, darker, stronger combined waveforms
    CSG9580,    // 6: Final production run, bright and clean
    MOS8580D    // 7: Digiboost era, mellow
  };
  enum class ClockMode { PAL, NTSC };
  enum class Waveform {
    Triangle = 0x10,
    Sawtooth = 0x20,
    Pulse = 0x40,
    Noise = 0x80
  };

  SIDEngine();
  ~SIDEngine();

  void prepare(double sampleRate);
  void setChipModel(ChipModel model);
  void setClockMode(ClockMode mode);
  ClockMode getClockMode() const { return currentClockMode; }
  // Generate one sample at host sample rate (handles internal clock/resample)
  float clock();

  struct PerfCounters {
    uint64_t setFrequencyCalls = 0;
    uint64_t setFrequencySame = 0;
    uint64_t setPulseWidthCalls = 0;
    uint64_t setPulseWidthSame = 0;
    uint64_t setFilterCutoffCalls = 0;
    uint64_t setFilterCutoffSame = 0;
    uint64_t setFilterResonanceCalls = 0;
    uint64_t setFilterResonanceSame = 0;
    uint64_t setFilterModeCalls = 0;
    uint64_t setFilterModeSame = 0;
    uint64_t setFilterVoicesCalls = 0;
    uint64_t setFilterVoicesSame = 0;
    uint64_t writeRegisterCalls = 0;
    uint64_t writeRegisterSame = 0;
  };

  void setPerfCountersEnabled(bool enabled) noexcept {
    perfCountersEnabled = enabled;
  }
  void resetPerfCounters() noexcept { perfCounters = {}; }
  PerfCounters getPerfCounters() const noexcept { return perfCounters; }

  // Voice control (0-2)
  void noteOn(int voice, int midiNote, int velocity);
  void noteOn(int voice, int midiNote, int velocity, float detuneCents);
  void noteOff(int voice);
  void setFrequency(int voice,
                    double hz); // For portamento - no envelope retrigger

  // Per-voice parameters
  void setWaveform(int voice, Waveform waveform);
  void setPulseWidth(int voice, int pw);   // 0-4095
  void setAttack(int voice, int attack);   // 0-15
  void setDecay(int voice, int decay);     // 0-15
  void setSustain(int voice, int sustain); // 0-15
  void setRelease(int voice, int release); // 0-15

  // Voice modulation
  void setRingMod(int voice, bool enabled); // Ring mod with voice N-1
  void setSync(int voice, bool enabled);    // Hard sync with voice N-1

  // Filter parameters
  void setFilterCutoff(int cutoff);       // 0-2047
  void setFilterResonance(int resonance); // 0-15
  void setFilterMode(bool lowpass, bool bandpass, bool highpass);
  void setFilterVoices(bool v1, bool v2, bool v3);

  // Master volume
  void setVolume(int volume); // 0-15

  // External audio input (routes through filter)
  void setExternalInput(float sample); // -1.0 to +1.0

  // Write 4-bit volume to $D418, preserving filter mode bits.
  // Used for digi sample playback. Call before clock() each sample.
  // Audio-thread snapshot of the three gate bits, independent of release tails.
  int gateBits() const noexcept {
    return voicesMuted ? 0 : (int(voiceCache[0].gateOn) |
        (int(voiceCache[1].gateOn) << 1) | (int(voiceCache[2].gateOn) << 2));
  }

  void writeVolumeRegister(uint8_t vol4bit);

  // Silence all voice oscillators via test bit (bit 3 of control register).
  // Used during digi playback to prevent voice output from mixing with the
  // $D418 volume DAC signal. Call unmuteVoices() to restore normal operation.
  void muteVoices();
  void unmuteVoices();

  // Clear wrapper-side buffers after a long silent skip. This does not reset
  // reSIDfp oscillator/filter state, so the next note keeps normal chip state.
  void resetRuntimeSilenceState();

private:
  std::unique_ptr<reSIDfp::SID> sid;

  double hostSampleRate = 44100.0;
  static constexpr double SID_CLOCK_PAL = 985248.0;
  static constexpr double SID_CLOCK_NTSC = 1022727.0;
  ClockMode currentClockMode = ClockMode::PAL;

  // Resampling state
  double clockAccumulator = 0.0;
  double clockRatio = 1.0;

  // Sample output buffer (reSIDfp doesn't produce 1 sample per call)
  float sampleBuffer[8] = {};
  int sampleBufferPos = 0;
  int sampleBufferSize = 0;

  // DC offset removal (3-layer approach for SID's notorious DC problems):
  // 1. Idle offset calibration — measured at prepare(), subtracted from every sample
  // 2. Adaptive DC estimator — fast response to large steps, slow for residual
  // 3. Safety HPF in PluginProcessor catches any remaining drift
  float idleOffset = 0.0f;       // Measured resting DC level of the SID
  float dcEstimate = 0.0f;       // Running DC estimate (leaky integrator)
  float dcAlphaSlow = 0.0001f;   // ~10ms tracking for steady-state drift
  float dcAlphaFast = 0.002f;    // ~0.5ms tracking for large DC steps
  float dcStepThreshold = 0.002f; // Threshold to trigger fast tracking
  int dcFastSamplesLeft = 0;     // Samples remaining in forced fast-track mode

  // Voice state cache
  struct VoiceCache {
    uint8_t waveform = 0x10; // Triangle default
    uint16_t pulseWidth = 2048;
    uint8_t attack = 0;
    uint8_t decay = 0;
    uint8_t sustain = 15;
    uint8_t release = 0;
    bool gateOn = false;
    bool ringMod = false; // Ring modulation with voice N-1
    bool sync = false;    // Hard sync with voice N-1
  };
  std::array<VoiceCache, 3> voiceCache;

  // Filter state cache
  uint16_t filterCutoff = 1024;
  uint8_t filterResonance = 0;
  uint8_t filterMode =
      0x10; // Default lowpass so filtered voices produce output
  uint8_t filterVoiceMask = 0;
  uint8_t masterVolume = 15;
  bool voicesMuted = false; // True when digi mute is active
  bool perfCountersEnabled = false;
  PerfCounters perfCounters;
  std::array<uint16_t, 3> frequencyRegs{};
  std::array<uint8_t, 32> registerCache{};

  void writeRegister(uint8_t reg, uint8_t value);
  void updateVoiceRegisters(int voice);
  void updateFilterRegisters();
  void applyChipProfile(ChipModel model);
  uint16_t midiNoteToFrequency(int midiNote);
  double getClockHz() const;

  // Non-copyable
  SIDEngine(const SIDEngine &) = delete;
  SIDEngine &operator=(const SIDEngine &) = delete;
};
