#pragma once

// Runtime loader of the Oz geometry DLLs (docs/theory/fat.rst): OzFatProject, OzRetopo, OzFatTools, each
// optional (a missing DLL = a warning, its features report an error). Every library exists on the CPU; a GPU variant
// of the same C ABI (<Lib>GPU.dll) is loaded on the first request for it and used when available, else the CPU one
// (warning once per library).

#include "OzFatProject.h"
#include "OzRetopo.h"
#include "OzFatTools.h"

#include <filesystem>

namespace oz_geom_loader
{
    struct FatProjectApi
    {
        decltype(&oz_fat_project_default_params)  default_params  = nullptr;
        decltype(&oz_fat_project)                 project         = nullptr;
        decltype(&oz_fat_project_context_create)  context_create  = nullptr;
        decltype(&oz_fat_project_context_destroy) context_destroy = nullptr;
        decltype(&oz_fat_project_cached)          project_cached  = nullptr;
        decltype(&oz_fat_project_backend_info)    backend_info    = nullptr;
        bool gpu = false;
    };

    struct RetopoApi
    {
        decltype(&oz_remesh_default_params) default_params      = nullptr;
        decltype(&oz_remesh_fixed_border)   remesh_fixed_border = nullptr;
        decltype(&oz_retopo_apply)          retopo_apply        = nullptr;
        decltype(&oz_free_remesh_result)    free_remesh_result  = nullptr;
        decltype(&oz_mirror_vertex_map)     mirror_vertex_map   = nullptr;
        decltype(&oz_detect_symmetry)       detect_symmetry     = nullptr;
        decltype(&oz_anchor_interpolate)    anchor_interpolate  = nullptr;
        decltype(&oz_anchor_heaviest)       anchor_heaviest     = nullptr;
        decltype(&oz_uv_seam_edges)         uv_seam_edges       = nullptr;
        decltype(&oz_retopo_backend_info)   backend_info        = nullptr;
        bool gpu = false;
    };

    struct FatToolsApi
    {
        decltype(&oz_closest_point_map)              closest_point_map           = nullptr;
        decltype(&oz_point_map_apply)                point_map_apply             = nullptr;
        decltype(&oz_closest_distances)              closest_distances           = nullptr;
        decltype(&oz_pull_back)                      pull_back                   = nullptr;
        decltype(&oz_fat_auto_attach_default_params) auto_attach_default_params  = nullptr;
        decltype(&oz_fat_target_hit_count)           target_hit_count            = nullptr;
        decltype(&oz_fat_auto_attach_weights)        auto_attach_weights         = nullptr;
        decltype(&oz_mesh_edge_table)                mesh_edge_table             = nullptr;
        decltype(&oz_mesh_cut_regions)               mesh_cut_regions            = nullptr;
        decltype(&oz_fat_tools_backend_info)         backend_info                = nullptr;
        bool gpu = false;
    };

    // Loads the CPU DLLs found in bin_dir (called once from initializePlugin; a missing one is a warning)
    void load(const std::filesystem::path& bin_dir);
    void unload();

    // The function table for a backend and a problem size (vertices or queries): the GPU variant when asked for (or
    // auto above the library threshold) and available, else the CPU one. nullptr when the CPU DLL is missing.
    const FatProjectApi* fat_project(OzBackend backend = OZ_BACKEND_CPU, long long problem_size = 0);
    const RetopoApi*     retopo(OzBackend backend = OZ_BACKEND_CPU, long long problem_size = 0);
    const FatToolsApi*   fat_tools(OzBackend backend = OZ_BACKEND_CPU, long long problem_size = 0);

    // "cpu" / "gpu" / "auto" (case sensitive); an empty or unknown string gives the default backend: the
    // OZ_GEOM_BACKEND environment variable, else cpu. ok (optional) = false for an unknown non empty string.
    OzBackend backend_from_string(const char* name, bool* ok = nullptr);
    const char* backend_name(OzBackend backend);
    OzBackend default_backend();
}
