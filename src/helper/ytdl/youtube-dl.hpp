#pragma once
#include <json.hpp>
#include <optional>

#if defined(_WIN32)
#pragma push_macro("UNICODE")
#undef UNICODE
#endif
#include <process.hpp>
#if defined(_WIN32)
#pragma pop_macro("UNICODE")
#endif

#include <regex>
#include <string>
#include <vector>

namespace Soundux
{
    namespace Objects
    {
        class YoutubeDl
        {
            std::vector<std::string> downloader;
            std::string unavailableReason;
            static const std::regex urlRegex;
            std::optional<TinyProcessLib::Process> currentDownload;

          public:
            void setup();
            void killDownload();
            bool available() const;
            const std::string &missingDependencies() const { return unavailableReason; }
            bool download(const std::string &);
            std::optional<nlohmann::json> getInfo(const std::string &) const;
        };
    } // namespace Objects
} // namespace Soundux
