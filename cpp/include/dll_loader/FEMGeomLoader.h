#pragma once

#include "FEMGeom.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace femgeom_loader
{
    // Resolves all symbols. Called once from initializePlugin.
    bool load(const wchar_t* dll_path);
    void unload();

    // Pointeurs resolus
    extern decltype(&fem_tetrahedralize)              tetrahedralize;
    extern decltype(&fem_free_tet_result)             free_tet_result;
    extern decltype(&fem_attach_closest_points)       attach_closest_points;
    extern decltype(&fem_free_attach_result)          free_attach_result;
    extern decltype(&fem_attach_closest_triangles)    attach_closest_triangles;
    extern decltype(&fem_free_attach_tri_result)      free_attach_tri_result;
    extern decltype(&fem_attach_pairs)                attach_pairs;          // tAttachment: complete pairs
    extern decltype(&fem_free_attach_pairs_result)    free_attach_pairs_result;
    extern decltype(&fem_version)                     version;

    // Optional — nullptr if DLL too old (non-fatal)
    extern decltype(&fem_tetrahedralize_adaptive)     tetrahedralize_adaptive;
    extern decltype(&fem_tetrahedralize_lattice)      tetrahedralize_lattice;
    extern decltype(&fem_tetrahedralize_lattice_cover) tetrahedralize_lattice_cover;
    // Fat layer (tFat, optional): lattice with fat mode / clip planes, inner-outer geometry
    extern decltype(&fem_tetrahedralize_lattice_fat)  tetrahedralize_lattice_fat;
    extern decltype(&fem_fat_geometry)                fat_geometry;
    extern decltype(&fem_cut_fat_tets)                cut_fat_tets;
    extern decltype(&fem_split_fat_tets)              split_fat_tets;
    extern decltype(&fem_tetrahedralize_regions)      tetrahedralize_regions;
    // Tissue cut by edge loops (tTets.cut[], optional): sheet of the loops, regions
    extern decltype(&fem_cut_loop_sheet)              cut_loop_sheet;
    extern decltype(&fem_free_cut_sheet)              free_cut_sheet;

    // Meshing tools (optional): user tet mesh, Delaunay tet mesher, isosurface remesher
    extern decltype(&fem_tet_from_user_mesh)          tet_from_user_mesh;
    extern decltype(&fem_delaunay_tet_mesh)           delaunay_tet_mesh;
    extern decltype(&fem_iso_mesh)                    iso_mesh;
    extern decltype(&fem_free_surface_result)         free_surface_result;
    // Backend of the tet volume fractions (optional, newer DLL)
    extern decltype(&fem_set_thread_backend)          set_thread_backend;
    extern decltype(&fem_last_fraction_backend)       last_fraction_backend;
}
