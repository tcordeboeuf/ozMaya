#include "dll_loader/OzGeomLoader.h"
#include "FEMLog.h"

#include "OzDynLib.h"
#include <string>

#include <maya/MGlobal.h>

#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>

namespace oz_geom_loader
{
    namespace
    {
        // Problem size (vertices / queries) from which auto picks the GPU variant of each library, from the GPU study
        // (docs/theory/fat.rst). LLONG_MAX: auto never picks the GPU.
        constexpr long long kAutoGpuFatProject = LLONG_MAX;
        constexpr long long kAutoGpuRetopo     = LLONG_MAX;
        constexpr long long kAutoGpuFatTools   = LLONG_MAX;

        std::filesystem::path s_binDir;

        template <class Api>
        struct Library
        {
            const char*    file = nullptr;   // base name: oz_dl::lib_file(file) is the library
            const char*    name = nullptr;
            oz_dl::Handle        handle = nullptr;
            bool           tried = false;   // GPU variant: load attempted
            bool           warned = false;  // GPU fallback warning given
            Api            api;
            bool           ok = false;
        };

        Library<FatProjectApi> s_fatProject{"OzFatProject", "OzFatProject"};
        Library<RetopoApi>     s_retopo{"OzRetopo", "OzRetopo"};
        Library<FatToolsApi>   s_fatTools{"OzFatTools", "OzFatTools"};
        Library<FatProjectApi> s_fatProjectGpu{"OzFatProjectGPU", "OzFatProjectGPU"};
        Library<RetopoApi>     s_retopoGpu{"OzRetopoGPU", "OzRetopoGPU"};
        Library<FatToolsApi>   s_fatToolsGpu{"OzFatToolsGPU", "OzFatToolsGPU"};

        template <class F>
        bool sym(oz_dl::Handle h, F& out, const char* name)
        {
            out = reinterpret_cast<F>(oz_dl::sym(h, name));
            return out != nullptr;
        }

        bool resolve(oz_dl::Handle h, FatProjectApi& a)
        {
            bool ok = sym(h, a.default_params, "oz_fat_project_default_params");
            ok = sym(h, a.project, "oz_fat_project") && ok;
            ok = sym(h, a.context_create, "oz_fat_project_context_create") && ok;
            ok = sym(h, a.context_destroy, "oz_fat_project_context_destroy") && ok;
            ok = sym(h, a.project_cached, "oz_fat_project_cached") && ok;
            ok = sym(h, a.backend_info, "oz_fat_project_backend_info") && ok;
            return ok;
        }

        bool resolve(oz_dl::Handle h, RetopoApi& a)
        {
            bool ok = sym(h, a.default_params, "oz_remesh_default_params");
            ok = sym(h, a.remesh_fixed_border, "oz_remesh_fixed_border") && ok;
            ok = sym(h, a.retopo_apply, "oz_retopo_apply") && ok;
            ok = sym(h, a.free_remesh_result, "oz_free_remesh_result") && ok;
            ok = sym(h, a.mirror_vertex_map, "oz_mirror_vertex_map") && ok;
            ok = sym(h, a.detect_symmetry, "oz_detect_symmetry") && ok;
            ok = sym(h, a.anchor_interpolate, "oz_anchor_interpolate") && ok;
            ok = sym(h, a.anchor_heaviest, "oz_anchor_heaviest") && ok;
            ok = sym(h, a.uv_seam_edges, "oz_uv_seam_edges") && ok;
            ok = sym(h, a.backend_info, "oz_retopo_backend_info") && ok;
            return ok;
        }

        bool resolve(oz_dl::Handle h, FatToolsApi& a)
        {
            bool ok = sym(h, a.closest_point_map, "oz_closest_point_map");
            ok = sym(h, a.point_map_apply, "oz_point_map_apply") && ok;
            ok = sym(h, a.closest_distances, "oz_closest_distances") && ok;
            ok = sym(h, a.pull_back, "oz_pull_back") && ok;
            ok = sym(h, a.auto_attach_default_params, "oz_fat_auto_attach_default_params") && ok;
            ok = sym(h, a.target_hit_count, "oz_fat_target_hit_count") && ok;
            ok = sym(h, a.auto_attach_weights, "oz_fat_auto_attach_weights") && ok;
            ok = sym(h, a.mesh_edge_table, "oz_mesh_edge_table") && ok;
            ok = sym(h, a.mesh_cut_regions, "oz_mesh_cut_regions") && ok;
            ok = sym(h, a.backend_info, "oz_fat_tools_backend_info") && ok;
            return ok;
        }

        template <class Api>
        bool open(Library<Api>& lib, bool gpu, std::string& why)
        {
            lib.tried = true;
            const std::filesystem::path path = s_binDir / oz_dl::lib_file(lib.file);
            lib.handle = oz_dl::open(oz_dl::utf8(path), oz_dl::Search::Default);
            if (!lib.handle)
            {
                why = std::string(lib.name) + ".dll not found (" + oz_dl::last_error() + ")";
                return false;
            }
            if (!resolve(lib.handle, lib.api))
            {
                why = std::string(lib.name) + ".dll: missing symbols (too old)";
                oz_dl::close(lib.handle);
                lib.handle = nullptr;
                lib.api = Api();
                return false;
            }
            OzBackendInfo info = {};
            info.struct_size = (int)sizeof(OzBackendInfo);
            lib.api.backend_info(&info);
            if (gpu && !info.available)
            {
                why = std::string(lib.name) + ": no usable GPU device";
                oz_dl::close(lib.handle);
                lib.handle = nullptr;
                lib.api = Api();
                return false;
            }
            lib.api.gpu = gpu;
            lib.ok = true;
            FEM_LOG(std::string("[OzGeom] ") + lib.name + ".dll loaded (" + (info.device ? info.device : "?") + ", "
                    + (info.version ? info.version : "?") + ")");
            return true;
        }

        template <class Api>
        void close(Library<Api>& lib)
        {
            if (lib.handle) oz_dl::close(lib.handle);
            lib.handle = nullptr;
            lib.api = Api();
            lib.ok = false;
            lib.tried = false;
            lib.warned = false;
        }

        template <class Api>
        const Api* select(Library<Api>& cpu, Library<Api>& gpu, OzBackend backend, long long size, long long autoMin)
        {
            const bool wantGpu = backend == OZ_BACKEND_GPU || (backend == OZ_BACKEND_AUTO && size >= autoMin);
            if (wantGpu)
            {
                std::string why;
                if (!gpu.tried) open(gpu, true, why);
                if (gpu.ok) return &gpu.api;
                // auto falls back silently (the GPU is an optimisation), an explicit gpu request warns once
                if (backend == OZ_BACKEND_GPU && !gpu.warned)
                {
                    gpu.warned = true;
                    MGlobal::displayWarning(MString("[OzGeom] backend gpu: ") + (why.empty() ? gpu.name : why.c_str())
                                            + ", " + cpu.name + " runs on the CPU");
                }
            }
            return cpu.ok ? &cpu.api : nullptr;
        }
    }

    void load(const std::filesystem::path& bin_dir)
    {
        s_binDir = bin_dir;
        std::string why;
        if (!open(s_fatProject, false, why))
            MGlobal::displayWarning(MString("[FEMSolver] ") + why.c_str() + " - fat projection unavailable");
        why.clear();
        if (!open(s_retopo, false, why))
            MGlobal::displayWarning(MString("[FEMSolver] ") + why.c_str() + " - retopo unavailable");
        why.clear();
        if (!open(s_fatTools, false, why))
            MGlobal::displayWarning(MString("[FEMSolver] ") + why.c_str() + " - fat tools unavailable");
    }

    void unload()
    {
        close(s_fatProject);
        close(s_retopo);
        close(s_fatTools);
        close(s_fatProjectGpu);
        close(s_retopoGpu);
        close(s_fatToolsGpu);
    }

    const FatProjectApi* fat_project(OzBackend backend, long long problem_size)
    {
        return select(s_fatProject, s_fatProjectGpu, backend, problem_size, kAutoGpuFatProject);
    }

    const RetopoApi* retopo(OzBackend backend, long long problem_size)
    {
        return select(s_retopo, s_retopoGpu, backend, problem_size, kAutoGpuRetopo);
    }

    const FatToolsApi* fat_tools(OzBackend backend, long long problem_size)
    {
        return select(s_fatTools, s_fatToolsGpu, backend, problem_size, kAutoGpuFatTools);
    }

    OzBackend default_backend()
    {
        const char* env = std::getenv("OZ_GEOM_BACKEND");
        if (env && !std::strcmp(env, "gpu")) return OZ_BACKEND_GPU;
        if (env && !std::strcmp(env, "auto")) return OZ_BACKEND_AUTO;
        return OZ_BACKEND_CPU;
    }

    OzBackend backend_from_string(const char* name, bool* ok)
    {
        if (ok) *ok = true;
        if (name && !std::strcmp(name, "cpu")) return OZ_BACKEND_CPU;
        if (name && !std::strcmp(name, "gpu")) return OZ_BACKEND_GPU;
        if (name && !std::strcmp(name, "auto")) return OZ_BACKEND_AUTO;
        if (ok && name && name[0]) *ok = false;
        return default_backend();
    }

    const char* backend_name(OzBackend backend)
    {
        return backend == OZ_BACKEND_GPU ? "gpu" : backend == OZ_BACKEND_AUTO ? "auto" : "cpu";
    }
}
