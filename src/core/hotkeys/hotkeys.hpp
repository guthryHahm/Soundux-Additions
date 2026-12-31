#pragma once
#include <atomic>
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

          private:
            void listen();

          public:
#if defined(__linux__)
            bool useWayland() const;
            void startWayland();
            void stopWayland();
            void stopSharing(bool recover = true);
            std::string waylandName(int) const;
            void activateShortcut(const std::vector<int> &);
#endif
            void init();
            void stop();
            void shouldNotify(bool);

            void onKeyUp(int);
            void onKeyDown(int);

            void pressKeys(const std::vector<int> &);
            void releaseKeys(const std::vector<int> &);

            std::string getKeyName(const int &);
            std::string getKeySequence(const std::vector<int> &);
        };
    } // namespace Objects
} // namespace Soundux