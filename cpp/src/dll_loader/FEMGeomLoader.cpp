#include "dll_loader/FEMGeomLoader.h"

#include <maya/MGlobal.h>

namespace femgeom_loader
{
    static HMODULE s_handle = nullptr;

    decltype(&fem_tetrahedralize)           tetrahedralize           = nullptr;
    decltype(&fem_free_tet_result)          free_tet_result          = nullptr;
    decltype(&fem_attach_closest_points)    attach_closest_points    = nullptr;
    decltype(&fem_free_attach_result)       free_attach_result       = nullptr;
    decltype(&fem_attach_closest_triangles) attach_closest_triangles = nullptr;
    decltype(&fem_free_attach_tri_result)   free_attach_tri_result   = nullptr;
    decltype(&fem_attach_pairs)             attach_pairs             = nullptr;
    decltype(&fem_free_attach_pairs_result) free_attach_pairs_result = nullptr;
    decltype(&fem_version)                  version                  = nullptr;
    decltype(&fem_tetrahedralize_adaptive)  tetrahedralize_adaptive  = nullptr;
    decltype(&fem_tetrahedralize_lattice)   tetrahedralize_lattice   = nullptr;
    decltype(&fem_tetrahedralize_lattice_cover) tetrahedralize_lattice_cover = nullptr;
    decltype(&fem_tetrahedralize_lattice_fat) tetrahedralize_lattice_fat = nullptr;
    decltype(&fem_fat_geometry)             fat_geometry             = nullptr;
    decltype(&fem_cut_fat_tets)             cut_fat_tets             = nullptr;
    decltype(&fem_split_fat_tets)           split_fat_tets           = nullptr;
    decltype(&fem_tetrahedralize_regions)   tetrahedralize_regions   = nullptr;
    decltype(&fem_cut_loop_sheet)           cut_loop_sheet           = nullptr;
    decltype(&fem_free_cut_sheet)           free_cut_sheet           = nullptr;
    decltype(&fem_tet_from_user_mesh)       tet_from_user_mesh       = nullptr;
    decltype(&fem_delaunay_tet_mesh)        delaunay_tet_mesh        = nullptr;
    decltype(&fem_iso_mesh)                 iso_mesh                 = nullptr;
    decltype(&fem_free_surface_result)      free_surface_result      = nullptr;
    decltype(&fem_set_thread_backend)       set_thread_backend       = nullptr;
    decltype(&fem_last_fraction_backend)    last_fraction_backend    = nullptr;

    static bool resolve_symbol(HMODULE h, void** out_ptr, const char* sym_name)
    {
        FARPROC proc = GetProcAddress(h, sym_name);
        if (!proc)
        {
            MGlobal::displayError(MString("[FEMSolver] FEMGeom: missing symbol: ") + sym_name);
            return false;
        }
        *out_ptr = reinterpret_cast<void*>(proc);
        return true;
    }

    bool load(const wchar_t* dll_path)
    {
        s_handle = LoadLibraryExW(dll_path, nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!s_handle)
        {
            MGlobal::displayError(MString("[FEMSolver] FEMGeom.dll not found: ")
                                  + (int)GetLastError());
            return false;
        }

        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&tetrahedralize),           "fem_tetrahedralize"))           { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&free_tet_result),          "fem_free_tet_result"))          { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&attach_closest_points),    "fem_attach_closest_points"))    { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&free_attach_result),       "fem_free_attach_result"))       { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&attach_closest_triangles), "fem_attach_closest_triangles")) { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&free_attach_tri_result),   "fem_free_attach_tri_result"))   { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&attach_pairs),             "fem_attach_pairs"))             { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&free_attach_pairs_result), "fem_free_attach_pairs_result")) { FreeLibrary(s_handle); s_handle = nullptr; return false; }
        if (!resolve_symbol(s_handle, reinterpret_cast<void**>(&version),                  "fem_version"))                  { FreeLibrary(s_handle); s_handle = nullptr; return false; }

        // Optional symbol — non-fatal (absent in older DLL)
        FARPROC opt_proc = GetProcAddress(s_handle, "fem_tetrahedralize_adaptive");
        if (opt_proc)
            tetrahedralize_adaptive = reinterpret_cast<decltype(&fem_tetrahedralize_adaptive)>(opt_proc);
        else
            MGlobal::displayWarning("[FEMSolver] FEMGeom.dll: fem_tetrahedralize_adaptive absent — BCC algo unavailable");

        opt_proc = GetProcAddress(s_handle, "fem_tetrahedralize_lattice");
        if (opt_proc)
            tetrahedralize_lattice = reinterpret_cast<decltype(&fem_tetrahedralize_lattice)>(opt_proc);
        else
            MGlobal::displayWarning("[FEMSolver] FEMGeom.dll: fem_tetrahedralize_lattice absent — BCC lattice unavailable");
        tetrahedralize_lattice_cover = reinterpret_cast<decltype(&fem_tetrahedralize_lattice_cover)>(
            GetProcAddress(s_handle, "fem_tetrahedralize_lattice_cover"));

        // Fat layer (optional, non-fatal: tFat falls back to no fat mode)
        tetrahedralize_lattice_fat = reinterpret_cast<decltype(&fem_tetrahedralize_lattice_fat)>(GetProcAddress(s_handle, "fem_tetrahedralize_lattice_fat"));
        fat_geometry               = reinterpret_cast<decltype(&fem_fat_geometry)>(GetProcAddress(s_handle, "fem_fat_geometry"));
        cut_fat_tets               = reinterpret_cast<decltype(&fem_cut_fat_tets)>(GetProcAddress(s_handle, "fem_cut_fat_tets"));
        split_fat_tets             = reinterpret_cast<decltype(&fem_split_fat_tets)>(GetProcAddress(s_handle, "fem_split_fat_tets"));
        tetrahedralize_regions     = reinterpret_cast<decltype(&fem_tetrahedralize_regions)>(
            GetProcAddress(s_handle, "fem_tetrahedralize_regions"));
        cut_loop_sheet             = reinterpret_cast<decltype(&fem_cut_loop_sheet)>(GetProcAddress(s_handle, "fem_cut_loop_sheet"));
        free_cut_sheet             = reinterpret_cast<decltype(&fem_free_cut_sheet)>(GetProcAddress(s_handle, "fem_free_cut_sheet"));
        if (!tetrahedralize_lattice_fat || !fat_geometry)
            MGlobal::displayWarning("[FEMSolver] FEMGeom.dll: fat layer functions absent (tFat unavailable)");

        // Meshing tools (optional, non-fatal)
        tet_from_user_mesh  = reinterpret_cast<decltype(&fem_tet_from_user_mesh)>(GetProcAddress(s_handle, "fem_tet_from_user_mesh"));
        delaunay_tet_mesh   = reinterpret_cast<decltype(&fem_delaunay_tet_mesh)>(GetProcAddress(s_handle, "fem_delaunay_tet_mesh"));
        iso_mesh            = reinterpret_cast<decltype(&fem_iso_mesh)>(GetProcAddress(s_handle, "fem_iso_mesh"));
        free_surface_result = reinterpret_cast<decltype(&fem_free_surface_result)>(GetProcAddress(s_handle, "fem_free_surface_result"));
        set_thread_backend    = reinterpret_cast<decltype(&fem_set_thread_backend)>(GetProcAddress(s_handle, "fem_set_thread_backend"));
        last_fraction_backend = reinterpret_cast<decltype(&fem_last_fraction_backend)>(GetProcAddress(s_handle, "fem_last_fraction_backend"));
        if (!tet_from_user_mesh || !delaunay_tet_mesh || !iso_mesh || !free_surface_result)
            MGlobal::displayWarning("[FEMSolver] FEMGeom.dll: meshing tools absent (user tet mesh, iso mesh, Delaunay)");

        MGlobal::displayInfo(MString("[FEMSolver] FEMGeom.dll loaded — version=") + version());
        return true;
    }

    void unload()
    {
        if (s_handle)
        {
            FreeLibrary(s_handle);
            s_handle              = nullptr;
            tetrahedralize           = nullptr;
            free_tet_result          = nullptr;
            attach_closest_points    = nullptr;
            free_attach_result       = nullptr;
            attach_closest_triangles = nullptr;
            free_attach_tri_result   = nullptr;
            attach_pairs             = nullptr;
            free_attach_pairs_result = nullptr;
            version                  = nullptr;
            tetrahedralize_adaptive  = nullptr;
            tetrahedralize_lattice   = nullptr;
            tetrahedralize_lattice_cover = nullptr;
            tetrahedralize_lattice_fat = nullptr;
            fat_geometry             = nullptr;
            cut_fat_tets             = nullptr;
            split_fat_tets           = nullptr;
            tetrahedralize_regions   = nullptr;
            cut_loop_sheet           = nullptr;
            free_cut_sheet           = nullptr;
            tet_from_user_mesh       = nullptr;
            delaunay_tet_mesh        = nullptr;
            iso_mesh                 = nullptr;
            free_surface_result      = nullptr;
            set_thread_backend       = nullptr;
            last_fraction_backend    = nullptr;
        }
    }
}
