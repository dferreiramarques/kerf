#pragma once

// What Resona listens to: one input from Kerf's InputHub (the system's microphones, Kerf's own USB
// audio reader, or the pretend inputs of the tests), chosen and reopened the way Kerf's Record page
// does it (RecordSession), with one channel or a pair mixed to mono. The UI thread calls update()
// once a frame; it reads what has arrived, mixes it to mono, resamples it linearly to the engine's
// rate and writes it into a SampleFifo that the audio callback reads.
//
// No input (nothing plugged in, or it failed): present() is false and the engine listens to its
// internal seed instead.

#include <string>
#include <vector>

#include "audio_input.h"
#include "recorder.h"
#include "resona/sample_fifo.h"

namespace kerf::resona::app
{
    class Listener
    {
    public:
        static constexpr double kRefreshSeconds = 1.5;     // the list of inputs is looked at again this often
        static constexpr double kQuietSeconds = 1.5;

        explicit Listener (SampleFifo& fifo) : fifo_ (fifo) {}

        void attach (kerf::ui::InputHub* hub) noexcept { hub_ = hub; }
        bool available() const noexcept { return hub_ != nullptr && ! hub_->empty(); }

        // Opens the input named `preferredId` (else the first) with the channels named `preferredChannels`.
        void begin (const std::string& preferredId, const std::string& preferredChannels, double engineRate);
        void end();

        // Once a frame (UI thread).
        void update (double seconds);

        void chooseSource (int delta);
        void chooseChannels (int delta);
        void reopen();

        // ---- what the screen and the engine are told
        bool present() const noexcept;                      // a stream is running: the engine listens to it
        std::string sourceId() const;
        std::string sourceName() const;
        std::string channelsLabel() const;
        const std::string& chosenChannels() const noexcept { return lastChoiceLabel_; }
        int sourceCount() const noexcept { return (int) sources_.size(); }
        std::string statusText() const;
        const kerf::ui::InputStatus& input() const noexcept { return status_; }
        float level() const noexcept { return level_; }     // 0..1, peak of the last frame (mono, before the node's gain)

    private:
        void refreshSources (bool allowOpen);
        void openIndex (int index);
        void configureStream();
        void pull();
        void push (const float* mono, int n);

        kerf::ui::InputHub* hub_ = nullptr;
        SampleFifo& fifo_;
        double engineRate_ = 48000.0;
        bool active_ = false;

        std::vector<kerf::ui::InputSource> sources_;
        int sourceIndex_ = -1;
        std::string wantedId_;
        bool wentAway_ = false;
        std::vector<kerf::ui::ChannelChoice> choices_;
        int choiceIndex_ = 0;
        std::string lastChoiceLabel_;
        kerf::ui::InputStatus status_;
        int channels_ = 0, rate_ = 0;                       // of the stream, once configured

        std::vector<float> frames_, mono_, out_;
        double phase_ = 0.0;                                // resampler: position between prev_ and the next sample
        float prev_ = 0.0f;
        uint64_t framesSeen_ = 0;
        double sinceStart_ = 0.0, sinceRefresh_ = 0.0;
        float level_ = 0.0f;
    };
}
