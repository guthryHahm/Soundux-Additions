#pragma once
#include <array>
#include <cstddef>

namespace Soundux::Objects
{
    // Stereo at 48 kHz. No lookahead or extra playback buffer.
    inline constexpr std::size_t RampFrames = 96;

    struct ReleaseTail
    {
        std::array<float, 2 * RampFrames> samples{};
        std::size_t pending = 0;

        void drain(float *out, std::size_t frames)
        {
            if (!pending)
                return;
            const auto count = frames < pending ? frames : pending;
            for (std::size_t i = 0; i < 2 * count; ++i)
                out[i] += samples[i];
            pending -= count;
            for (std::size_t i = 0; i < 2 * pending; ++i)
                samples[i] = samples[i + 2 * count];
            for (std::size_t i = 2 * pending; i < samples.size(); ++i)
                samples[i] = 0.f;
        }
    };

    struct PlaybackEdge
    {
        std::size_t attack = 0;
        float left = 0.f, right = 0.f;

        // On a hard cut, decay the last contribution of this voice only.
        // At EOF use any space left in this callback before queuing the rest.
        void release(ReleaseTail &tail, float *out = nullptr, std::size_t space = 0)
        {
            if (!attack)
                return;
            for (std::size_t i = 0; i < RampFrames; ++i)
            {
                const float gain = float(RampFrames - i - 1) / RampFrames;
                auto *dst = i < space ? out + 2 * i : tail.samples.data() + 2 * (i - space);
                dst[0] += left * gain;
                dst[1] += right * gain;
            }
            if (space < RampFrames && tail.pending < RampFrames - space)
                tail.pending = RampFrames - space;
            attack = 0;
        }

        void mix(float *out, const float *in, std::size_t frames, float volume)
        {
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float gain = attack < RampFrames ? volume * float(attack++) / (RampFrames - 1) : volume;
                left = in[2 * i] * gain;
                right = in[2 * i + 1] * gain;
                out[2 * i] += left;
                out[2 * i + 1] += right;
            }
        }
    };
}
