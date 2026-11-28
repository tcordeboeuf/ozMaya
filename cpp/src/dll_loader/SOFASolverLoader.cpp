#include "dll_loader/SOFASolverLoader.h"

#include <maya/MGlobal.h>

#include <type_traits>

namespace sofasolver_loader
{
    static HMODULE s_handle = nullptr;

    decltype(&sofa_init)              init              = nullptr;
    decltype(&sofa_shutdown)          shutdown          = nullptr;
    decltype(&sofa_is_ready)          is_ready          = nullptr;
    decltype(&sofa_version)           version           = nullptr;

    decltype(&sofa_link_publish)             link_publish = nullptr;
    decltype(&sofa_link_acquire)             link_acquire = nullptr;
    decltype(&sofa_link_snapshot_count)      link_snapshot_count = nullptr;
    decltype(&sofa_link_snapshot_simulating) link_snapshot_simulating = nullptr;
    decltype(&sofa_link_snapshot_surface)    link_snapshot_surface = nullptr;
    decltype(&sofa_link_release)             link_release = nullptr;
    decltype(&sofa_link_forget)              link_forget = nullptr;


    bool link_available()
    {
        return link_publish && link_acquire && link_snapshot_count && link_snapshot_simulating && link_snapshot_surface
            && link_release && link_forget;
    }

    static bool resolve_symbol(HMODULE h, void** out_ptr, const char* sym_name)
    {
        FARPROC proc = GetProcAddress(h, sym_name);
        if (!proc)
        {
            MGlobal::displayError(MString("[FEMSolver] SOFASolver: missing symbol: ") + sym_name);
            return false;
        }
        *out_ptr = reinterpret_cast<void*>(proc);
        return true;
    }

    template <class F>
    static bool resolve(F& fn, const char* sym_name) { return resolve_symbol(s_handle, reinterpret_cast<void**>(&fn), sym_name); }

    bool load(const wchar_t* dll_path)
    {
        s_handle = LoadLibraryExW(dll_path, nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!s_handle)
        {
            MGlobal::displayError(MString("[FEMSolver] SOFASolver.dll not found: ")
                                  + (int)GetLastError());
            return false;
        }

        // the process-wide entries are required (the plugin and SOFASolver.dll ship together)
        const bool ok = resolve(init, "sofa_init") && resolve(shutdown, "sofa_shutdown") && resolve(is_ready, "sofa_is_ready")
            && resolve(version, "sofa_version");
        if (!ok)
        {
            MGlobal::displayError("[FEMSolver] SOFASolver.dll is older than this plugin: reinstall the package");
            FreeLibrary(s_handle);
            s_handle = nullptr;
            return false;
        }

        // optional symbols (solver links): absent in an older DLL, no error, link_available() stays false
        auto optional = [&](auto& fn, const char* name) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(s_handle, name)); };
        optional(link_publish, "sofa_link_publish");
        optional(link_acquire, "sofa_link_acquire");
        optional(link_snapshot_count, "sofa_link_snapshot_count");
        optional(link_snapshot_simulating, "sofa_link_snapshot_simulating");
        optional(link_snapshot_surface, "sofa_link_snapshot_surface");
        optional(link_release, "sofa_link_release");
        optional(link_forget, "sofa_link_forget");

        // Pinned: never unloaded, even by unload() or unloadPlugin. SOFA keeps pointers into this image (object factory,
        // type registry): a reload of another build would run freed code. Replacing SOFASolver.dll needs a Maya restart.
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(init), &pinned);

        MGlobal::displayInfo(MString("[FEMSolver] SOFASolver.dll loaded — version=") + version());
        return true;
    }

    void unload()
    {
        if (s_handle)
        {
            FreeLibrary(s_handle);
            s_handle = nullptr;
            init = nullptr; shutdown = nullptr; is_ready = nullptr; version = nullptr;
            link_publish = nullptr; link_acquire = nullptr; link_snapshot_count = nullptr; link_snapshot_simulating = nullptr;
            link_snapshot_surface = nullptr; link_release = nullptr; link_forget = nullptr;
        }
    }
}
