#pragma once

#include "ISOFASolver.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace sofasolver_loader
{
    // Resolves all symbols. Called once from initializePlugin.
    bool load(const wchar_t* dll_path);
    void unload();

    // Process-wide entries: the only SOFASolver.dll calls of the plugin besides the link registry. Every SOFA scene
    // belongs to an OzSim handle (OzSim.dll links SOFASolver.dll directly); the plugin never calls sofa_scene_*.
    extern decltype(&sofa_init)              init;
    extern decltype(&sofa_shutdown)          shutdown;
    extern decltype(&sofa_is_ready)          is_ready;
    extern decltype(&sofa_version)           version;

    // Solver links (process-wide registry of published surfaces, docs/theory/solver_links.rst). Optional
    // symbols: resolved without error when absent (an older SOFASolver.dll), link_available() tells whether all 7 exist.
    extern decltype(&sofa_link_publish)             link_publish;
    extern decltype(&sofa_link_acquire)             link_acquire;
    extern decltype(&sofa_link_snapshot_count)      link_snapshot_count;
    extern decltype(&sofa_link_snapshot_simulating) link_snapshot_simulating;
    extern decltype(&sofa_link_snapshot_surface)    link_snapshot_surface;
    extern decltype(&sofa_link_release)             link_release;
    extern decltype(&sofa_link_forget)              link_forget;
    bool link_available();
}
