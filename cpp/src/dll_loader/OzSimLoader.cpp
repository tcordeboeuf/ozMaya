#include "dll_loader/OzSimLoader.h"

#include <maya/MGlobal.h>

#include "OzSimVersion.h"

#include <cstring>
#include <string>

namespace oz_sim_loader
{
    static oz_dl::Handle s_handle = nullptr;

    // Oldest OzSim.dll this plug-in runs with: the version that added the last entry or struct field it uses (OzSim 0.47, the line-of-action shaping settings and OzSimFiberLayer.loa_substep)
    static constexpr int kMinMajor = 0;
    static constexpr int kMinMinor = 47;

    decltype(&oz_sim_version)          version          = nullptr;
    decltype(&oz_sim_set_log_callback) set_log_callback = nullptr;
    decltype(&oz_sim_create)           create           = nullptr;
    decltype(&oz_sim_destroy)          destroy          = nullptr;
    decltype(&oz_sim_release_scene)    release_scene    = nullptr;
    decltype(&oz_sim_shutdown)         shutdown         = nullptr;
    decltype(&oz_sim_step)               step               = nullptr;
    decltype(&oz_sim_get_info)           get_info           = nullptr;
    decltype(&oz_sim_evaluate)           evaluate           = nullptr;
    decltype(&oz_sim_evaluate_resume)    evaluate_resume    = nullptr;
    decltype(&oz_sim_draw_rest)          draw_rest          = nullptr;
    decltype(&oz_sim_get_draw)           get_draw           = nullptr;
    decltype(&oz_sim_draw_free)          draw_free          = nullptr;
    decltype(&oz_sim_memory_stats)       memory_stats       = nullptr;
    decltype(&oz_sim_draw_step)          draw_step          = nullptr;
    decltype(&oz_sim_draw_cached)        draw_cached        = nullptr;
    decltype(&oz_sim_draw_reemit)        draw_reemit        = nullptr;
    decltype(&oz_cache_create)              cache_create              = nullptr;
    decltype(&oz_cache_destroy)             cache_destroy             = nullptr;
    decltype(&oz_cache_load)                cache_load                = nullptr;
    decltype(&oz_cache_save)                cache_save                = nullptr;
    decltype(&oz_cache_clear)               cache_clear               = nullptr;
    decltype(&oz_cache_get_info)            cache_get_info            = nullptr;
    decltype(&oz_cache_frames)              cache_frames              = nullptr;
    decltype(&oz_cache_ranges)              cache_ranges              = nullptr;
    decltype(&oz_cache_origin)              cache_origin              = nullptr;
    decltype(&oz_cache_find_reader)         cache_find_reader         = nullptr;
    decltype(&oz_cache_clear_downstream)    cache_clear_downstream    = nullptr;
    decltype(&oz_cache_same_file)           cache_same_file           = nullptr;
    decltype(&oz_sim_cache_record)          cache_record              = nullptr;
    decltype(&oz_sim_tissue_outputs)        tissue_outputs            = nullptr;
    decltype(&oz_sim_outputs_info)          outputs_info              = nullptr;
    decltype(&oz_sim_solved_vertices)       solved_vertices           = nullptr;
    decltype(&oz_sim_links_prepare)         links_prepare             = nullptr;
    decltype(&oz_sim_links_publish)         links_publish             = nullptr;
    decltype(&oz_sim_record_begin)          record_begin              = nullptr;
    decltype(&oz_sim_record_end)            record_end                = nullptr;
    decltype(&oz_sim_sets)                  sets                      = nullptr;
    decltype(&oz_sim_overlay)               overlay                   = nullptr;
    decltype(&oz_sim_study_write_from_record) study_write_from_record = nullptr;
    decltype(&oz_tool_create)          tool_create          = nullptr;
    decltype(&oz_tool_destroy)         tool_destroy         = nullptr;
    decltype(&oz_tool_evaluate)        tool_evaluate        = nullptr;
    decltype(&oz_curve_length)         curve_length         = nullptr;
    decltype(&oz_curves_length)        curves_length        = nullptr;
    decltype(&oz_anchor_closest) anchor_closest = nullptr;
    decltype(&oz_anchor_bind) anchor_bind = nullptr;
    decltype(&oz_anchor_bind_at) anchor_bind_at = nullptr;
    decltype(&oz_anchor_point) anchor_point = nullptr;
    decltype(&oz_anchor_frame) anchor_frame = nullptr;
    decltype(&oz_anchor_frame_point) anchor_frame_point = nullptr;
    decltype(&oz_license_info) license_info = nullptr;

    template <class F>
    static bool resolve(F& fn, const char* sym_name)
    {
        fn = reinterpret_cast<F>(oz_dl::sym(s_handle, sym_name));
        if (!fn)
        {
            MGlobal::displayWarning(MString("[FEMSolver] OzSim: missing symbol: ") + sym_name);
            return false;
        }
        return true;
    }

    bool load(const std::string& dll_path)
    {
        s_handle = oz_dl::open(dll_path, oz_dl::Search::Default);
        if (!s_handle)
        {
            MGlobal::displayWarning(MString("[FEMSolver] OzSim.dll not loaded: error ") + oz_dl::last_error().c_str());
            return false;
        }

        // One table of required symbols (OzSim 0.27); memory_stats is required since 0.17, tissue_outputs since 0.22, outputs_info /
        // solved_vertices since 0.23, the oz_tool_* entries since 0.26, oz_curve_length / oz_curves_length / oz_anchor_* since 0.27
        const bool ok = resolve(version, "oz_sim_version") && resolve(set_log_callback, "oz_sim_set_log_callback")
                     && resolve(create, "oz_sim_create") && resolve(destroy, "oz_sim_destroy")
                     && resolve(release_scene, "oz_sim_release_scene") && resolve(shutdown, "oz_sim_shutdown")
                     && resolve(step, "oz_sim_step")
                     && resolve(get_info, "oz_sim_get_info")
                     && resolve(evaluate, "oz_sim_evaluate")
                     && resolve(evaluate_resume, "oz_sim_evaluate_resume")
                     && resolve(draw_rest, "oz_sim_draw_rest") && resolve(get_draw, "oz_sim_get_draw")
                     && resolve(draw_free, "oz_sim_draw_free") && resolve(memory_stats, "oz_sim_memory_stats")
                     && resolve(draw_step, "oz_sim_draw_step") && resolve(draw_cached, "oz_sim_draw_cached")
                     && resolve(draw_reemit, "oz_sim_draw_reemit")
                     && resolve(cache_create, "oz_cache_create") && resolve(cache_destroy, "oz_cache_destroy")
                     && resolve(cache_load, "oz_cache_load") && resolve(cache_save, "oz_cache_save")
                     && resolve(cache_clear, "oz_cache_clear")
                     && resolve(cache_get_info, "oz_cache_get_info") && resolve(cache_frames, "oz_cache_frames")
                     && resolve(cache_ranges, "oz_cache_ranges")
                     && resolve(cache_origin, "oz_cache_origin") && resolve(cache_find_reader, "oz_cache_find_reader")
                     && resolve(cache_clear_downstream, "oz_cache_clear_downstream")
                     && resolve(cache_same_file, "oz_cache_same_file")
                     && resolve(cache_record, "oz_sim_cache_record")
                     && resolve(tissue_outputs, "oz_sim_tissue_outputs")
                     && resolve(outputs_info, "oz_sim_outputs_info")
                     && resolve(solved_vertices, "oz_sim_solved_vertices")
                     && resolve(links_prepare, "oz_sim_links_prepare")
                     && resolve(links_publish, "oz_sim_links_publish")
                     && resolve(record_begin, "oz_sim_record_begin") && resolve(record_end, "oz_sim_record_end")
                     && resolve(sets, "oz_sim_sets") && resolve(overlay, "oz_sim_overlay")
                     && resolve(study_write_from_record, "oz_sim_study_write_from_record")
                     && resolve(tool_create, "oz_tool_create") && resolve(tool_destroy, "oz_tool_destroy")
                     && resolve(tool_evaluate, "oz_tool_evaluate")
                     && resolve(curve_length, "oz_curve_length") && resolve(curves_length, "oz_curves_length")
                     && resolve(anchor_closest, "oz_anchor_closest")
                     && resolve(anchor_bind, "oz_anchor_bind")
                     && resolve(anchor_bind_at, "oz_anchor_bind_at")
                     && resolve(anchor_point, "oz_anchor_point")
                     && resolve(anchor_frame, "oz_anchor_frame")
                     && resolve(anchor_frame_point, "oz_anchor_frame_point");
        // Minimum contract version, never an exact one: an additive OzSim release loads without rebuilding the plug-in
        // (OzSimVersion.h, docs/theory/ozsim.rst "Versioning")
        if (!ok || !oz_sim_version_rule::accepts(version(), kMinMajor, kMinMinor))
        {
            const std::string why = !version() ? std::string("OzSim.dll has no oz_sim_version")
                                  : !oz_sim_version_rule::accepts(version(), kMinMajor, kMinMinor)
                                        ? oz_sim_version_rule::refusal(version(), kMinMajor, kMinMinor)
                                        : std::string("OzSim.dll lacks an entry this plug-in needs (") + version() + ")";
            MGlobal::displayWarning(MString("[FEMSolver] ") + why.c_str());
            unload();
            return false;
        }

        // optional entry (licence of a client build): absent = internal build
        license_info = reinterpret_cast<decltype(license_info)>(oz_dl::sym(s_handle, "oz_license_info"));

        // Not pinned (unlike SOFASolver.dll): OzSim.dll registers nothing in SOFA (no SOFA headers, only the C API of
        // SOFASolver.dll), so no foreign code keeps pointers into its image once the plugin is gone and unload() has
        // detached the log callback. It stays reloadable with the plugin (unloadPlugin / rebuild / loadPlugin). Rule for
        // the next phases: OzSim must not hand SOFASolver.dll a pointer into its own image that outlives oz_sim_destroy;
        // if that ever changes, pin it here as SOFASolverLoader does.
        return true;
    }

    void unload()
    {
        if (!s_handle) return;
        if (set_log_callback) set_log_callback(nullptr, nullptr);
        oz_dl::close(s_handle);
        s_handle = nullptr;
        version          = nullptr;
        set_log_callback = nullptr;
        create           = nullptr;
        destroy          = nullptr;
        release_scene    = nullptr;
        shutdown         = nullptr;
        step               = nullptr;
        get_info           = nullptr;
        evaluate           = nullptr;
        evaluate_resume    = nullptr;
        draw_rest          = nullptr;
        get_draw           = nullptr;
        draw_free          = nullptr;
        memory_stats       = nullptr;
        draw_step         = nullptr;
        draw_cached        = nullptr;
        draw_reemit        = nullptr;
        cache_create              = nullptr;
        cache_destroy             = nullptr;
        cache_load                = nullptr;
        cache_save                = nullptr;
        cache_clear               = nullptr;
        cache_get_info            = nullptr;
        cache_frames              = nullptr;
        cache_ranges              = nullptr;
        cache_record              = nullptr;
        tissue_outputs            = nullptr;
        outputs_info              = nullptr;
        solved_vertices           = nullptr;
        cache_origin              = nullptr;
        cache_find_reader         = nullptr;
        cache_clear_downstream    = nullptr;
        cache_same_file           = nullptr;
        links_prepare             = nullptr;
        links_publish             = nullptr;
        record_begin              = nullptr;
        record_end                = nullptr;
        sets                      = nullptr;
        overlay                   = nullptr;
        study_write_from_record   = nullptr;
        tool_create               = nullptr;
        tool_destroy              = nullptr;
        tool_evaluate             = nullptr;
        curve_length              = nullptr;
        curves_length             = nullptr;
        anchor_closest = nullptr;
        anchor_bind = nullptr;
        anchor_bind_at = nullptr;
        anchor_point = nullptr;
        anchor_frame = nullptr;
        anchor_frame_point = nullptr;
        license_info = nullptr;
    }

    bool is_loaded() { return s_handle != nullptr; }
}
