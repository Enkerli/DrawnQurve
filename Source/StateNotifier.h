#pragma once
// StateNotifier — tells the host when a plugin's state changes outside its parameters (a drawn curve,
// pad labels, a pattern, a preset name), so the host can mark the project changed and save it.
//
// Hosts already know about parameter changes. They don't know about anything else a plugin keeps in
// getStateInformation, so without this a session can be closed without a prompt and lose an edit.
// JUCE carries the notice to each format: VST3 setDirty, CLAP state mark-dirty, AU ClassInfo/PresentPreset
// (Logic doesn't mark the project changed on those, as of Logic 13 and JUCE 9.0.7).
//
// How: twice a second, on the message thread, it reads the plugin's state the way a host does, drops the
// parameters (APVTS PARAM elements) and any properties named in `ignore` (values that move while it plays:
// counters, the transport), and compares what is left with the last time. On a change it calls
// updateHostDisplay (nonParameterStateChanged). Call restored() from setStateInformation, so loading a
// session or preset is taken as the new starting point rather than as an edit.
//
// Use: a member declared LAST in the processor (so it stops before the rest is destroyed):
//     enkerli::StateNotifier stateNotifier { *this };                     // or { *this, { "bpm", "playing" } }
// and in setStateInformation:  stateNotifier.restored();
//
// State that is not XML (a JSON string, say) is compared whole. A plugin that knows exactly when its
// state changes can call updateHostDisplay itself instead (Flue, the page-driven plugins).
//
// (Shared from enkerli-juce/src/StateNotifier.h; Vane and DrawnQurve carry a copy.)

#include <juce_audio_processors/juce_audio_processors.h>

namespace enkerli
{
class StateNotifier : private juce::Timer
{
public:
    explicit StateNotifier (juce::AudioProcessor& p, juce::StringArray ignoredProperties = {}, int intervalMs = 500)
        : processor (p), ignore (std::move (ignoredProperties))
    {
        startTimer (intervalMs);
    }

    ~StateNotifier() override { stopTimer(); }

    /** The state was just loaded (setStateInformation): take it as the starting point, not as an edit. */
    void restored() noexcept { rebase.store (true); }

private:
    void timerCallback() override
    {
        const auto now = fingerprint();
        if (rebase.exchange (false) || ! known)
        {
            last = now;
            known = true;
            return;
        }
        if (now != last)
        {
            last = now;
            processor.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
        }
    }

    juce::int64 fingerprint()
    {
        juce::MemoryBlock block;
        processor.getStateInformation (block);
        if (auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize()))
        {
            strip (*xml);
            return xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()).hashCode64();
        }
        return juce::String::fromUTF8 (static_cast<const char*> (block.getData()), (int) block.getSize()).hashCode64();
    }

    void strip (juce::XmlElement& e) const
    {
        for (const auto& name : ignore)
            e.removeAttribute (name);
        for (auto* child = e.getFirstChildElement(); child != nullptr;)
        {
            auto* next = child->getNextElement();
            if (child->hasTagName ("PARAM"))
                e.removeChildElement (child, true);
            else
                strip (*child);
            child = next;
        }
    }

    juce::AudioProcessor& processor;
    const juce::StringArray ignore;
    juce::int64 last = 0;
    bool known = false;
    std::atomic<bool> rebase { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StateNotifier)
};
} // namespace enkerli
