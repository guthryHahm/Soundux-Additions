#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Soundux
{
    namespace Objects
    {
        class Hotkeys
        {
            std::thread listener;
            std::atomic<bool> kill = false;
            std::atomic<bool> notify = false;

            std::vector<int> pressedKeys;
            std::vector<int> keysToPress;
#if defined(_WIN32)
            std::thread keyPressThread;
            std::atomic<bool> shouldPressKeys = false;
#endif
#if defined(__linux__)
            struct Shortcut
            {
                std::string id, description, trigger;
                std::vector<int> keys;
                int layout = -1;
            };
            std::mutex portalMutex;
            std::vector<Shortcut> portalShortcuts;
            bool portalRefresh = false;
            void listenWayland();
#endif

          private:
            void listen();
            void activateKeys(const std::vector<int> &keys);
#if defined(__linux__)
            int getLayoutShortcut(int key) const;
#endif

          public:
            void init();
            void stop();
            void shouldNotify(bool);
#if defined(__linux__)
            static bool usesWayland();
            void configureWaylandShortcuts();
            void captureWaylandShortcut(const std::vector<std::string> &keys);
#endif

            void onKeyUp(int);
            void onKeyDown(int);

            void pressKeys(const std::vector<int> &);
            void releaseKeys(const std::vector<int> &);

            std::string getKeyName(const int &);
            std::string getKeySequence(const std::vector<int> &);
        };
    } // namespace Objects
} // namespace Soundux
