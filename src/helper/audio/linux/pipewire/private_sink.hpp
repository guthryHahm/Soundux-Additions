#pragma once
#include "forward.hpp"
#include <helper/audio/audio.hpp>
#include <future>

namespace Soundux::Objects
{
    // A filter has linkable ports but is not a desktop playback device.
    class PrivateSink
    {
        pw_thread_loop *loop = nullptr;
        pw_filter *filter = nullptr;
        pw_filter_events events{};
        void *inputs[2]{};
        void *outputs[2]{};
        bool started = false;
        bool notified = false;
        std::promise<bool> ready;
        std::vector<float> samples;
        std::vector<float> source;
        ma_linear_resampler converter{};
        uint32_t graphRate = 0;
        void process(const spa_io_position &position);

      public:
        std::shared_ptr<AudioMixer> mixer = std::make_shared<AudioMixer>();
        bool start();
        ~PrivateSink();
    };
}
