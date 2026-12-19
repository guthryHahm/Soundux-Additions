#include "audio.hpp"
#include <core/global/globals.hpp>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fancy.hpp>
#include <filesystem>
#include <iomanip>
#include <helper/misc/misc.hpp>
#include <random>
#include <sstream>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <pulse/pulseaudio.h>
#endif

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

namespace Soundux::Objects
{
    namespace
    {
        constexpr ma_uint32 MixerSampleRate = 48000;
        constexpr ma_uint32 RollingRecordingChannels = 2;
        constexpr ma_uint32 RollingRecordingSeconds = 60;
        constexpr ma_uint64 RollingRecordingFrames = MixerSampleRate * RollingRecordingSeconds;

        // Change this to widen/narrow random pitch. Min is derived as 1 / max.
        constexpr double RandomPitchMaxFactor = 2.0;

#if defined(__linux__)
        std::string getDefaultOutputMonitor()
        {
            std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop(pa_mainloop_new(), pa_mainloop_free);
            if (!loop)
                return {};

            std::string monitor;
            std::unique_ptr<pa_context, decltype(&pa_context_unref)> context(
                pa_context_new(pa_mainloop_get_api(loop.get()), "Soundux recorder"), pa_context_unref);
            if (!context || pa_context_connect(context.get(), nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0)
                return {};

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            const auto waitFor = [&](auto pending) {
                while (pending())
                {
                    if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(context.get())) ||
                        std::chrono::steady_clock::now() >= deadline ||
                        pa_mainloop_iterate(loop.get(), 0, nullptr) < 0)
                        return false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                return true;
            };
            const auto finish = [&](pa_operation *operation) {
                if (operation)
                {
                    if (!waitFor([&] { return pa_operation_get_state(operation) == PA_OPERATION_RUNNING; }))
                        pa_operation_cancel(operation);
                    pa_operation_unref(operation);
                }
            };

            if (!waitFor([&] { return pa_context_get_state(context.get()) != PA_CONTEXT_READY; }))
                return {};

            std::string defaultSink;
            finish(pa_context_get_server_info(context.get(), [](pa_context *, const pa_server_info *info, void *data) {
                if (info && info->default_sink_name)
                    *static_cast<std::string *>(data) = info->default_sink_name;
            }, &defaultSink));
            if (!defaultSink.empty())
            {
                finish(pa_context_get_sink_info_by_name(
                    context.get(), defaultSink.c_str(), [](pa_context *, const pa_sink_info *info, int end, void *data) {
                        if (end == 0 && info && info->monitor_source_name)
                            *static_cast<std::string *>(data) = info->monitor_source_name;
                    }, &monitor));
            }
            return monitor;
        }
#endif

        std::string createRecordingFilename()
        {
            const auto now = std::chrono::system_clock::now();
            const auto nowTime = std::chrono::system_clock::to_time_t(now);
            std::tm localTime{};
#if defined(_WIN32)
            localtime_s(&localTime, &nowTime);
#else
            localtime_r(&nowTime, &localTime);
#endif
            std::ostringstream stream;
            stream << "soundux-recording-" << std::put_time(&localTime, "%Y%m%d-%H%M%S") << ".wav";
            return stream.str();
        }

    } // namespace

#if defined(_WIN32)
    using Soundux::Helpers::widen;
#endif

    double Audio::createRandomPitchFactor()
    {
        if (!Globals::gSettings.randomPitch)
        {
            return 1.0;
        }

        thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<double> distribution(1.0 / RandomPitchMaxFactor, RandomPitchMaxFactor);
        return distribution(rng);
    }

    void Audio::setup()
    {
#if defined(__linux__)
        nullSink = std::nullopt;
#endif
        for (const auto &device : getAudioDevices())
        {
            if (device.isDefault)
            {
                defaultPlayback = device;
            }
#if defined(__linux__)
            if (device.name == "soundux_sink")
            {
                nullSink = device;
            }
#endif
        }
    }
    void Audio::destroy()
    {
        stopRollingRecording();
        if (rollingRecordingInitialized)
        {
            ma_device_uninit(&rollingRecordingDevice);
            rollingRecordingInitialized = false;
        }
        stopAll();
        auto scopedMixers = mixers.scoped();
        for (auto &mixer : *scopedMixers)
        {
            if (mixer.second->initialized)
            {
                ma_device_uninit(&mixer.second->device);
                mixer.second->initialized = false;
                mixer.second->started = false;
            }
        }
        scopedMixers->clear();
    }
    bool Audio::startRollingRecording()
    {
        if (rollingRecordingSaving)
        {
            return false;
        }
        if (!rollingRecordingInitialized)
        {
            {
                std::lock_guard lock(rollingRecordingMutex);
                rollingRecordingBuffer.assign(RollingRecordingFrames * RollingRecordingChannels, 0.f);
                rollingRecordingWriteFrame = 0;
                rollingRecordingFramesWritten = 0;
            }

#if defined(__linux__)
            const auto monitor = getDefaultOutputMonitor();
            ma_device_id monitorId{};
            if (monitor.empty() || monitor.size() >= sizeof(monitorId.pulse))
            {
                Helpers::logTiming("ROLLING_RECORDER default output monitor unavailable");
                return false;
            }
            std::memcpy(monitorId.pulse, monitor.c_str(), monitor.size() + 1);
            const ma_backend backend = ma_backend_pulseaudio;
            auto config = ma_device_config_init(ma_device_type_capture);
            config.capture.pDeviceID = &monitorId;
#else
            auto config = ma_device_config_init(ma_device_type_loopback);
#endif
            config.dataCallback = rolling_recording_callback;
            config.sampleRate = MixerSampleRate;
            config.capture.format = ma_format_f32;
            config.capture.channels = RollingRecordingChannels;
            config.pUserData = this;

#if defined(__linux__)
            const auto initResult = ma_device_init_ex(&backend, 1, nullptr, &config, &rollingRecordingDevice);
#else
            const auto initResult = ma_device_init(nullptr, &config, &rollingRecordingDevice);
#endif
            if (initResult != MA_SUCCESS)
            {
                Fancy::fancy.logTime().failure() << "Failed to initialize rolling recorder: " << initResult
                                                 << std::endl;
                Helpers::logTiming("ROLLING_RECORDER init failed result=" + std::to_string(initResult));
                return false;
            }
            rollingRecordingInitialized = true;
            Helpers::logTiming("ROLLING_RECORDER init ok sampleRate=" + std::to_string(MixerSampleRate) +
                               " channels=" + std::to_string(RollingRecordingChannels) +
                               " seconds=" + std::to_string(RollingRecordingSeconds));
        }

        if (rollingRecordingActive)
        {
            return true;
        }

        const auto startResult = ma_device_start(&rollingRecordingDevice);
        if (startResult != MA_SUCCESS)
        {
            Fancy::fancy.logTime().failure() << "Failed to start rolling recorder: " << startResult << std::endl;
            Helpers::logTiming("ROLLING_RECORDER start failed result=" + std::to_string(startResult));
            return false;
        }
        rollingRecordingActive = true;
        Helpers::logTiming("ROLLING_RECORDER started");
        return true;
    }
    void Audio::stopRollingRecording()
    {
        if (rollingRecordingInitialized && rollingRecordingActive)
        {
            ma_device_stop(&rollingRecordingDevice);
            rollingRecordingActive = false;
            Helpers::logTiming("ROLLING_RECORDER stopped");
        }
    }
    bool Audio::isRollingRecording() const
    {
        return rollingRecordingActive;
    }
    bool Audio::isSavingRollingRecording() const
    {
        return rollingRecordingSaving;
    }
    std::optional<std::string> Audio::saveRollingRecording(const std::filesystem::path &directory)
    {
        if (rollingRecordingSaving.exchange(true))
        {
            return std::nullopt;
        }

        const bool shouldRestart = rollingRecordingActive || rollingRecordingInitialized;
        stopRollingRecording();

        std::vector<float> snapshot;
        std::uint64_t framesToWrite = 0;
        {
            std::lock_guard lock(rollingRecordingMutex);
            if (rollingRecordingBuffer.empty())
            {
                rollingRecordingSaving = false;
                if (shouldRestart)
                {
                    startRollingRecording();
                }
                return std::nullopt;
            }

            framesToWrite = std::min<std::uint64_t>(rollingRecordingFramesWritten, RollingRecordingFrames);
            snapshot.resize(framesToWrite * RollingRecordingChannels);
            const auto startFrame = rollingRecordingFramesWritten > framesToWrite
                                        ? rollingRecordingWriteFrame
                                        : 0;
            for (std::uint64_t frame = 0; frame < framesToWrite; ++frame)
            {
                const auto sourceFrame = (startFrame + frame) % RollingRecordingFrames;
                const auto sourceSample = sourceFrame * RollingRecordingChannels;
                const auto targetSample = frame * RollingRecordingChannels;
                std::memcpy(snapshot.data() + targetSample,
                            rollingRecordingBuffer.data() + sourceSample,
                            RollingRecordingChannels * sizeof(float));
            }
        }

        if (framesToWrite == 0)
        {
            rollingRecordingSaving = false;
            if (shouldRestart)
            {
                startRollingRecording();
            }
            return std::nullopt;
        }

        std::error_code directoryError;
        std::filesystem::create_directories(directory, directoryError);
        if (directoryError)
        {
            rollingRecordingSaving = false;
            if (shouldRestart)
            {
                startRollingRecording();
            }
            return std::nullopt;
        }

        const auto outputPath = directory / createRecordingFilename();
        ma_encoder encoder{};
        const auto encoderConfig =
            ma_encoder_config_init(ma_encoding_format_wav, ma_format_f32, RollingRecordingChannels, MixerSampleRate);

#if defined(_WIN32)
        auto initResult = ma_encoder_init_file_w(outputPath.wstring().c_str(), &encoderConfig, &encoder);
#else
        auto initResult = ma_encoder_init_file(outputPath.string().c_str(), &encoderConfig, &encoder);
#endif
        if (initResult != MA_SUCCESS)
        {
            Fancy::fancy.logTime().failure() << "Failed to initialize rolling recording encoder: " << initResult
                                             << std::endl;
            Helpers::logTiming("ROLLING_RECORDER encoder init failed result=" + std::to_string(initResult));
            rollingRecordingSaving = false;
            if (shouldRestart)
            {
                startRollingRecording();
            }
            return std::nullopt;
        }

        ma_uint64 framesWritten{};
        const auto writeResult = ma_encoder_write_pcm_frames(&encoder, snapshot.data(), framesToWrite, &framesWritten);
        ma_encoder_uninit(&encoder);

        rollingRecordingSaving = false;
        if (shouldRestart)
        {
            startRollingRecording();
        }

        if (writeResult != MA_SUCCESS || framesWritten != framesToWrite)
        {
            Fancy::fancy.logTime().failure() << "Failed to write rolling recording: " << writeResult << std::endl;
            Helpers::logTiming("ROLLING_RECORDER write failed result=" + std::to_string(writeResult) +
                               " framesWritten=" + std::to_string(framesWritten) +
                               " framesExpected=" + std::to_string(framesToWrite));
            return std::nullopt;
        }

        Helpers::logTiming("ROLLING_RECORDER saved path=" + outputPath.string() +
                           " frames=" + std::to_string(framesWritten));
        return outputPath.string();
    }
    std::optional<std::shared_ptr<AudioMixer>> Audio::getMixer(const AudioDevice &playbackDevice)
    {
        const auto key = playbackDevice.name;
        auto scopedMixers = mixers.scoped();
        auto existing = scopedMixers->find(key);
        if (existing != scopedMixers->end())
        {
            Helpers::logTiming("PERF Audio mixer cache hit for " + playbackDevice.name);
            return existing->second;
        }

        const auto mixerCreateStart = std::chrono::steady_clock::now();
        Helpers::logTiming("PERF Audio mixer cache miss for " + playbackDevice.name);
        auto mixer = std::make_shared<AudioMixer>();
        mixer->playbackDevice = playbackDevice;

        auto config = ma_device_config_init(ma_device_type_playback);
        config.dataCallback = mixer_callback;
        config.periodSizeInMilliseconds = 2;
        config.sampleRate = MixerSampleRate;
        config.playback.format = ma_format_f32;
        config.playback.channels = 2;
        config.pUserData = mixer.get();
        config.playback.pDeviceID = &mixer->playbackDevice.raw.id;

        const auto deviceInitStart = std::chrono::steady_clock::now();
        const auto deviceInitResult = ma_device_init(nullptr, &config, &mixer->device);
        const auto deviceInitEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio mixer device init for " + playbackDevice.name + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(deviceInitEnd -
                                                                                                 deviceInitStart)
                                              .count()) +
                           "us");
        if (deviceInitResult != MA_SUCCESS)
        {
            Fancy::fancy.logTime().failure() << "Failed to create mixer device for " << playbackDevice.name
                                             << std::endl;
            return std::nullopt;
        }
        mixer->initialized = true;

        const auto deviceStartStart = std::chrono::steady_clock::now();
        const auto deviceStartResult = ma_device_start(&mixer->device);
        const auto deviceStartEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio mixer device start for " + playbackDevice.name + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(deviceStartEnd -
                                                                                                 deviceStartStart)
                                              .count()) +
                           "us");
        if (deviceStartResult != MA_SUCCESS)
        {
            ma_device_uninit(&mixer->device);
            mixer->initialized = false;
            Fancy::fancy.logTime().failure() << "Failed to start mixer device for " << playbackDevice.name
                                             << std::endl;
            return std::nullopt;
        }
        mixer->started = true;

        scopedMixers->emplace(key, mixer);
        const auto mixerCreateEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("PERF Audio mixer create total for " + playbackDevice.name + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(mixerCreateEnd -
                                                                                                 mixerCreateStart)
                                              .count()) +
                           "us");
        return mixer;
    }
    std::optional<PlayingSound> Audio::play(const Objects::Sound &sound,
                                            const std::optional<Objects::AudioDevice> &playbackDevice,
                                            const std::optional<double> &requestedPitchFactor)
    {
        static std::atomic<std::uint64_t> id = 0;
        const auto audioPlayStart = std::chrono::steady_clock::now();
        const auto selectedPlaybackDevice = playbackDevice ? *playbackDevice : defaultPlayback;

        const auto decoderAllocStart = std::chrono::steady_clock::now();
        auto *decoder = new ma_decoder;
        const auto decoderAllocEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play decoder allocation for " + sound.path + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                              decoderAllocEnd - decoderAllocStart)
                                              .count()) +
                           "us");

        const auto pitchFactor = requestedPitchFactor.value_or(createRandomPitchFactor());
        const auto decoderSampleRate =
            static_cast<ma_uint32>(std::max<double>(1.0, static_cast<double>(MixerSampleRate) / pitchFactor));
        Helpers::logTiming("Audio::play random pitch for " + sound.path + " enabled=" +
                           std::to_string(Globals::gSettings.randomPitch) +
                           " factor=" + std::to_string(pitchFactor) +
                           " decoderSampleRate=" + std::to_string(decoderSampleRate));

        ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_f32, 2, decoderSampleRate);
        const auto decoderInitStart = std::chrono::steady_clock::now();
#if defined(_WIN32)
        const auto widenStart = std::chrono::steady_clock::now();
        auto widePath = widen(sound.path);
        const auto widenEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play path widen for " + sound.path + " took " +
                           std::to_string(
                               std::chrono::duration_cast<std::chrono::microseconds>(widenEnd - widenStart).count()) +
                           "us");
        auto res = ma_decoder_init_file_w(widePath.c_str(), &decoderConfig, decoder);
#else
        auto res = ma_decoder_init_file(sound.path.c_str(), &decoderConfig, decoder);
#endif
        const auto decoderInitEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play decoder init for " + sound.path + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(decoderInitEnd -
                                                                                                 decoderInitStart)
                                              .count()) +
                           "us");
        Fancy::fancy.logTime().message()
            << "Audio::play decoder init for " << sound.path << " took "
            << std::chrono::duration_cast<std::chrono::microseconds>(decoderInitEnd - decoderInitStart).count()
            << "us" << std::endl;

        if (res != MA_SUCCESS)
        {
            Fancy::fancy.logTime().failure() << "Failed to create decoder from file: " << sound.path << ", error: " >>
                res << std::endl;
            delete decoder;

            return std::nullopt;
        }

        ma_uint64 length_in_pcm_frames{};
        const auto lengthStart = std::chrono::steady_clock::now();
        ma_decoder_get_length_in_pcm_frames(decoder, &length_in_pcm_frames);
        const auto lengthEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play length read for " + sound.path + " took " +
                           std::to_string(
                               std::chrono::duration_cast<std::chrono::microseconds>(lengthEnd - lengthStart).count()) +
                           "us");
        Fancy::fancy.logTime().message()
            << "Audio::play length read for " << sound.path << " took "
            << std::chrono::duration_cast<std::chrono::microseconds>(lengthEnd - lengthStart).count() << "us"
            << std::endl;

        const auto mixerLookupStart = std::chrono::steady_clock::now();
        auto mixer = getMixer(selectedPlaybackDevice);
        const auto mixerLookupEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play mixer lookup/init for " + sound.path + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(mixerLookupEnd -
                                                                                                 mixerLookupStart)
                                              .count()) +
                           "us");
        if (!mixer)
        {
            ma_decoder_uninit(decoder);
            delete decoder;

            return std::nullopt;
        }

        auto soundId = static_cast<std::uint32_t>(++id);
        auto pSound = std::make_shared<PlayingSound>();

        pSound->id = soundId;
        pSound->sound = sound;
        pSound->raw.device = &(*mixer)->device;
        pSound->raw.decoder = decoder;
        pSound->raw.mixer = mixer->get();
        pSound->length = length_in_pcm_frames;
        pSound->sampleRate = MixerSampleRate;
        pSound->pitchFactor = pitchFactor;
        pSound->playbackDevice = selectedPlaybackDevice;
        pSound->lengthInMs = static_cast<std::uint64_t>(static_cast<double>(pSound->length) /
                                                        static_cast<double>(pSound->sampleRate) * 1000);
        pSound->queuedAt = std::chrono::steady_clock::now();

        const auto emplaceStart = std::chrono::steady_clock::now();
        playingSounds->emplace(soundId, pSound);
        const auto emplaceEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play playingSounds insert for " + sound.path + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                              emplaceEnd - emplaceStart)
                                              .count()) +
                           "us");

        const auto audioPlayEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("Audio::play total for " + sound.path + " took " +
                           std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(audioPlayEnd -
                                                                                                 audioPlayStart)
                                              .count()) +
                           "us");
        Fancy::fancy.logTime().message()
            << "Audio::play total for " << sound.path << " took "
            << std::chrono::duration_cast<std::chrono::microseconds>(audioPlayEnd - audioPlayStart).count()
            << "us" << std::endl;
        return *pSound;
    }
    void Audio::stopAll()
    {
        auto scoped = playingSounds.scoped();
        while (!scoped->empty())
        {
            auto &sound = scoped->begin()->second;
            if (sound->raw.decoder)
            {
                ma_decoder_uninit(sound->raw.decoder);
                delete sound->raw.decoder.load();
            }

            sound->raw.decoder = nullptr;

            scoped->erase(sound->id);
        }
    }
    bool Audio::stop(const std::uint32_t &soundId)
    {
        auto scoped = playingSounds.scoped();
        if (scoped->find(soundId) != scoped->end())
        {
            auto &sound = scoped->at(soundId);
            if (sound->raw.decoder)
            {
                ma_decoder_uninit(sound->raw.decoder);
                delete sound->raw.decoder.load();
            }

            sound->raw.decoder = nullptr;

            scoped->erase(sound->id);
            return true;
        }

        Fancy::fancy.logTime().warning() << "Failed to stop sound with id " << soundId << ", sound does not exist"
                                         << std::endl;
        return false;
    }
    std::optional<PlayingSound> Audio::pause(const std::uint32_t &soundId)
    {
        auto scoped = playingSounds.scoped();
        if (scoped->find(soundId) != scoped->end())
        {
            auto &sound = scoped->at(soundId);

            if (!sound->paused)
            {
                sound->paused = true;
            }

            return *sound;
        }

        Fancy::fancy.logTime().warning() << "Failed to pause sound with id " << soundId << ", sound does not exist"
                                         << std::endl;
        return std::nullopt;
    }
    std::optional<PlayingSound> Audio::repeat(const std::uint32_t &soundId, bool shouldRepeat)
    {
        auto scoped = playingSounds.scoped();
        if (scoped->find(soundId) != scoped->end())
        {
            auto &sound = scoped->at(soundId);
            sound->repeat = shouldRepeat;

            return *sound;
        }

        Fancy::fancy.logTime().warning() << "Failed to set repeat for sound with id " << soundId
                                         << ", sound does not exist" << std::endl;
        return std::nullopt;
    }
    std::optional<PlayingSound> Audio::resume(const std::uint32_t &soundId)
    {
        auto scoped = playingSounds.scoped();
        if (scoped->find(soundId) != scoped->end())
        {
            auto &sound = scoped->at(soundId);

            if (sound->paused)
            {
                sound->paused = false;
            }

            return *sound;
        }

        Fancy::fancy.logTime().warning() << "Failed to resume sound with id " << soundId << ", sound does not exist "
                                         << std::endl;
        return std::nullopt;
    }
    void Audio::onFinished(PlayingSound sound)
    {
        auto scoped = playingSounds.scoped();
        if (scoped->find(sound.id) != scoped->end())
        {
            auto &currentSound = scoped->at(sound.id);
            if (currentSound->raw.decoder)
            {
                ma_decoder_uninit(currentSound->raw.decoder);
                delete currentSound->raw.decoder.load();
                currentSound->raw.decoder = nullptr;
            }

            sound.raw.device = nullptr;
            sound.raw.decoder = nullptr;

            Globals::gGui->onSoundFinished(sound);
            scoped->erase(sound.id);
        }
        else
        {
            Fancy::fancy.logTime().warning() << "Sound finished but is not playing" << std::endl;
        }
    }
    void Audio::onSoundProgressed(PlayingSound *sound, std::uint64_t frames)
    {
        sound->readFrames += frames;
        sound->buffer += frames;

        if (sound->buffer > (sound->sampleRate / 2))
        {
            sound->readInMs = static_cast<std::uint64_t>(
                (static_cast<double>(sound->readFrames) / static_cast<double>(sound->length)) *
                static_cast<double>(sound->lengthInMs));

            Globals::gGui->onSoundProgressed(*sound);

            sound->buffer = 0;
        }
    }
    void Audio::onSoundSeeked(PlayingSound *sound, std::uint64_t frame)
    {
        sound->shouldSeek = false;
        sound->readFrames = frame;
        sound->readInMs = static_cast<std::uint64_t>((static_cast<double>(frame) / static_cast<double>(sound->length)) *
                                                     static_cast<double>(sound->lengthInMs));
    }
    std::optional<PlayingSound> Audio::seek(const std::uint32_t &soundId, std::uint64_t position)
    {
        auto scoped = playingSounds.scoped();
        if (scoped->find(soundId) != scoped->end())
        {
            auto &sound = scoped->at(soundId);
            sound->seekTo =
                static_cast<std::uint64_t>((static_cast<double>(position) / static_cast<double>(sound->lengthInMs)) *
                                           static_cast<double>(sound->length));
            sound->shouldSeek = true;

            auto rtn = *sound;
            rtn.readFrames = rtn.seekTo;
            rtn.readInMs =
                static_cast<std::uint64_t>((static_cast<double>(rtn.seekTo) / static_cast<double>(rtn.length)) *
                                           static_cast<double>(rtn.lengthInMs));

            return rtn;
        }

        Fancy::fancy.logTime().warning() << "Failed to seek sound with id " << soundId << ", sound does not exist"
                                         << std::endl;
        return std::nullopt;
    }
    void Audio::data_callback(ma_device *device, void *output, [[maybe_unused]] const void *input,
                              std::uint32_t frameCount)
    {
        auto *sound = reinterpret_cast<PlayingSound *>(device->pUserData);
        if (!sound)
        {
            return;
        }

        if (!sound->raw.decoder)
        {
            return;
        }

        const auto callbackStart = std::chrono::steady_clock::now();
        if (!sound->firstCallbackLogged.exchange(true))
        {
            Helpers::logTiming("Audio callback first entry for " + sound->sound.path + " after " +
                               std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                  callbackStart - sound->queuedAt)
                                                  .count()) +
                               "us");
        }

        ma_uint64 readFrames{};
        const auto readStart = std::chrono::steady_clock::now();
        ma_decoder_read_pcm_frames(sound->raw.decoder, output, frameCount, &readFrames);
        const auto readEnd = std::chrono::steady_clock::now();

        if (readFrames > 0 && !sound->firstFramesLogged.exchange(true))
        {
            Helpers::logTiming("Audio callback first frames for " + sound->sound.path + " after " +
                               std::to_string(
                                   std::chrono::duration_cast<std::chrono::microseconds>(readEnd - sound->queuedAt)
                                       .count()) +
                               "us; decoder read took " +
                               std::to_string(
                                   std::chrono::duration_cast<std::chrono::microseconds>(readEnd - readStart).count()) +
                               "us; frameCount=" + std::to_string(frameCount) +
                               "; readFrames=" + std::to_string(readFrames));
        }

        if (sound->shouldSeek)
        {
            ma_decoder_seek_to_pcm_frame(sound->raw.decoder, sound->seekTo);
            Globals::gAudio.onSoundSeeked(sound, sound->seekTo);
        }
        if (sound->playbackDevice.isDefault && readFrames > 0)
        {
            Globals::gAudio.onSoundProgressed(sound, readFrames);
        }

        if (readFrames <= 0)
        {
            if (sound->repeat)
            {
                ma_decoder_seek_to_pcm_frame(sound->raw.decoder, 0);
                Globals::gAudio.onSoundSeeked(sound, 0);
            }
            else
            {
                Globals::gQueue.push_unique(reinterpret_cast<std::uintptr_t>(device),
                                            [sound = *sound] { Globals::gAudio.onFinished(sound); });
            }
        }
    }
    void Audio::mixer_callback(ma_device *device, void *output, [[maybe_unused]] const void *input,
                               std::uint32_t frameCount)
    {
        auto *mixer = reinterpret_cast<AudioMixer *>(device->pUserData);
        if (!mixer)
        {
            return;
        }

        auto *out = static_cast<float *>(output);
        std::fill(out, out + (frameCount * device->playback.channels), 0.f);

        std::vector<PlayingSound> finishedSounds;
        {
            auto scoped = Globals::gAudio.playingSounds.scoped();
            thread_local std::vector<float> readBuffer;
            readBuffer.resize(frameCount * device->playback.channels);
            for (auto &entry : *scoped)
            {
                auto &sound = entry.second;
                if (sound->raw.mixer.load() != mixer || !sound->raw.decoder || sound->paused)
                {
                    continue;
                }

                if (sound->shouldSeek)
                {
                    ma_decoder_seek_to_pcm_frame(sound->raw.decoder, sound->seekTo);
                    Globals::gAudio.onSoundSeeked(sound.get(), sound->seekTo);
                }

                const auto callbackStart = std::chrono::steady_clock::now();
                if (!sound->firstCallbackLogged.exchange(true))
                {
                    Helpers::logTiming("Audio mixer first callback for " + sound->sound.path + " after " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          callbackStart - sound->queuedAt)
                                                          .count()) +
                                       "us");
                }

                ma_uint64 readFrames{};
                const auto readStart = std::chrono::steady_clock::now();
                ma_decoder_read_pcm_frames(sound->raw.decoder, readBuffer.data(), frameCount, &readFrames);
                const auto readEnd = std::chrono::steady_clock::now();

                if (readFrames > 0 && !sound->firstFramesLogged.exchange(true))
                {
                    Helpers::logTiming("Audio mixer first frames for " + sound->sound.path + " after " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          readEnd - sound->queuedAt)
                                                          .count()) +
                                       "us; decoder read took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(readEnd -
                                                                                                             readStart)
                                                          .count()) +
                                       "us; frameCount=" + std::to_string(frameCount) +
                                       "; readFrames=" + std::to_string(readFrames));
                }

                const auto volume =
                    sound->playbackDevice.isDefault
                        ? static_cast<float>(sound->sound.localVolume ? *sound->sound.localVolume
                                                                      : Globals::gSettings.localVolume) /
                              100.f
                        : static_cast<float>(sound->sound.remoteVolume ? *sound->sound.remoteVolume
                                                                       : Globals::gSettings.remoteVolume) /
                              100.f;
                const auto samplesRead = readFrames * device->playback.channels;
                for (std::uint64_t i = 0; i < samplesRead; ++i)
                {
                    out[i] += readBuffer[i] * volume;
                }

                if (sound->playbackDevice.isDefault && readFrames > 0)
                {
                    Globals::gAudio.onSoundProgressed(sound.get(), readFrames);
                }

                if (readFrames <= 0)
                {
                    if (sound->repeat)
                    {
                        ma_decoder_seek_to_pcm_frame(sound->raw.decoder, 0);
                        Globals::gAudio.onSoundSeeked(sound.get(), 0);
                    }
                    else
                    {
                        finishedSounds.emplace_back(*sound);
                    }
                }
            }
        }

        for (const auto &sound : finishedSounds)
        {
            Globals::gQueue.push_unique(sound.id, [sound] { Globals::gAudio.onFinished(sound); });
        }
    }
    void Audio::rolling_recording_callback(ma_device *device, [[maybe_unused]] void *output, const void *input,
                                           std::uint32_t frameCount)
    {
        auto *audio = reinterpret_cast<Audio *>(device->pUserData);
        if (!audio || !input)
        {
            return;
        }

        auto *samples = static_cast<const float *>(input);
        std::lock_guard lock(audio->rollingRecordingMutex);
        if (audio->rollingRecordingBuffer.empty())
        {
            return;
        }

        std::uint32_t framesRemaining = frameCount;
        std::uint32_t sourceFrame = 0;
        while (framesRemaining > 0)
        {
            const auto targetFrame = audio->rollingRecordingWriteFrame % RollingRecordingFrames;
            const auto framesUntilWrap = static_cast<std::uint32_t>(RollingRecordingFrames - targetFrame);
            const auto framesToCopy = (std::min)(framesRemaining, framesUntilWrap);
            const auto targetSample = targetFrame * RollingRecordingChannels;
            const auto sourceSample = static_cast<std::uint64_t>(sourceFrame) * RollingRecordingChannels;
            std::memcpy(audio->rollingRecordingBuffer.data() + targetSample,
                        samples + sourceSample,
                        static_cast<std::size_t>(framesToCopy) * RollingRecordingChannels * sizeof(float));

            audio->rollingRecordingWriteFrame =
                (audio->rollingRecordingWriteFrame + framesToCopy) % RollingRecordingFrames;
            audio->rollingRecordingFramesWritten += framesToCopy;
            sourceFrame += framesToCopy;
            framesRemaining -= framesToCopy;
        }
    }
    std::vector<AudioDevice> Audio::getAudioDevices()
    {
        Helpers::logTiming("AUDIO_DEVICE_DIAG getAudioDevices begin");
        std::string defaultName;
        {
            ma_device device;
            ma_device_config deviceConfig = ma_device_config_init(ma_device_type_playback);
            const auto defaultResult = ma_device_init(nullptr, &deviceConfig, &device);
            if (defaultResult == MA_SUCCESS)
            {
                Helpers::logTiming("AUDIO_DEVICE_DIAG default playback device=" + std::string(device.playback.name));

                defaultName = device.playback.name;

                ma_device_uninit(&device);
            }
            else
            {
                Helpers::logTiming("AUDIO_DEVICE_DIAG default playback init failed result=" +
                                   std::to_string(defaultResult));
            }
        }

        ma_context context;

        if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS)
        {
            Helpers::logTiming("AUDIO_DEVICE_DIAG context init failed");
            Fancy::fancy.logTime().failure() << "Failed to initialize context" << std::endl;
            return {};
        }
        Helpers::logTiming("AUDIO_DEVICE_DIAG context init ok");

        ma_device_info *pPlayBackDeviceInfos{};
        ma_uint32 deviceCount{};

        ma_result result = ma_context_get_devices(&context, &pPlayBackDeviceInfos, &deviceCount, nullptr, nullptr);
        Helpers::logTiming("AUDIO_DEVICE_DIAG ma_context_get_devices result=" + std::to_string(result) +
                           " count=" + std::to_string(deviceCount));
        if (result != MA_SUCCESS)
        {
            Fancy::fancy.logTime().failure() << "Failed to get playback devices!" << std::endl;
            ma_context_uninit(&context);
            return {};
        }

        std::vector<AudioDevice> playBackDevices;
        for (unsigned int i = 0; deviceCount > i; i++)
        {
            auto &rawDevice = pPlayBackDeviceInfos[i];

            AudioDevice device;
            device.raw = rawDevice;
            device.name = rawDevice.name;
            device.isDefault = rawDevice.name == defaultName;

            Helpers::logTiming("AUDIO_DEVICE_DIAG device index=" + std::to_string(i) + " name=" + device.name +
                               " default=" + std::to_string(device.isDefault));
            playBackDevices.emplace_back(device);
        }

        ma_context_uninit(&context);

        for (auto it = playBackDevices.begin(); it != playBackDevices.end(); it++)
        {
            if (it->name.find("VB-Audio") != std::string::npos)
            {
                if (it != playBackDevices.begin())
                {
                    std::iter_swap(playBackDevices.begin(), it);
                }
            }
        }

        Helpers::logTiming("AUDIO_DEVICE_DIAG getAudioDevices end returned=" + std::to_string(playBackDevices.size()));
        return playBackDevices;
    }
#if defined(_WIN32)
    std::optional<AudioDevice> Audio::getAudioDevice(const std::string &name)
    {
        for (const auto &device : getAudioDevices())
        {
            if (device.name == name)
            {
                return device;
            }
        }
        return std::nullopt;
    }
#endif
    std::vector<PlayingSound> Audio::getPlayingSounds()
    {
        auto scoped = playingSounds.scoped();

        std::vector<PlayingSound> rtn;
        for (const auto &sound : *scoped)
        {
            rtn.emplace_back(*sound.second);
        }

        return rtn;
    }
    PlayingSound::PlayingSound(const PlayingSound &other)
    {
        if (&other == this)
        {
            return;
        }

        length = other.length;
        lengthInMs = other.lengthInMs;
        readFrames = other.readFrames;
        sampleRate = other.sampleRate;
        pitchFactor = other.pitchFactor;

        id = other.id;
        sound = other.sound;
        buffer = other.buffer;

        seekTo.store(other.seekTo);
        paused.store(other.paused);
        repeat.store(other.repeat);
        readInMs.store(other.readInMs);
        shouldSeek.store(other.shouldSeek);
        queuedAt = other.queuedAt;
        firstCallbackLogged.store(other.firstCallbackLogged.load());
        firstFramesLogged.store(other.firstFramesLogged.load());

        raw.device.store(other.raw.device);
        raw.decoder.store(other.raw.decoder);
        raw.mixer.store(other.raw.mixer);
        playbackDevice = other.playbackDevice;
    }
    PlayingSound &PlayingSound::operator=(const PlayingSound &other)
    {
        if (&other == this)
        {
            return *this;
        }

        length = other.length;
        lengthInMs = other.lengthInMs;
        readFrames = other.readFrames;
        sampleRate = other.sampleRate;
        pitchFactor = other.pitchFactor;

        id = other.id;
        sound = other.sound;
        buffer = other.buffer;

        seekTo.store(other.seekTo);
        paused.store(other.paused);
        repeat.store(other.repeat);
        readInMs.store(other.readInMs);
        shouldSeek.store(other.shouldSeek);
        queuedAt = other.queuedAt;
        firstCallbackLogged.store(other.firstCallbackLogged.load());
        firstFramesLogged.store(other.firstFramesLogged.load());

        raw.device.store(other.raw.device);
        raw.decoder.store(other.raw.decoder);
        raw.mixer.store(other.raw.mixer);
        playbackDevice = other.playbackDevice;

        return *this;
    }
} // namespace Soundux::Objects
