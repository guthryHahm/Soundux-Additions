#pragma once
#include <tray.hpp>
#include <ui/ui.hpp>
#include <webview.hpp>
#include <atomic>

namespace Soundux
{
    namespace Objects
    {
        class WebView : public Window
        {
          private:
            std::shared_ptr<Tray::Tray> tray;
            std::shared_ptr<Webview::Window> webview;
            std::atomic<bool> webviewRunning = false;
            std::atomic<bool> webviewLoaded = false;
            std::atomic<bool> capturingRandomPitchHotkey = false;
            std::atomic<bool> capturingRollingRecordingHotkey = false;

            bool onClose();
            void exposeFunctions();
            void onResize(int, int);

            void setupTray();
            void fetchTranslations();
            void updateHotkeyLayoutUi();
            std::string getRandomPitchHotkeySequence() const;
            std::string getRollingRecordingHotkeySequence() const;

            void onAllSoundsFinished() override;
            Settings changeSettings(Settings newSettings) override;

          public:
            void show() override;
            void setup() override;
            void mainLoop() override;
            void onSoundFinished(const PlayingSound &sound) override;
            void onHotKeyReceived(const std::vector<int> &keys) override;

            void onAdminRequired() override;
#if defined(__linux__)
            void onOutputsChanged() override;
#endif
            void onSettingsChanged() override;
            void onSwitchOnConnectDetected(bool state) override;
            void onError(const Enums::ErrorCode &error) override;
            void onSoundPlayed(const PlayingSound &sound) override;
            void onSoundProgressed(const PlayingSound &sound) override;
            void onDownloadProgressed(float progress, const std::string &eta) override;
        };
    } // namespace Objects
} // namespace Soundux
