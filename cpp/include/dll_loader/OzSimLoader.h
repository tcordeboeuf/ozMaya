#pragma once

// Runtime loader of OzSim.dll (Maya-free simulation runtime above SOFASolver.dll, docs/theory/ozsim.rst).
// Loaded after SOFASolver.dll: OzSim.dll imports it, the already loaded (pinned) module is reused.

#include "IOzSim.h"
#include "OzLicense.h"

#include "OzDynLib.h"
#include <string>

namespace oz_sim_loader
{
    // Resolves all symbols. Called once from initializePlugin, after SOFASolver.dll is loaded and initialised.
    bool load(const std::string& dll_path);
    // Detaches the log callback (it points into the .mll), frees the DLL and nulls every function pointer below
    void unload();
    bool is_loaded();

    // All or none: load() resolves every pointer below and accepts OzSim 0.47 or a later minor of the same major
    // (OzSimVersion.h), so is_loaded() is the only
    // check a caller needs (the pointers are null again after unload: a node destroyed after uninitializePlugin must
    // test is_loaded() before any call). The oz_sim_replay_* / other oz_sim_study_* entries are not loaded (ozsim only).
    extern decltype(&oz_sim_version)          version;
    extern decltype(&oz_sim_set_log_callback) set_log_callback;

    // scene assembly (one handle per solver shape)
    extern decltype(&oz_sim_create)        create;
    extern decltype(&oz_sim_destroy)       destroy;
    extern decltype(&oz_sim_release_scene) release_scene;
    extern decltype(&oz_sim_shutdown)      shutdown;

    // step of one frame + interpolation history
    extern decltype(&oz_sim_step)               step;

    // start frame state in the handle
    extern decltype(&oz_sim_get_info)           get_info;

    // evaluation state machine
    extern decltype(&oz_sim_evaluate)           evaluate;
    extern decltype(&oz_sim_evaluate_resume)    evaluate_resume;

    // draw in the handle: rest, step / cached / re-emitted, freed once the view is converted
    extern decltype(&oz_sim_draw_rest)          draw_rest;
    extern decltype(&oz_sim_get_draw)           get_draw;
    extern decltype(&oz_sim_draw_free)          draw_free;
    extern decltype(&oz_sim_draw_step)          draw_step;
    extern decltype(&oz_sim_draw_cached)        draw_cached;
    extern decltype(&oz_sim_draw_reemit)        draw_reemit;

    // heap held by the handle, per group (only used behind FEM_SOFA_PROFILE)
    extern decltype(&oz_sim_memory_stats)       memory_stats;

    // simulation cache of the tCache node (IOzCache.h)
    extern decltype(&oz_cache_create)              cache_create;
    extern decltype(&oz_cache_destroy)             cache_destroy;
    extern decltype(&oz_cache_load)                cache_load;
    extern decltype(&oz_cache_save)                cache_save;
    extern decltype(&oz_cache_clear)               cache_clear;
    extern decltype(&oz_cache_get_info)            cache_get_info;
    extern decltype(&oz_cache_frames)              cache_frames;
    extern decltype(&oz_cache_ranges)              cache_ranges;
    extern decltype(&oz_cache_origin)              cache_origin;
    extern decltype(&oz_cache_find_reader)         cache_find_reader;
    extern decltype(&oz_cache_clear_downstream)    cache_clear_downstream;
    extern decltype(&oz_cache_same_file)           cache_same_file;

    // records the frame just stepped into the tCache
    extern decltype(&oz_sim_cache_record)          cache_record;

    // tissue outputs made by the handle (0.22)
    extern decltype(&oz_sim_tissue_outputs)        tissue_outputs;
    // topology revision of the outputs, built subtissue layout; solved vertices of a scene (0.23)
    extern decltype(&oz_sim_outputs_info)          outputs_info;
    extern decltype(&oz_sim_solved_vertices)       solved_vertices;

    // solver links (tSolverLink) in the handle
    extern decltype(&oz_sim_links_prepare)         links_prepare;
    extern decltype(&oz_sim_links_publish)         links_publish;

    // recording of the calls made on one handle (femExport)
    extern decltype(&oz_sim_record_begin)          record_begin;
    extern decltype(&oz_sim_record_end)            record_end;

    // collision sets and override / probe overlay in the handle
    extern decltype(&oz_sim_sets)                  sets;
    extern decltype(&oz_sim_overlay)               overlay;

    // JSON study written from a recording (femExport -file x.json)
    extern decltype(&oz_sim_study_write_from_record) study_write_from_record;

    // control tools (0.26): one handle per tool node (tLineOfAction, tDampingProbe)
    extern decltype(&oz_tool_create)               tool_create;
    extern decltype(&oz_tool_destroy)              tool_destroy;
    extern decltype(&oz_tool_evaluate)             tool_evaluate;
    extern decltype(&oz_curve_length)              curve_length;
    extern decltype(&oz_curves_length)             curves_length;
    extern decltype(&oz_anchor_closest)         anchor_closest;
    extern decltype(&oz_anchor_bind)            anchor_bind;
    extern decltype(&oz_anchor_bind_at)         anchor_bind_at;
    extern decltype(&oz_anchor_point)           anchor_point;
    extern decltype(&oz_anchor_frame)           anchor_frame;
    extern decltype(&oz_anchor_frame_point)     anchor_frame_point;

    // Optional: licence of a client build (OzLicense.h), null with an OzSim that has no licence entry (an internal build)
    extern decltype(&oz_license_info)           license_info;
}
