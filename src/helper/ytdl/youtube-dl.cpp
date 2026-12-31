#include "youtube-dl.hpp"
#include <core/global/globals.hpp>
#include <fancy.hpp>
#include <helper/misc/mounts.hpp>
#if defined(__linux__)
#include <glib.h>
#endif
#include <optional>

namespace Soundux::Objects
{
    namespace
    {
        using Arguments = std::vector<std::string>;

        // TinyProcessLib uses execv on Linux and joins arguments on Windows.
        std::string argument(const std::string &value)
        {
#if defined(_WIN32)
            return "\"" + value + "\"";
#else
            return value;
#endif
        }

        Arguments probe(const char *name, const char *versionFlag)
        {
            std::string executable = name;
#if defined(__linux__)
            auto *path = g_find_program_in_path(name);
            if (!path)
                return {};
            executable = path;
            g_free(path);
#endif
            auto discard = [](const char *, std::size_t) {};
            TinyProcessLib::Process process(Arguments{executable, versionFlag}, "", discard, discard);
            if (process.get_exit_status() != 0)
                return {};
            return {executable};
        }
    } // namespace

    const std::regex YoutubeDl::urlRegex(
        R"(https?://[-a-zA-Z0-9._]+(?::[0-9]{1,5})?(?:[/?#][^\s"]*)?)");

    void YoutubeDl::setup()
    {
        downloader = probe("yt-dlp", "--version");
        if (downloader.empty())
            downloader = probe("youtube-dl", "--version");
#if defined(__linux__)
        else if (!probe("node", "--version").empty())
            downloader.insert(downloader.end(), {"--js-runtimes", "node"});
#else
        else
            downloader.insert(downloader.end(), {"--compat-options", "youtube-dl"});
#endif

        const bool ffmpeg = !probe("ffmpeg", "-version").empty();
        unavailableReason.clear();
        if (downloader.empty())
            unavailableReason = "Install yt-dlp or youtube-dl";
        if (!ffmpeg)
            unavailableReason += unavailableReason.empty() ? "Install FFmpeg" : " and FFmpeg";
        if (!available())
        {
            unavailableReason += " and restart Soundux+.";
            Fancy::fancy.logTime().warning() << unavailableReason << std::endl;
        }
        else
            Fancy::fancy.logTime().message() << "Downloader ready: " << downloader.front() << std::endl;
    }
    std::optional<nlohmann::json> YoutubeDl::getInfo(const std::string &url) const
    {
        if (!available())
        {
            return std::nullopt;
        }

        if (!std::regex_match(url, urlRegex))
        {
            Fancy::fancy.logTime().warning() << "Bad url " >> url << std::endl;
            return std::nullopt;
        }

        auto args = downloader;
        args.insert(args.end(), {"--no-playlist", "--dump-json", argument(url)});
        std::string result;
        TinyProcessLib::Process info(args, "", [&](const char *data, std::size_t size) { result.append(data, size); });
        if (info.get_exit_status() == 0)
        {
            auto json = nlohmann::json::parse(result, nullptr, false);
            if (json.is_discarded())
            {
                Fancy::fancy.logTime().warning() << "Failed to parse downloader information" << std::endl;
                Globals::gGui->onError(Enums::ErrorCode::YtdlInvalidJson);
                return std::nullopt;
            }

            nlohmann::json j;
            if (json.find("thumbnails") != json.end())
            {
                j["thumbnails"] = json.at("thumbnails");
            }
            if (json.find("title") != json.end())
            {
                j["title"] = json.at("title");
            }
            if (json.find("uploader") != json.end())
            {
                j["uploader"] = json.at("uploader");
            }

            return j;
        }

        Fancy::fancy.logTime().warning() << "Failed to get media information" << std::endl;
        Globals::gGui->onError(Enums::ErrorCode::YtdlInformationUnknown);
        return std::nullopt;
    }
    bool YoutubeDl::download(const std::string &url)
    {
        if (!available())
        {
            Globals::gGui->onError(Enums::ErrorCode::YtdlNotFound);
            return false;
        }

        if (currentDownload)
        {
            killDownload();
        }

        if (!std::regex_match(url, urlRegex))
        {
            Fancy::fancy.logTime().warning() << "Bad url " >> url << std::endl;
            Globals::gGui->onError(Enums::ErrorCode::YtdlInvalidUrl);
            return false;
        }

        auto currentTab = Globals::gData.getTab(Globals::gSettings.selectedTab);

        if (currentTab)
        {
            if (currentDownload)
            {
                currentDownload->kill();
                currentDownload.reset();
            }

            std::error_code error;
            if (!std::filesystem::is_directory(currentTab->path, error) || !Helpers::mountAvailable(currentTab->path))
            {
                Globals::gGui->onError(Enums::ErrorCode::TabDoesNotExist);
                return false;
            }
            auto args = downloader;
            if (std::filesystem::path(args.front()).stem() == "yt-dlp")
                args.insert(args.end(), {"--windows-filenames", "--trim-filenames", "180"});
            else
                args.emplace_back("--restrict-filenames");
            args.insert(args.end(), {"--no-playlist", "--extract-audio", "--audio-format", "mp3", "--no-mtime",
                                     "--newline", "-o", argument(currentTab->path + "/%(title)s.%(ext)s"), argument(url)});
            currentDownload.emplace(args, "", [](const char *rawData, std::size_t dataLen) {
                std::string data(rawData, dataLen);
                static const std::regex progressRegex(R"(([0-9]+(?:\.[0-9]+)?)%.*ETA ([0-9:]+))");
                std::smatch match;
                if (std::regex_search(data, match, progressRegex))
                    Globals::gGui->onDownloadProgressed(std::stof(match[1]), match[2]);
            });

            Fancy::fancy.logTime().success() << "Started download of " >> url << std::endl;
            auto rtn = currentDownload->get_exit_status() == 0;
            currentDownload.reset();
            return rtn;
        }

        Globals::gGui->onError(Enums::ErrorCode::TabDoesNotExist);
        return false;
    }
    void YoutubeDl::killDownload()
    {
        if (currentDownload)
        {
            int status = -1;
            while (!currentDownload->try_get_exit_status(status))
            {
                currentDownload->kill();
            }
            currentDownload.reset();
            Fancy::fancy.logTime().success() << "Killing download, process exited with " >> status << std::endl;
        }
    }
    bool YoutubeDl::available() const
    {
        return !downloader.empty() && unavailableReason.empty();
    }
} // namespace Soundux::Objects
