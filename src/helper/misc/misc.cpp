#include "misc.hpp"
#include "mounts.hpp"
#include <chrono>
#include <cstdlib>
#include <exception>
#include <fancy.hpp>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>

#pragma push_macro("UNICOCDE")
#undef UNICODE
#include <process.hpp>
#pragma pop_macro("UNICOCDE")

#include <regex>
#include <system_error>

#if defined(_WIN32)
#include <Windows.h>
#include <shellapi.h>
#include <stringapiset.h>
#elif defined(__linux__)
#include <gio/gio.h>
#endif

namespace Soundux
{
    void Helpers::logTiming(const std::string &message)
    {
        static std::mutex mutex;
        std::lock_guard<std::mutex> lock(mutex);

        try
        {
#if defined(_WIN32)
            char *buffer = nullptr;
            std::size_t size = 0;
            std::filesystem::path path = "soundux-timing.log";
            if (_dupenv_s(&buffer, &size, "APPDATA") == 0 && buffer)
            {
                path = std::filesystem::path(buffer) / "Soundux" / "timing.log";
                free(buffer);
            }
#else
            std::filesystem::path path = "soundux-timing.log";
#endif
            if (path.has_parent_path())
            {
                std::filesystem::create_directories(path.parent_path());
            }

            std::ofstream stream(path, std::ios::app);
            stream << message << std::endl;
        }
        catch (...)
        {
        }
    }

    bool Helpers::run(const std::string &command)
    {
        TinyProcessLib::Process process(command);
        return process.get_exit_status() == 0;
    }
    std::pair<std::string, bool> Helpers::getResultCompact(const std::string &command)
    {
        std::string result;

        TinyProcessLib::Process process(
            command, "", [&](const char *data, std::size_t dataLen) { result += std::string(data, dataLen); });

        return std::make_pair(result, process.get_exit_status() == 0);
    }
    std::pair<std::vector<std::string>, bool> Helpers::getResult(const std::string &command)
    {
        std::stringstream result{};

        TinyProcessLib::Process process(
            command, "", [&](const char *data, std::size_t dataLen) { result << std::string(data, dataLen); });
        auto success = process.get_exit_status() == 0;

        std::vector<std::string> rtn;
        for (std::string line; std::getline(result, line, '\n');)
            rtn.emplace_back(line);

        return std::make_pair(rtn, success);
    }
#if defined(_WIN32)
    std::wstring Helpers::widen(const std::string &s)
    {
        int wsz = MultiByteToWideChar(65001, 0, s.c_str(), -1, nullptr, 0);
        if (!wsz)
            return {};

        std::wstring out(wsz, 0);
        out.resize(wsz - 1);

        MultiByteToWideChar(65001, 0, s.c_str(), -1, &out[0], wsz);
        return out;
    }
    std::string Helpers::narrow(const std::wstring &s)
    {
        int wsz = WideCharToMultiByte(65001, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);

        if (!wsz)
            return {};

        std::string out(wsz, 0);
        out.resize(wsz - 1);

        WideCharToMultiByte(65001, 0, s.c_str(), -1, &out[0], wsz, nullptr, nullptr);
        return out;
    }
#endif
    bool Helpers::deleteFile(const std::string &path, bool trash)
    {
#if defined(__linux__)
        if (!Helpers::mountAvailable(std::filesystem::path(path).parent_path()))
            return false;
#endif
        if (!trash)
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);

            if (ec)
            {
                Fancy::fancy.logTime().failure() << "Failed to delete file " << path << " error: " << ec.message()
                                                 << "(" << ec.value() << ")" << std::endl;
                return false;
            }
            return true;
        }
#if defined(__linux__)
        // GIO chooses the trash on the file's own mount and writes its restore metadata.
        GFile *file = g_file_new_for_path(path.c_str());
        GError *error = nullptr;
        const bool moved = g_file_trash(file, nullptr, &error);
        g_object_unref(file);
        if (error)
        {
            Fancy::fancy.logTime().failure() << "Failed to trash " << path << ": " << error->message << std::endl;
            g_error_free(error);
        }
        return moved;
#else
        auto filePath = std::filesystem::canonical(widen(path));

        SHFILEOPSTRUCTW operation{};
        operation.pTo = nullptr;
        operation.hwnd = nullptr;
        operation.wFunc = FO_DELETE;

        auto temp = (filePath.wstring() + L'\0');
        operation.pFrom = temp.c_str();

        operation.fFlags = FOF_ALLOWUNDO | FOF_NOERRORUI | FOF_NOCONFIRMATION | FOF_SILENT;

        auto res = SHFileOperationW(&operation);
        if (res != 0)
        {
            Fancy::fancy.logTime().failure() << "Failed to move file to trash (" << res << ")" << std::endl;
            return false;
        }

        return true;
#endif
    }
} // namespace Soundux
