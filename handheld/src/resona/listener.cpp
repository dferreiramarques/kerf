#include "resona/listener.h"

#include <algorithm>
#include <cmath>

namespace kerf::resona::app
{
    using kerf::ui::InputState;

    namespace
    {
        // More than this waiting in the FIFO means the input's clock runs faster than the sound
        // card's (or the audio has stopped): what comes is dropped until the reader catches up.
        constexpr int kMaxQueued = 12000;
    }

    void Listener::begin (const std::string& preferredId, const std::string& preferredChannels, double engineRate)
    {
        end();
        active_ = true;
        engineRate_ = engineRate;
        wantedId_ = preferredId;
        lastChoiceLabel_ = preferredChannels;
        refreshSources (true);
    }

    void Listener::end()
    {
        if (hub_ != nullptr && active_)
            hub_->close();
        active_ = false;
        sources_.clear();
        sourceIndex_ = -1;
        choices_.clear();
        choiceIndex_ = 0;
        status_ = {};
        channels_ = rate_ = 0;
        framesSeen_ = 0;
        level_ = 0.0f;
    }

    void Listener::update (double seconds)
    {
        if (! active_ || hub_ == nullptr)
            return;

        const double dt = std::max (seconds, 0.0);
        hub_->poll (dt);
        sinceStart_ += dt;
        status_ = hub_->status();
        configureStream();
        level_ = 0.0f;
        if (status_.state == InputState::running || status_.state == InputState::ended)
            pull();

        sinceRefresh_ += dt;
        if (sinceRefresh_ >= kRefreshSeconds)
        {
            sinceRefresh_ = 0.0;
            refreshSources (true);
        }
    }

    // ------------------------------------------------------------------------- the inputs

    void Listener::refreshSources (bool allowOpen)
    {
        if (hub_ == nullptr)
        {
            sources_.clear();
            sourceIndex_ = -1;
            return;
        }

        sources_ = hub_->sources();
        int wantedAt = -1;
        for (size_t i = 0; i < sources_.size(); ++i)
            if (! wantedId_.empty() && sources_[i].id == wantedId_)
                wantedAt = (int) i;

        if (hub_->isOpen())
        {
            sourceIndex_ = -1;
            for (size_t i = 0; i < sources_.size(); ++i)
                if (sources_[i].id == hub_->current().id)
                    sourceIndex_ = (int) i;

            // As on Kerf's Record page: an input that stopped is opened again once it was unplugged and is back.
            const InputState s = hub_->state();
            if (s == InputState::ended || s == InputState::failed)
            {
                if (wantedAt < 0)
                    wentAway_ = true;
                else if (wentAway_ && allowOpen)
                    openIndex (wantedAt);
            }
        }
        else if (allowOpen && ! sources_.empty())
        {
            openIndex (wantedAt >= 0 ? wantedAt : 0);
        }
        else
        {
            sourceIndex_ = -1;
        }
    }

    void Listener::openIndex (int index)
    {
        if (hub_ == nullptr || index < 0 || index >= (int) sources_.size())
            return;

        sourceIndex_ = index;
        wantedId_ = sources_[(size_t) index].id;
        choices_.clear();
        choiceIndex_ = 0;
        channels_ = rate_ = 0;
        framesSeen_ = 0;
        sinceStart_ = 0.0;
        wentAway_ = false;
        phase_ = 0.0;
        prev_ = 0.0f;
        hub_->open (sources_[(size_t) index]);
        status_ = hub_->status();
        configureStream();
    }

    void Listener::configureStream()
    {
        if (status_.state != InputState::running || channels_ > 0 || status_.channels <= 0 || status_.sampleRate <= 0)
            return;

        channels_ = status_.channels;
        rate_ = status_.sampleRate;
        // Resona listens to one channel: the Record page's pairs ("1+2") become their mix ("mix 1+2").
        choices_.clear();
        for (auto c : kerf::ui::channelChoices (channels_))
        {
            if (c.right >= 0)
            {
                c.mix = true;
                c.label = "mix " + std::to_string (c.left + 1) + "+" + std::to_string (c.right + 1);
            }
            else
            {
                c.label = std::to_string (c.left + 1);
            }
            if (std::none_of (choices_.begin(), choices_.end(), [&] (const kerf::ui::ChannelChoice& o) { return o == c; }))
                choices_.push_back (c);
        }
        choiceIndex_ = 0;

        for (size_t i = 0; i < choices_.size(); ++i)
            if (! lastChoiceLabel_.empty() && choices_[i].label == lastChoiceLabel_)
                choiceIndex_ = (int) i;
    }

    void Listener::pull()
    {
        if (channels_ <= 0 || choices_.empty())
            return;

        const int capacity = std::max (256, rate_ / 20);
        frames_.resize ((size_t) capacity * (size_t) channels_);
        mono_.resize ((size_t) capacity);
        const auto& c = choices_[(size_t) choiceIndex_];
        const int a = std::clamp (c.left, 0, channels_ - 1);
        const int b = c.right >= 0 ? std::clamp (c.right, 0, channels_ - 1) : -1;

        for (int guard = 0; guard < 64; ++guard)
        {
            const int n = hub_->read (frames_.data(), capacity);
            if (n <= 0)
                break;
            framesSeen_ += (uint64_t) n;
            for (int i = 0; i < n; ++i)
            {
                const float* f = &frames_[(size_t) i * (size_t) channels_];
                const float x = b >= 0 ? 0.5f * (f[a] + f[b]) : f[a];
                mono_[(size_t) i] = x;
                level_ = std::max (level_, std::fabs (x));
            }
            push (mono_.data(), n);
        }
    }

    void Listener::push (const float* x, int n)
    {
        const double step = (double) rate_ / engineRate_;
        out_.clear();
        for (int i = 0; i < n; ++i)
        {
            const float cur = x[i];
            while (phase_ < 1.0)
            {
                out_.push_back (prev_ + (cur - prev_) * (float) phase_);
                phase_ += step;
            }
            phase_ -= 1.0;
            prev_ = cur;
        }
        if (fifo_.available() < kMaxQueued)
            fifo_.write (out_.data(), (int) out_.size());
    }

    void Listener::chooseSource (int delta)
    {
        if (! active_ || sources_.empty() || delta == 0)
            return;
        const int n = (int) sources_.size();
        openIndex (sourceIndex_ < 0 ? (delta > 0 ? 0 : n - 1) : ((sourceIndex_ + delta) % n + n) % n);
    }

    void Listener::chooseChannels (int delta)
    {
        if (! active_ || choices_.empty() || delta == 0)
            return;
        const int n = (int) choices_.size();
        choiceIndex_ = ((choiceIndex_ + delta) % n + n) % n;
        lastChoiceLabel_ = choices_[(size_t) choiceIndex_].label;
    }

    void Listener::reopen()
    {
        if (! active_)
            return;
        refreshSources (false);
        for (size_t i = 0; i < sources_.size(); ++i)
            if (sources_[i].id == wantedId_)
            {
                openIndex ((int) i);
                return;
            }
        if (! sources_.empty())
            openIndex (0);
    }

    // ------------------------------------------------------------------------- the words

    bool Listener::present() const noexcept
    {
        return active_ && status_.state == InputState::running && channels_ > 0;
    }

    std::string Listener::sourceId() const
    {
        if (sourceIndex_ >= 0 && sourceIndex_ < (int) sources_.size())
            return sources_[(size_t) sourceIndex_].id;
        return wantedId_;
    }

    std::string Listener::sourceName() const
    {
        if (sourceIndex_ >= 0 && sourceIndex_ < (int) sources_.size())
            return sources_[(size_t) sourceIndex_].name;
        if (hub_ != nullptr && hub_->isOpen())
            return hub_->current().name;
        return {};
    }

    std::string Listener::channelsLabel() const
    {
        if (choices_.empty())
            return {};
        return choices_[(size_t) choiceIndex_].label;
    }

    std::string Listener::statusText() const
    {
        if (hub_ == nullptr || (sources_.empty() && ! hub_->isOpen()))
            return "No input: Resona listens to its seed";
        switch (status_.state)
        {
            case InputState::idle: return "Looking for the input...";
            case InputState::starting: return "Opening " + sourceName() + "...";
            case InputState::failed: return status_.message.empty() ? std::string ("The input did not open") : status_.message;
            case InputState::ended: return status_.message.empty() ? std::string ("The input stopped") : "The input stopped: " + status_.message;
            case InputState::running:
                if (framesSeen_ == 0 && sinceStart_ > kQuietSeconds)
                    return "No sound comes from " + sourceName();
                return "Listening to " + sourceName();
        }
        return {};
    }
}
