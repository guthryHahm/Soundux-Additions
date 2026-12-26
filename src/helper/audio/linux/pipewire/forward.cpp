#if defined(__linux__)
#include "forward.hpp"
#include <core/global/globals.hpp>
#include <dlfcn.h>
#include <exception>
#include <fancy.hpp>
#include <stdexcept>

template <typename T> void loadFunc(void *so, T &function, const std::string &name)
{
    function = reinterpret_cast<T>(dlsym(so, name.c_str()));

    if (function == nullptr)
    {
        throw std::runtime_error("Failed to load function " + name);
    }
}

bool Soundux::PipeWireApi::loadFilter()
{
    static auto *library = dlopen("libpipewire-0.3.so.0", RTLD_LAZY);
    if (!library)
        return false;
    try
    {
        loadFunc(library, filter_new_simple, "pw_filter_new_simple");
        loadFunc(library, filter_destroy, "pw_filter_destroy");
        loadFunc(library, filter_connect, "pw_filter_connect");
        loadFunc(library, filter_add_port, "pw_filter_add_port");
        loadFunc(library, filter_get_dsp_buffer, "pw_filter_get_dsp_buffer");
        loadFunc(library, thread_loop_new, "pw_thread_loop_new");
        loadFunc(library, thread_loop_get_loop, "pw_thread_loop_get_loop");
        loadFunc(library, thread_loop_start, "pw_thread_loop_start");
        loadFunc(library, thread_loop_stop, "pw_thread_loop_stop");
        loadFunc(library, thread_loop_destroy, "pw_thread_loop_destroy");
        return true;
    }
    catch (const std::exception &)
    {
        return false;
    }
}

bool Soundux::PipeWireApi::setup()
{
    auto *libpulse = dlopen("libpipewire-0.3.so.0", RTLD_LAZY);
    if (libpulse)
    {
        try
        {
#define stringify(what) #what
#define load(name) loadFunc(libpulse, name, stringify(pw_##name))
            load(init);
            load(context_new);
            load(main_loop_run);
            load(main_loop_new);
            load(proxy_destroy);
            load(main_loop_quit);
            load(properties_new);
            load(properties_set);
            load(context_connect);
            load(properties_setf);
            load(context_destroy);
            load(properties_free);
            load(core_disconnect);
            load(main_loop_destroy);
            load(main_loop_get_loop);
            load(proxy_add_listener);
            return true;
        }
        catch (std::exception &e)
        {
            Fancy::fancy.logTime().failure() << "Loading Functions failed: " << e.what() << std::endl;
        }
    }

    Fancy::fancy.logTime().failure() << "Failed to load pipewire" << std::endl;
    return false;
}

#endif