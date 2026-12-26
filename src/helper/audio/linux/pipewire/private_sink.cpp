#if defined(__linux__)
#include "private_sink.hpp"
#include <chrono>

namespace Soundux::Objects
{
    bool PrivateSink::start()
    {
        using namespace PipeWireApi;
        if (!loadFilter())
            return false;
        loop = thread_loop_new("soundux-filter", nullptr);
        if (!loop)
            return false;

        mixer->playbackDevice = AudioDevice{};
        mixer->playbackDevice.name = "soundux_private";
        mixer->device.pUserData = mixer.get();
        mixer->device.playback.channels = 2;
        events.version = PW_VERSION_FILTER_EVENTS;
        events.state_changed = [](void *data, pw_filter_state, pw_filter_state state, const char *) {
            auto &self = *static_cast<PrivateSink *>(data);
            if (!self.notified && (state == PW_FILTER_STATE_ERROR || state >= PW_FILTER_STATE_PAUSED))
            {
                self.notified = true;
                self.ready.set_value(state != PW_FILTER_STATE_ERROR);
            }
        };
        events.process = [](void *data, spa_io_position *position) {
            static_cast<PrivateSink *>(data)->process(*position);
        };

        // Keep the remote decoder advancing even when no output is connected.
        auto *props = properties_new(PW_KEY_NODE_NAME, "soundux_private", PW_KEY_MEDIA_CLASS, "Audio/Filter",
                                     "node.always-process", "true", "node.rate", "1/48000", nullptr);
        filter = filter_new_simple(thread_loop_get_loop(loop), "soundux_private", props, &events, this);
        if (!filter)
            return false;
        auto port = [this](pw_direction direction, const char *name, const char *channel) {
            auto *props = properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio",
                                         PW_KEY_PORT_NAME, name, "audio.channel", channel, nullptr);
            return filter_add_port(filter, direction, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 1, props, nullptr, 0);
        };
        inputs[0] = port(PW_DIRECTION_INPUT, "input_FL", "FL");
        inputs[1] = port(PW_DIRECTION_INPUT, "input_FR", "FR");
        outputs[0] = port(PW_DIRECTION_OUTPUT, "output_FL", "FL");
        outputs[1] = port(PW_DIRECTION_OUTPUT, "output_FR", "FR");
        if (!inputs[0] || !inputs[1] || !outputs[0] || !outputs[1])
            return false;

        // Use the filter loop, not the realtime thread: the mixer takes locks.
        if (filter_connect(filter, PW_FILTER_FLAG_NONE, nullptr, 0) < 0 || thread_loop_start(loop) < 0)
            return false;
        started = true;
        auto result = ready.get_future();
        return result.wait_for(std::chrono::seconds(2)) == std::future_status::ready && result.get();
    }

    void PrivateSink::process(const spa_io_position &position)
    {
        const auto frames = static_cast<uint32_t>(position.clock.duration);
        if (!frames || !position.clock.rate.denom)
            return;
        // PipeWire can change its graph clock when the active device changes.
        const auto rate = position.clock.rate.denom;
        if (graphRate != rate)
        {
            if (graphRate && graphRate != MixerSampleRate)
                ma_linear_resampler_uninit(&converter, nullptr);
            graphRate = 0;
            if (rate != MixerSampleRate)
            {
                const auto config = ma_linear_resampler_config_init(ma_format_f32, 2, MixerSampleRate, rate);
                if (ma_linear_resampler_init(&config, nullptr, &converter) != MA_SUCCESS)
                    return;
            }
            graphRate = rate;
        }
        samples.resize(2 * frames);
        if (graphRate == MixerSampleRate)
            Audio::mixer_callback(&mixer->device, samples.data(), nullptr, frames);
        else
        {
            ma_uint64 in = 0, out = frames;
            ma_linear_resampler_get_required_input_frame_count(&converter, frames, &in);
            source.resize(2 * in);
            if (in)
                Audio::mixer_callback(&mixer->device, source.data(), nullptr, static_cast<uint32_t>(in));
            ma_linear_resampler_process_pcm_frames(&converter, source.data(), &in, samples.data(), &out);
            std::fill(samples.begin() + 2 * out, samples.end(), 0.f);
        }
        for (unsigned channel = 0; channel < 2; ++channel)
        {
            auto *input = static_cast<float *>(PipeWireApi::filter_get_dsp_buffer(inputs[channel], frames));
            auto *output = static_cast<float *>(PipeWireApi::filter_get_dsp_buffer(outputs[channel], frames));
            if (output)
            {
                for (uint32_t i = 0; i < frames; ++i)
                    output[i] = samples[2 * i + channel] + (input ? input[i] : 0.f);
            }
        }
    }

    PrivateSink::~PrivateSink()
    {
        if (started)
            PipeWireApi::thread_loop_stop(loop);
        if (graphRate && graphRate != MixerSampleRate)
            ma_linear_resampler_uninit(&converter, nullptr);
        if (filter)
            PipeWireApi::filter_destroy(filter);
        if (loop)
            PipeWireApi::thread_loop_destroy(loop);
    }
}
#endif
