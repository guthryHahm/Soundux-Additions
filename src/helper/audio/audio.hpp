#pragma once
#include "playback_edges.hpp"
#include <atomic>
#include <chrono>
#include <core/objects/objects.hpp>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <miniaudio.h>
#include <mutex>
#include <optional>
#include <string>
#include <var_guard.hpp>

namespace Soundux
{
    namespace Objects
    {
        inline constexpr ma_uint32 MixerSampleRate = 48000;

        struct AudioDevice
        {
            ma_device_info raw;
            std::string name;
            bool isDefault;
        };
        struct AudioMixer
        {
            AudioDevice playbackDevice;
            ReleaseTail tail;
            ma_device device{};
            std::atomic<bool> initialized = false;
            std::atomic<bool> started = false;
        };
        struct PlayingSound
        {
            AudioDevice playbackDevice;

            struct
            {
                std::atomic<ma_device *> device;
                std::atomic<ma_decoder *> decoder;
                std::atomic<AudioMixer *> mixer;
            } raw;

            PlaybackEdge edge;
            std::weak_ptr<AudioMixer> playbackMixer;
            void releaseEdge()
            {
                if (auto owner = playbackMixer.lock())
                    edge.release(owner->tail);
            }

            std::uint64_t length = 0;
            std::uint64_t lengthInMs = 0;
            std::uint64_t readFrames = 0;
            std::uint64_t sampleRate = 0;
            double pitchFactor = 1.0;

            std::atomic<bool> paused = false;
            std::atomic<bool> repeat = false;
            std::atomic<bool> shouldSeek = false;
            std::atomic<std::uint64_t> seekTo = 0;
            std::atomic<std::uint64_t> readInMs = 0;
            std::chrono::steady_clock::time_point queuedAt{};
            std::atomic<bool> firstCallbackLogged = false;
            std::atomic<bool> firstFramesLogged = false;

            Sound sound;
            std::uint32_t id;
            std::uint64_t buffer = 0;

            PlayingSound() = default;
            PlayingSound(const PlayingSound &);
            PlayingSound &operator=(const PlayingSound &other);
        };
        class Audio
        {
#if defined(__linux__)
            friend class PrivateSink;
#endif
            sxl::var_guard<std::map<std::uint32_t, std::shared_ptr<PlayingSound>>, std::recursive_mutex> playingSounds;
            sxl::var_guard<std::map<std::string, std::shared_ptr<AudioMixer>>, std::recursive_mutex> mixers;
            ma_device rollingRecordingDevice{};
            std::mutex rollingRecordingMutex;
            std::vector<float> rollingRecordingBuffer;
            std::uint64_t rollingRecordingWriteFrame = 0;
            std::uint64_t rollingRecordingFramesWritten = 0;
            std::atomic<bool> rollingRecordingInitialized = false;
            std::atomic<bool> rollingRecordingActive = false;
            std::atomic<bool> rollingRecordingSaving = false;

            void onFinished(PlayingSound);
            void onSoundSeeked(PlayingSound *, std::uint64_t);
            void onSoundProgressed(PlayingSound *, std::uint64_t);

            static void data_callback(ma_device *device, void *output, const void *input, std::uint32_t frameCount);
            static void mixer_callback(ma_device *device, void *output, const void *input, std::uint32_t frameCount);
            static void rolling_recording_callback(ma_device *device, void *output, const void *input,
                                                   std::uint32_t frameCount);
            std::optional<std::shared_ptr<AudioMixer>> getMixer(const AudioDevice &);

          public:
            std::optional<PlayingSound> pause(const std::uint32_t &);
            std::optional<PlayingSound> resume(const std::uint32_t &);
            std::optional<PlayingSound> repeat(const std::uint32_t &, bool);
            std::optional<PlayingSound> seek(const std::uint32_t &, std::uint64_t);
            static double createRandomPitchFactor();
            std::optional<PlayingSound> play(const Objects::Sound &,
                                             const std::optional<AudioDevice> & = std::nullopt,
                                             const std::optional<double> &pitchFactor = std::nullopt);

            std::vector<AudioDevice> getAudioDevices();
            std::vector<Objects::PlayingSound> getPlayingSounds();
            bool startRollingRecording();
            void stopRollingRecording();
            bool isRollingRecording() const;
            bool isSavingRollingRecording() const;
            std::optional<std::string> saveRollingRecording(const std::filesystem::path &directory);

#if defined(_WIN32)
            std::optional<AudioDevice> getAudioDevice(const std::string &);
#endif

            void setup();
            void destroy();

            void stopAll();
            bool stop(const std::uint32_t &);

#if defined(__linux__)
            std::optional<AudioDevice> nullSink;
#endif
            AudioDevice defaultPlayback;
        };
    } // namespace Objects
} // namespace Soundux
