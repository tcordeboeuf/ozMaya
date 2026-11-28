# ---------------------------------------------------------------------------
# test_oz_draw_renderer - VP2 draw oracle: the ORIGINAL TSolverDrawOverride::addUIDrawables (commit 4d5f752 of FEMSolver,
# copied verbatim in the test) against oz_draw_vp2::addUIDrawables (src/draw/TSolverDrawVP2.cpp compiled in as is) +
# oz_draw::walk (OzDrawRenderer.h of the SDK), call streams compared bit for bit; walk + OzDrawRecorder (OzDrawRecorder.h)
# checked against the VP2 stream. Real devkit headers with the plug-in's defines, OPENMAYA_DLL / OPENMAYARENDER_DLL: the
# exported Maya symbols are stubs in the test, no Maya library linked. Maya 2026 only: the never-called exported symbols are
# aliased by their 2026 mangled names (OpenMaya20260000).
# Usage: test_oz_draw_renderer [cases] | --long N (default 2000 random cases + fixed cases); python tools/run_tests.py.
# ---------------------------------------------------------------------------
if(MAYA_VERSION EQUAL 2026 AND EXISTS "${MAYA_INCLUDE_DIR}/maya/MUIDrawManager.h")
    add_executable(test_oz_draw_renderer
        test_oz_draw_renderer.cpp
        ${CMAKE_SOURCE_DIR}/src/draw/TSolverDrawVP2.cpp
    )
    target_include_directories(test_oz_draw_renderer PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/include/draw
        ${CMAKE_SOURCE_DIR}/include/data
        ${CMAKE_SOURCE_DIR}/include/nodes
        ${CMAKE_SOURCE_DIR}/include/core
        ${CMAKE_SOURCE_DIR}/include/commands
        "${MAYA_INCLUDE_DIR}"
    )
    target_link_libraries(test_oz_draw_renderer PRIVATE Oz::Sdk)
    target_compile_features(test_oz_draw_renderer PRIVATE cxx_std_20)
    # REQUIRE_IOSTREAM _BOOL NT_PLUGIN: the defines of Maya::Maya (FindMaya.cmake) the plug-in builds with
    target_compile_definitions(test_oz_draw_renderer PRIVATE REQUIRE_IOSTREAM _BOOL NT_PLUGIN OPENMAYA_DLL OPENMAYARENDER_DLL)
    if(MSVC)
        target_compile_options(test_oz_draw_renderer PRIVATE /Zc:__cplusplus /fp:precise /EHsc)
    endif()
endif()
