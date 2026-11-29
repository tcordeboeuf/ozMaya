# ozMaya: femSolver.mll (nodes, the fem / femExport / femCache commands, VP2 draw) built against the installed solver SDK, with
# nothing of the engine sources (the SDK of the solver package: include/, lib/, lib/cmake/OzSolver; docs/dev/getting_started.rst
# "Solver SDK"). python cpp/build.py --maya-version 2026, or:
#   cmake -S cpp -B cpp/build/build.2026 -DMAYA_VERSION=2026 [-DOzSolver_DIR=<solver package>/lib/cmake/OzSolver]
#   cmake --build cpp/build/build.2026 --config Release && cmake --install cpp/build/build.2026 --config Release --prefix <ozMaya>
cmake_minimum_required(VERSION 3.26)
set(PROJECT_NAME femSolver)
project(femSolver VERSION 0.0.1 DESCRIPTION "Oz Maya plug-in" LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")   # FindMaya.cmake

# Solver SDK: OzSolver_DIR, else the one of the solver package of the environment (OZ_SOLVER_ROOT, set by its rez package)
if(NOT OzSolver_DIR AND DEFINED ENV{OZ_SOLVER_ROOT})
    file(TO_CMAKE_PATH "$ENV{OZ_SOLVER_ROOT}/lib/cmake/OzSolver" OzSolver_DIR)
endif()
if(NOT OzSolver_DIR)
    set(OzSolver_DIR "F:/rez_env/packages/soleuProd/ozSolver/dev/lib/cmake/OzSolver")
endif()
set(OzSolver_DIR "${OzSolver_DIR}" CACHE PATH "lib/cmake/OzSolver of the solver package")
find_package(OzSolver CONFIG REQUIRED)
message(STATUS "OzSolver SDK: ${OZ_SOLVER_ROOT_DIR}")

find_package(Maya REQUIRED)

file(GLOB_RECURSE SOURCE_FILES "src/*.cpp")
add_library(${PROJECT_NAME} SHARED ${SOURCE_FILES})

# Headers are included by bare name: every category folder of include/ is on the include path
# ("dll_loader/X.h" keeps its folder prefix)
set(PLUGIN_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include")
foreach(_cat nodes data commands draw core)
    list(APPEND PLUGIN_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include/${_cat}")
endforeach()

# Maya only: no SOFA or mesher in the .mll
target_link_libraries(${PROJECT_NAME} PRIVATE Maya::Maya)
# The solver SDK: Maya-free mesh tools (static, also linked in OzFatTools.dll), the common rules of the hosts (log,
# sets, drivers) and the headers (IOzSim.h, FEMGeom.h, ISOFASolver.h ...: types + decltype, the DLLs are loaded at
# run time; nlohmann/json for FemExportCommand)
target_link_libraries(${PROJECT_NAME} PRIVATE Oz::MeshTools Oz::HostCommon Oz::Sdk)

target_include_directories(${PROJECT_NAME}
    PRIVATE Maya::Maya
    PUBLIC  "${CMAKE_CURRENT_BINARY_DIR}"
            ${PLUGIN_INCLUDE_DIRS}
)

# Qt of Maya (QCursor / QWidget: mouse cursor in a viewport, TSolverDrawOverride). The devkit ships the headers as an
# archive (include/qt_<version>-include.zip), extracted once into the build tree; the libraries are Maya's own.
file(GLOB _MAYA_QT_ARCHIVE "${MAYA_INCLUDE_DIR}/qt_*-include.*")
set(_MAYA_QT_INCLUDE "${CMAKE_BINARY_DIR}/maya_qt_include")
if (NOT EXISTS "${_MAYA_QT_INCLUDE}/QtCore" AND _MAYA_QT_ARCHIVE)
    list(GET _MAYA_QT_ARCHIVE 0 _archive)
    message(STATUS "Extracting the Maya Qt headers: ${_archive}")
    file(ARCHIVE_EXTRACT INPUT "${_archive}" DESTINATION "${_MAYA_QT_INCLUDE}")
endif()
if (NOT EXISTS "${_MAYA_QT_INCLUDE}/QtCore")
    set(_MAYA_QT_INCLUDE "${MAYA_INCLUDE_DIR}")   # devkit with the headers already extracted
endif()
foreach(_qt Core Gui Widgets)
    find_library(MAYA_QT_${_qt}_LIBRARY NAMES Qt6${_qt} Qt5${_qt} PATHS "${MAYA_LOCATION}" PATH_SUFFIXES lib NO_DEFAULT_PATH)
    if (NOT MAYA_QT_${_qt}_LIBRARY)
        message(FATAL_ERROR "Qt${_qt} library of Maya not found under ${MAYA_LOCATION}/lib")
    endif()
    target_link_libraries(${PROJECT_NAME} PRIVATE "${MAYA_QT_${_qt}_LIBRARY}")
    target_include_directories(${PROJECT_NAME} PRIVATE "${_MAYA_QT_INCLUDE}/Qt${_qt}")
endforeach()
target_include_directories(${PROJECT_NAME} PRIVATE "${_MAYA_QT_INCLUDE}")
if (MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /Zc:__cplusplus)   # required by the Qt 6 headers
endif()

# Linux: the C++20 sources of the plug-in, gcc of the Maya devkit (Rocky / RHEL 8+); no floating point contraction, as the
# solver (cpp/CMakeLists.txt of ozSolver)
if(NOT WIN32)
    target_compile_options(${PROJECT_NAME} PRIVATE -ffp-contract=off "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/=cpp/"
        "-ffile-prefix-map=${OZ_SOLVER_ROOT_DIR}/=ozSolver/")
    set_target_properties(${PROJECT_NAME} PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
    target_link_options(${PROJECT_NAME} PRIVATE -Wl,--no-undefined)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS})
endif()

# IMPORTANT: no target_link_libraries to FEMGeom, SOFASolver or OzSim.
# Le .mll resoud les symboles a runtime via LoadLibrary/GetProcAddress.

MAYA_PLUGIN(${PROJECT_NAME})

install(TARGETS ${PROJECT_NAME} ${MAYA_TARGET_TYPE} DESTINATION plug-ins/${MAYA_VERSION})

# Standalone tests of the plug-in sources (no Maya library linked): test_oz_draw_renderer (Windows: it aliases exported Maya
# symbols by their MSVC names)
if(WIN32)
    add_subdirectory(tests)
endif()
