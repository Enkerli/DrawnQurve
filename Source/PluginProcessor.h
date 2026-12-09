#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Forward declaration — MidiOutput lives in juce_audio_devices which is not
// directly included by PluginProcessor.h, but is available at link time via
// juce_audio_utils.  A forward decl is sufficient for pointer members.
namespace juce { class MidiOutput; }
#include "Engine/GestureEngine.hpp"
#include "Engine/GestureCaptureSession.hpp"
#include "StateNotifier.h"

/**
 * @file PluginProcessor.h
 *
 * DrawnCurveProcessor — JUCE AudioProcessor for the DrawnCurve AUv3 plugin.
 *
 * Role
 * ────
 * Pure MIDI effect (no audio I/O).  Owns the GestureEngine and
 * GestureCaptureSession; bridges between the JUCE host API, the APVTS
 * parameter system, and the real-time engine.
 *
 * Multi-lane architecture
 * ───────────────────────
 * Up to kMaxLanes = 3 lanes play simultaneously.  Each lane has its own:
 *   - Curve snapshot (recorded gesture)
 *   - MIDI routing (message type, CC#, channel)
 *   - Shaping (smooth, min/max output range)
 *   - Scale (mode, root, custom mask) — used in Note mode
 *   - Enabled/mute state
 *
 * Shared across lanes: playback direction, speed/sync, grid density.
 *
 * Parameter naming convention
 * ───────────────────────────
 * Per-lane parameters use prefix "lN_" where N is the zero-based lane index:
 *   l0_msgType, l0_ccNumber, l0_smooth, …
 *   l1_msgType, l1_ccNumber, l1_smooth, …
 *   l2_msgType, …
 *
 * Use the static helper laneParam(lane, base) to build parameter IDs.
 *
 * Threading model
 * ───────────────
 * Three threads interact with the processor:
 *   1. UI / message thread  — editor calls begin/addCapturePoint/finalizeCapture
 *      / setPlaying / clearSnapshot(lane) / clearAllSnapshots.
 *   2. Audio thread  — host calls processBlock() each buffer period.
 *   3. HiRes timer thread  — fallback when audio graph is not connected.
 *
 * _engineLock (SpinLock) ensures only one of {audio, timer} drives the engine.
 */

// ---------------------------------------------------------------------------
/// Build a per-lane APVTS parameter ID.  Examples:
///   laneParam(0, "ccNumber") → "l0_ccNumber"
///   laneParam(2, "smooth")   → "l2_smooth"
inline juce::String laneParam (int lane, const juce::String& base)
{
    return "l" + juce::String (lane) + "_" + base;
}

// ---------------------------------------------------------------------------
// ParamID — stable string IDs for all APVTS parameters.
// Shared params use these directly; per-lane params via laneParam(lane, base).
// These must never change once shipped — they are part of the preset ABI.
// ---------------------------------------------------------------------------
namespace ParamID
{
    // Shared / global
    inline const juce::String playbackSpeed     { "playbackSpeed"     };
    inline const juce::String syncEnabled       { "syncEnabled"       };
    inline const juce::String syncBeats         { "syncBeats"         };
    inline const juce::String playbackDirection { "playbackDirection" };

    // Per-lane bases — always used via laneParam(lane, base)
    inline const juce::String msgType      { "msgType"      };
    inline const juce::String ccNumber     { "ccNumber"     };
    inline const juce::String midiChannel  { "midiChannel"  };
    inline const juce::String smoothing    { "smoothing"    };
    inline const juce::String minOutput    { "minOutput"    };
    inline const juce::String maxOutput    { "maxOutput"    };
    inline const juce::String noteVelocity { "noteVelocity" };
    inline const juce::String loopMode    { "loopMode"    };   ///< 0 = Loop, 1 = One-Shot
    inline const juce::String phaseOffset { "phaseOffset" };   ///< Curve lookup start [0, 100]
    inline const juce::String scaleMode    { "scaleMode"    };
    inline const juce::String scaleRoot    { "scaleRoot"    };
    inline const juce::String scaleMask    { "scaleMask"    };
    inline const juce::String laneEnabled  { "enabled"      };

    // Per-lane quantization — always via laneParam(lane, base).
    inline const juce::String xQuantize   { "xQuantize"    };  ///< Snap playhead to X-grid tick boundaries (S&H in time)
    inline const juce::String yQuantize   { "yQuantize"    };  ///< Snap output to nearest Y-grid tick level
    inline const juce::String legatoMode  { "legatoMode"   };  ///< Note On before Note Off (legato tie; Note mode only)

    // Per-lane grid density — always via laneParam(lane, base)
    inline const juce::String xDivisions  { "xDivisions"   };  ///< Number of X-grid tick columns (2–32), per lane
    inline const juce::String yDivisions  { "yDivisions"   };  ///< Number of Y-grid tick rows (2–24), per lane

#if defined(DC_HAVE_PER_LANE_PLAYBACK_PARAMS)
    // Per-lane playback overrides — always via laneParam(lane, base).
    /// false → use global speed + direction; true → use lane-specific values below.
    inline const juce::String useGlobalPlayback { "useGlobalPlayback" };
    /// Lane-specific speed multiplier (0.25 – 4×).  Ignored when useGlobalPlayback = true.
    inline const juce::String laneSpeedMul      { "laneSpeedMul"      };
    /// Lane-specific direction (0=Forward, 1=Reverse, 2=Ping-Pong).  Ignored when useGlobalPlayback = true.
    inline const juce::String laneDirection     { "laneDirection"     };
    /// Sync-group ID 0–4 (0 = free-running, 1–4 = phase-lock group).  Ignored when useGlobalPlayback = true.
    inline const juce::String laneSyncGroup     { "laneSyncGroup"     };
#endif
}

// ---------------------------------------------------------------------------
class DrawnCurveProcessor : public juce::AudioProcessor,
                             private juce::HighResolutionTimer
{
public:
    DrawnCurveProcessor();
    ~DrawnCurveProcessor() override;

    // ── AudioProcessor identity ───────────────────────────────────────────────
    const juce::String getName() const override { return "DrawnQurve"; }

    // acceptsMidi = true so incoming MIDI CC messages can trigger Teach/Learn.
    bool acceptsMidi()  const override { return true;  }
    bool producesMidi() const override { return true;  }
    bool isMidiEffect() const override { return true;  }

    double getTailLengthSeconds() const override { return 0.0; }

    // ── Programs (not used) ───────────────────────────────────────────────────
    int  getNumPrograms()                             override { return 1; }
    int  getCurrentProgram()                          override { return 0; }
    void setCurrentProgram (int)                      override {}
    const juce::String getProgramName (int)           override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    // ── Lifecycle ─────────────────────────────────────────────────────────────
    void prepareToPlay  (double sampleRate, int samplesPerBlock) override;
    void releaseResources()                                      override;
    void processBlock   (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;   // expose double-buffer overload; avoids -Woverloaded-virtual

    // ── Editor ───────────────────────────────────────────────────────────────
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    // ── State ─────────────────────────────────────────────────────────────────
    void getStateInformation (juce::MemoryBlock& destData)       override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    /// How many lanes are currently active / visible (1..kMaxLanes).
    /// Persisted in state; defaults to 1 so new instances start with a single lane.
    int activeLaneCount { 1 };

    /// How many qurves each lane exposes (1..kMaxQurves).  Note lanes may hold
    /// several; CC/PB/AT lanes stay at 1 by policy (the UI offers '+' only on
    /// Note lanes, and the engine is only fed qurve 0 for non-Note types).
    /// Persisted in state; defaults to 1 per lane.
    std::array<int, kMaxLanes> activeQurveCounts {};   // zero-init; ctor sets 1s

    /// Current qurve count for a lane (1..kMaxQurves).
    int  qurveCount (int lane) const noexcept
    {
        return (lane >= 0 && lane < kMaxLanes)
             ? std::max (1, activeQurveCounts[static_cast<size_t> (lane)]) : 1;
    }
    /// Grow a lane's qurve list by one empty slot.  Returns the new qurve's
    /// index, or -1 when the lane is already at kMaxQurves.
    int  addQurve (int lane);
    /// Remove one qurve, shifting higher qurves down (mirrors deleteLane).
    /// Removing the last remaining qurve just clears it.  UI thread only.
    void removeQurve (int lane, int qurve);
    /// Clear one qurve's curve without removing its slot.
    void clearQurve (int lane, int qurve);

    // ── Parameters ────────────────────────────────────────────────────────────
    /// Public so the editor can add listeners and read raw values directly.
    juce::AudioProcessorValueTreeState apvts;

    /// Builds the full parameter layout used to construct apvts.
    static juce::AudioProcessorValueTreeState::ParameterLayout createParams();

    // ── Gesture capture API (UI thread) ──────────────────────────────────────
    /// Signal the start of a drawing gesture on the given lane/qurve.
    void beginCapture (int lane = 0, int qurve = 0);

    /// Append a normalised point to the ongoing gesture.
    void addCapturePoint (double t, float x, float y, float pressure = 1.0f);

    /// Finalise the capture: bake current APVTS param values into a LaneSnapshot
    /// and load it into the engine for the given lane/qurve.
    void finalizeCapture (int lane = 0, int qurve = 0);

    /// Re-bake params (type, CC#, channel, range, smoothing, velocity) into the
    /// existing snapshot table without requiring a redraw.  No-op if no curve exists.
    void updateLaneSnapshot (int lane);

    /// Rewind the one-shot playhead to the start (clears the -1 sentinel).
    /// Call after toggling loopMode to one-shot so the lane triggers from the
    /// beginning of the curve, not from wherever it currently is.
    void resetLanePlayhead (int lane);

    /// Install a curve directly from a float array (called by the WebView bridge).
    /// Reads current APVTS values for CC#, channel, smoothing, etc.
    void setSnapshotFromArray (int lane, int qurve, const float* data, int size);
    void setSnapshotFromArray (int lane, const float* data, int size)
    {
        setSnapshotFromArray (lane, 0, data, size);
    }

    /// Clear the curve for one lane and stop it from playing.
    void clearSnapshot (int lane);

    /// Clear all lane curves and stop playback entirely.
    void clearAllSnapshots();

    // ── Playback control (UI thread) ─────────────────────────────────────────
    void  setPlaying (bool on);
    bool  isPlaying()  const noexcept;

    /// Pause / resume an individual lane.  Other lanes are unaffected.
    /// A Note Off is queued immediately when pausing.
    void setLanePaused (int lane, bool paused);
    bool getLanePaused (int lane) const noexcept;

    // ── Query API (any thread) ────────────────────────────────────────────────
    /// true if the given lane/qurve has a valid recorded curve.
    bool  hasCurve (int lane = 0, int qurve = 0) const noexcept;
    /// true if ANY lane has a valid curve (used by the fallback timer).
    bool  anyLaneHasCurve()           const noexcept;

    /// Approximate playhead phase [0, 1] — shared across all lanes.
    float currentPhase()            const noexcept;
    float currentPhaseForLane (int lane) const noexcept;
    float currentPhaseForQurve (int lane, int qurve) const noexcept;

    /// Last MIDI value emitted on this lane (-1 = nothing sent yet).
    /// Used by the cursor readout in CurveDisplay; updated by the render thread.
    int   currentSentValueForLane (int lane) const noexcept;
    int   currentSentValueForQurve (int lane, int qurve) const noexcept;

    /// Copy of the 256-sample lookup table for the given lane/qurve (zero-filled if empty).
    std::array<float, 256> getCurveTable (int lane = 0, int qurve = 0) const noexcept;

    /// Original recorded gesture duration for the given lane/qurve (0 if no curve).
    float curveDuration (int lane = 0, int qurve = 0) const noexcept;

    /// Last computed speed ratio (manual or host-synced).
    float getEffectiveSpeedRatio() const noexcept
    {
        return _effectiveSpeedRatio.load (std::memory_order_relaxed);
    }

    /// Build a ScaleConfig from the current APVTS state for the given lane.
    ScaleConfig getScaleConfig (int lane = 0) const noexcept;

    /// Re-read scale params for one lane and push to the engine.
    void updateEngineScale (int lane);

    /// Re-read scale params for ALL lanes and push to the engine.
    void updateAllLaneScales();

    // ── Teach / Learn (CC target lanes only) ─────────────────────────────────
    /// Enter learn mode for the given lane.  Next incoming CC message sets its CC#.
    void beginTeach  (int lane);
    /// Cancel learn mode (no-op if not active).
    void cancelTeach ();
    /// true if the given lane is currently waiting for a CC message.
    bool isTeachPending (int lane) const noexcept;

    // ── Lane phase sync ───────────────────────────────────────────────────────
    /// Lock all looping lanes to a shared phase so their playheads advance
    /// at the same rate.  One-shot lanes are unaffected.
    void setLanesSynced (bool synced);
    bool getLanesSynced () const noexcept;

    // ── Playback control ──────────────────────────────────────────────────────
    /// Restart all lane playheads simultaneously from their phaseOffset start
    /// positions, preserving the current direction and playing state.
    /// Call from the UI thread (via button click) to re-synchronise drifted lanes.
    void restartAllLanes();

    /// Remove lane 'lane', shifting all higher-numbered lanes down by one.
    /// APVTS parameters and curve snapshots are shifted with the lanes.
    /// No-op if activeLaneCount <= 1 or lane is out of range.
    /// Call from the UI thread only.
    void deleteLane (int lane);

    // ── MIDI Panic ────────────────────────────────────────────────────────────
    /// Schedule an All Notes Off + brute-force Note Off sweep on all channels.
    /// Safe to call from any thread; executes on the next processBlock.
    void sendPanic();

    // ── MIDI recording bridge ─────────────────────────────────────────────────
    /// One captured incoming MIDI message.
    struct MidiCapEvent { int lane; uint8_t status, d1, d2; int64_t ms; };

    /// Arm a lane for MIDI input capture.  The audio thread will copy every
    /// incoming MIDI message that arrives while this is set into the capture
    /// buffer, for the timer to drain and forward to JS as "midiIn" events.
    /// Pass lane = -1 to stop recording on all lanes (same as stopRecord).
    void beginRecord (int lane);

    /// Disarm MIDI recording.
    void stopRecord ();

    /// Drain and return all buffered capture events; clears the internal buffer.
    /// Call from the message/timer thread only.
    juce::Array<MidiCapEvent> drainMidiCapture();

    // ── Standalone Teach/Learn helper ────────────────────────────────────────────
    /// Called by the TeachMidiCallback adapter in StandaloneApp.cpp when MIDI
    /// arrives without an audio device driving processBlock.
    void handleTeachMidi (const juce::MidiMessage& msg);

    // ── Standalone MIDI output ─────────────────────────────────────────────────
    /// Set the virtual MIDI source port (always-on; other apps see "DrawnQurve").
    void setVirtualMidiOutput (juce::MidiOutput* output) noexcept;
    /// Set an additional direct-target output (user-selected device).
    void setDirectMidiOutput (juce::MidiOutput* output) noexcept;
    /// Returns the currently configured direct output (may be nullptr).
    juce::MidiOutput* getDirectMidiOutput() const noexcept;

private:
    // ── Engine ────────────────────────────────────────────────────────────────
    GestureEngine         _engine;
    GestureCaptureSession _capture;

    /// UI-thread ownership of per-(lane,qurve) snapshots (checked for hasCurve).
    static constexpr int qslot (int lane, int qurve) noexcept { return lane * kMaxQurves + qurve; }
    std::array<const LaneSnapshot*, kMaxLanes * kMaxQurves> _qurveSnaps;

    // ── Teach / Learn ─────────────────────────────────────────────────────────
    /// Lane index currently waiting for a CC learn message (-1 = none).
    std::atomic<int> _teachPendingLane { -1 };

    // ── MIDI recording capture ────────────────────────────────────────────────
    /// Lane index currently being recorded (-1 = not recording).
    std::atomic<int>     _recordArmedLane  { -1 };
    /// Wall-clock time (ms, hi-res) when beginRecord() was last called.
    /// The audio thread subtracts this from the current time to produce the
    /// per-event ms offset sent to JS, giving accurate note timestamps even
    /// when the 30 Hz drain timer fires late or in bursts.
    std::atomic<int64_t> _recStartTimeMs   { 0 };
    /// Capture FIFO; written by audio thread under _midiCaptureLock, drained
    /// by the WebCurveEditor timer (message thread) via drainMidiCapture().
    juce::Array<MidiCapEvent> _midiCaptureBuf;
    juce::SpinLock             _midiCaptureLock;

    /// Set by sendPanic(); cleared after the panic sweep fires in processBlock.
    std::atomic<bool> _panicNeeded { false };

    /// Virtual MIDI source port — always-on in standalone (not owned; set by the editor).
    std::atomic<juce::MidiOutput*> _virtualMidiOut { nullptr };
    /// Optional direct-target MIDI output (not owned; set by the editor).
    std::atomic<juce::MidiOutput*> _directMidiOut { nullptr };

    // ── Fallback HiRes timer ──────────────────────────────────────────────────
    static constexpr int      kTimerIntervalMs      = 10;
    static constexpr int64_t  kAudioThreadTimeoutMs = 50;

    juce::SpinLock       _engineLock;
    juce::MidiBuffer     _pendingMidi;
    juce::SpinLock       _pendingMidiLock;
    std::atomic<int64_t> _lastProcessBlockMs  { 0 };
    double               _timerSampleRate     { 44100.0 };

    // ── Host-sync atomics ─────────────────────────────────────────────────────
    std::atomic<bool>  _hostWasPlaying        { false };
    std::atomic<float> _effectiveSpeedRatio   { 1.0f  };
    /// Set by the UI when user manually pauses while in sync mode.
    /// Prevents host play-state transitions from overriding the user's pause.
    /// Cleared automatically when the host transitions from stopped → playing
    /// (i.e. the user re-presses play in the DAW, so the plugin resumes).
    std::atomic<bool>  _userManualPauseInSync { false };

    void hiResTimerCallback() override;

    // Last, so it stops first: tells the host when state outside the parameters changes.
    enkerli::StateNotifier stateNotifier { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrawnCurveProcessor)
};
