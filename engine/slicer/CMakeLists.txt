set(LIBDIR "${CONTOUR_UPSTREAM_DIR}/src")
set(LIBDIR_BIN "${CMAKE_CURRENT_BINARY_DIR}/upstream")
list(APPEND CMAKE_MODULE_PATH "${CONTOUR_UPSTREAM_DIR}/cmake/modules")
set(SLIC3R_GUI OFF)
set(SLIC3R_PCH OFF)
set(BBL_RELEASE_TO_PUBLIC 1)
set(BBL_INTERNAL_TESTING 0)
include("${CONTOUR_UPSTREAM_DIR}/version.inc")
set(SLIC3R_APP_NAME Contour)
set(SLIC3R_APP_KEY Contour)

find_package(Boost 1.83 REQUIRED COMPONENTS
    system filesystem thread log log_setup locale regex chrono atomic date_time iostreams)
find_package(Eigen3 3.3 REQUIRED NO_MODULE)
find_package(TBB REQUIRED)
find_package(CGAL REQUIRED)
find_package(cereal REQUIRED)
find_package(NLopt REQUIRED)
find_package(EXPAT REQUIRED)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(assimp REQUIRED)
find_package(OpenCASCADE REQUIRED)
find_package(Freetype REQUIRED)
find_package(Threads REQUIRED)

find_path(CONTOUR_NOISE_INCLUDE_DIR noise.h PATH_SUFFIXES libnoise REQUIRED)
find_library(CONTOUR_NOISE_LIBRARY NAMES noise REQUIRED)
find_path(CONTOUR_OPENCV_INCLUDE_DIR opencv2/core.hpp PATH_SUFFIXES opencv4 REQUIRED)
find_library(CONTOUR_OPENCV_CORE NAMES opencv_core REQUIRED)
find_library(CONTOUR_OPENCV_IMGPROC NAMES opencv_imgproc REQUIRED)
find_library(CONTOUR_OPENCV_IMGCODECS NAMES opencv_imgcodecs REQUIRED)

add_library(boost_headeronly INTERFACE)
target_link_libraries(boost_headeronly INTERFACE Boost::boost)
target_compile_definitions(boost_headeronly INTERFACE BOOST_LOG_DYN_LINK)
add_library(boost_libs INTERFACE)
target_link_libraries(boost_libs INTERFACE boost_headeronly
    Boost::system Boost::filesystem Boost::thread Boost::log Boost::log_setup
    Boost::locale Boost::regex Boost::chrono Boost::atomic Boost::date_time Boost::iostreams)

include_directories("${LIBDIR}" "${LIBDIR}/libigl" "${LIBDIR_BIN}"
    "${LIBDIR_BIN}/platform")
include_directories(SYSTEM ${EIGEN3_INCLUDE_DIR} ${CONTOUR_OPENCV_INCLUDE_DIR}
    ${CONTOUR_NOISE_INCLUDE_DIR} ${OpenCASCADE_INCLUDE_DIR})
add_compile_definitions(CONTOUR_HEADLESS USE_TBB TBB_USE_CAPTURED_EXCEPTION=0)
if(MSVC)
    add_compile_definitions(_USE_MATH_DEFINES NOMINMAX BOOST_ALL_NO_LIB)
    add_compile_options(/bigobj /utf-8)
else()
    add_compile_options(-fsigned-char)
endif()

foreach(dependency build-utils admesh boost clipper miniz glu-libtess qhull semver libigl mcut libnest2d)
    add_subdirectory("${LIBDIR}/${dependency}" "upstream/${dependency}")
endforeach()
if(CONTOUR_ENABLE_COVERAGE)
    foreach(dependency admesh clipper miniz_static glu-libtess qhullstatic mcut libnest2d nowide semver)
        if(TARGET ${dependency})
            target_compile_options(${dependency} PRIVATE
                $<TARGET_PROPERTY:contour_instrumentation,INTERFACE_COMPILE_OPTIONS>)
            target_link_options(${dependency} PRIVATE
                $<TARGET_PROPERTY:contour_instrumentation,INTERFACE_LINK_OPTIONS>)
        endif()
    endforeach()
endif()
add_subdirectory("${LIBDIR}/libslic3r" upstream/libslic3r)

add_library(contour_engine SHARED api.cpp)
target_include_directories(contour_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(contour_engine PRIVATE CONTOUR_ENGINE_BUILD)
target_link_libraries(contour_engine PRIVATE libslic3r)
set_target_properties(contour_engine PROPERTIES
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES
    VERSION 0.1.0 SOVERSION 0)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(contour_engine PRIVATE "LINKER:--exclude-libs,ALL")
endif()

add_executable(contour-slice main.cpp)
target_link_libraries(contour-slice PRIVATE contour_engine contour_instrumentation)

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(contour_current_config_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_config.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_geometry.cpp")
    target_include_directories(contour_current_config_tests PRIVATE "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_config_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_current_config_tests PRIVATE libslic3r)
    add_test(NAME contour.current-config COMMAND contour_current_config_tests)
    set_tests_properties(contour.current-config PROPERTIES
        TIMEOUT 60 LABELS "configuration;current-api")

    add_executable(contour_current_formats_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_formats.cpp")
    target_include_directories(contour_current_formats_tests PRIVATE "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_formats_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_current_formats_tests PRIVATE libslic3r)
    add_test(NAME contour.current-formats COMMAND contour_current_formats_tests)
    set_tests_properties(contour.current-formats PROPERTIES
        TIMEOUT 120 LABELS "format;operation;current-api")
    add_executable(contour_nozzle_inventory_tests
        "${CONTOUR_UPSTREAM_DIR}/tests/nozzle_inventory/nozzle_inventory_tests.cpp")
    target_include_directories(contour_nozzle_inventory_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_nozzle_inventory_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_nozzle_inventory_tests PRIVATE libslic3r)
    add_test(NAME contour.nozzle-inventory COMMAND contour_nozzle_inventory_tests)
    set_tests_properties(contour.nozzle-inventory PROPERTIES
        TIMEOUT 120 LABELS "preset;configuration")

    add_executable(contour_current_support_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_support.cpp")
    target_include_directories(contour_current_support_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_support_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_support_tests PRIVATE libslic3r)
    add_test(NAME contour.current-support COMMAND contour_current_support_tests)
    set_tests_properties(contour.current-support PROPERTIES
        TIMEOUT 300 LABELS "support;pipeline")
    add_executable(contour_support_wipe_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_data.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_support_material_on_wipe_tower.cpp")
    target_include_directories(contour_support_wipe_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print")
    target_compile_definitions(contour_support_wipe_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_support_wipe_tests PRIVATE libslic3r)
    add_test(NAME contour.support-wipe COMMAND contour_support_wipe_tests
        "[SupportMaterialOnWipeTower]")
    set_tests_properties(contour.support-wipe PROPERTIES
        TIMEOUT 300 LABELS "support;gcode;wipe;upstream")

    add_executable(contour_current_print_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_print.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_tool_order_deep.cpp")
    target_include_directories(contour_current_print_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_print_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_print_tests PRIVATE libslic3r)
    add_test(NAME contour.current-print COMMAND contour_current_print_tests)
    set_tests_properties(contour.current-print PROPERTIES
        TIMEOUT 600 LABELS "gcode;ordering;pipeline;current-api")

    add_executable(contour_current_operations_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_operations.cpp")
    target_include_directories(contour_current_operations_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_operations_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_operations_tests PRIVATE libslic3r)
    add_test(NAME contour.current-operations COMMAND contour_current_operations_tests)
    set_tests_properties(contour.current-operations PROPERTIES
        TIMEOUT 180 LABELS "geometry;operation;current-api")

    add_executable(contour_current_advanced_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_assembly.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_arc_fitter.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_buildvolume.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_calib.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_config_deep.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_circle.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_color.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_conflict_checker.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_cut_utils.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_desensitize.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_emboss.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_extrusion_simulator.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_edgegrid.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_filament_mixer.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_fill.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_gcode_smoothing.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_fill_rectilinear.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_fill_plane_path.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_interlocking.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_layer.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_measure.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_mesh_boolean.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_mesh_formats.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_model.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_orient.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_perimeter.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_placeholder.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_png.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_print_apply.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_resource_path.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_print_object_slice.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_svg.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_svg_format.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_support_common.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_support_recommended.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_support_merge.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_triangle_mesh.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_utils.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_triangle_selector.cpp")
    target_include_directories(contour_current_advanced_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests"
        "${CONTOUR_UPSTREAM_DIR}/src/libslic3r")
    target_compile_definitions(contour_current_advanced_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_advanced_tests PRIVATE libslic3r)
    add_test(NAME contour.current-advanced COMMAND contour_current_advanced_tests)
    set_tests_properties(contour.current-advanced PROPERTIES
        TIMEOUT 600 LABELS "geometry;calibration;fill;current-api")

    add_executable(contour_current_multimaterial_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_multimaterial.cpp")
    target_include_directories(contour_current_multimaterial_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_multimaterial_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_multimaterial_tests PRIVATE libslic3r)
    add_test(NAME contour.current-multimaterial COMMAND contour_current_multimaterial_tests)
    set_tests_properties(contour.current-multimaterial PROPERTIES
        TIMEOUT 600 LABELS "model;paint;multimaterial;current-api")

    add_executable(contour_current_gcode_processor_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_gcode_processor.cpp")
    target_include_directories(contour_current_gcode_processor_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_gcode_processor_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_gcode_processor_tests PRIVATE libslic3r)
    add_test(NAME contour.current-gcode-processor
        COMMAND contour_current_gcode_processor_tests)
    set_tests_properties(contour.current-gcode-processor PROPERTIES
        TIMEOUT 120 LABELS "gcode;processor;current-api")

    add_executable(contour_current_presets_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_presets.cpp")
    target_include_directories(contour_current_presets_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_presets_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_presets_tests PRIVATE libslic3r)
    add_test(NAME contour.current-presets COMMAND contour_current_presets_tests)
    set_tests_properties(contour.current-presets PROPERTIES
        TIMEOUT 120 LABELS "preset;configuration;current-api")

    add_executable(contour_current_appconfig_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_appconfig.cpp")
    target_include_directories(contour_current_appconfig_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_appconfig_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_appconfig_tests PRIVATE libslic3r)
    add_test(NAME contour.current-appconfig COMMAND contour_current_appconfig_tests)
    set_tests_properties(contour.current-appconfig PROPERTIES
        TIMEOUT 120 LABELS "appconfig;configuration;current-api")

    add_executable(contour_current_wipe_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/current_wipe.cpp")
    target_include_directories(contour_current_wipe_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_current_wipe_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE)
    target_link_libraries(contour_current_wipe_tests PRIVATE libslic3r)
    foreach(case
        "Current wipe tower emits geometry for one transition"
        "Current wipe tower preserves multiple transition structure"
        "Current wipe tower reports changed purge volumes"
        "Current wipe tower priming and single-tool generation are no-ops"
        "Current wipe tower caches finite front-edge priming geometry"
        "Current multi-tool print omits wipe data when tower is disabled"
        "Current wipe two-tool asymmetric purge matrix keeps transition payloads"
        "Current wipe three-tool matrix exposes every directed pair"
        "Current wipe four-tool full print preserves ring geometry and gcode"
        "Current wipe purge multiplier and grab length only reduce volume payload"
        "Current wipe sparse-layer compaction retains transition payload geometry"
        "Current wipe side-scrape directions change gcode and geometry"
        "Current wipe no-side-scrape mode keeps ordinary transition output"
        "Current wipe nozzle and layer height remain in tcr geometry"
        "Current wipe priming metadata remains a no-op while tower transitions exist"
        "Current wipe generation is deterministic for full local payloads"
        "Current wipe helper branches handle sparse priming scrape and bridge no-ops"
        "Current wipe flush matrix slices are deterministic for malformed dimensions"
        "Current wipe fast multiplier selects the configured purge volume path"
        "Current wipe reports exact tool counts without sparse no-op records"
        "Current wipe fine layers keep bridge flow geometry finite"
        "Current wipe serializes complete transition geometry deterministically")
        string(MAKE_C_IDENTIFIER "${case}" case_id)
        add_test(NAME "contour.current-wipe.${case_id}"
            COMMAND contour_current_wipe_tests "${case}")
        set_tests_properties("contour.current-wipe.${case_id}" PROPERTIES
            TIMEOUT 120 LABELS "gcode;wipe;current-api")
    endforeach()

    add_executable(contour_fill_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_data.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_fill.cpp")
    target_include_directories(contour_fill_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print")
    target_compile_definitions(contour_fill_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_fill_tests PRIVATE libslic3r)
    add_test(NAME contour.fill-algorithms COMMAND contour_fill_tests
        "[Fill][Conformal]~\"Fill: conformal orthogonal uses offset loops on odd layers\"")
    set_tests_properties(contour.fill-algorithms PROPERTIES
        TIMEOUT 300 LABELS "fill;upstream")
    add_test(NAME contour.fill-known-regressions
        COMMAND "${Python3_EXECUTABLE}"
            "${CONTOUR_UPSTREAM_DIR}/engine/tests/check_fill_regressions.py"
            "$<TARGET_FILE:contour_fill_tests>"
            "${CMAKE_CURRENT_BINARY_DIR}/fill-known-regressions")
    set_tests_properties(contour.fill-known-regressions PROPERTIES
        TIMEOUT 120 LABELS "known-limitations;fill;upstream")

    add_executable(contour_fff_recovery_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_data.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_flow.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_gcodewriter.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_gcodewriter_travel.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_periodic_modifier.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_print.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_printobject.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print/test_skirt_brim.cpp")
    target_include_directories(contour_fff_recovery_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests"
        "${CONTOUR_UPSTREAM_DIR}/tests/fff_print")
    target_compile_definitions(contour_fff_recovery_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_fff_recovery_tests PRIVATE libslic3r)
    set(contour_fff_recovery_filter
        "Scenario: Flow: Flow math for non-bridges,Scenario: Flow: Flow math for bridges,lift() is not ignored after unlift() at normal values of Z,set_speed emits values with fixed-point output.,Travel before initial tool selection uses the default process configuration,Scenario: Print: Skirt generation,Scenario: Print: Changing number of solid surfaces does not cause all surfaces to become internal.,Outer brim survives filament shrink on a thin-walled ring,periodic_modifier_active follows skip/apply pattern,Scenario: PrintObject: Periodic modifier on a 20mm cube,Scenario: PrintObject: Later non-periodic modifier still applies on skip layers,Scenario: PrintObject: Modifier ignore infill keeps parent sparse infill,Scenario: PrintObject: object layer heights")
    add_test(NAME contour.fff-recovery COMMAND contour_fff_recovery_tests
        "${contour_fff_recovery_filter}")
    set_tests_properties(contour.fff-recovery PROPERTIES
        TIMEOUT 900 LABELS "fff;upstream;recovery")

    add_executable(contour_upstream_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/src/libslic3r/SLA/RasterBase.cpp"
        "${CONTOUR_UPSTREAM_DIR}/src/libslic3r/SLA/RasterToPolygons.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libnest2d/printer_parts.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_polygon.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_geometry.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_marchingsquares.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_clipper_offset.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_indexed_triangle_set.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_triangle_selector.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_mutable_polygon.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_stl.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_aabbindirect.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_meshboolean.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_clipper_utils.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_config.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_emboss.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_png_io.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_timeutils.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_debounce.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_mutable_priority_queue.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_optimizers.cpp")
    target_include_directories(contour_upstream_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/tests"
        "${CONTOUR_UPSTREAM_DIR}/tests/libnest2d"
        "${CONTOUR_UPSTREAM_DIR}/src/libslic3r")
    target_compile_definitions(contour_upstream_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_upstream_tests PRIVATE
        libslic3r contour_instrumentation)
    add_test(NAME contour.upstream-algorithms COMMAND contour_upstream_tests
        "~\"Simplify mesh by Quadric edge collapse to 5%\" ~\"Recreate object from rasters\" ~\"4x4 raster with one ring\" ~\"4x4 raster with two rings\"")
    set_tests_properties(contour.upstream-algorithms PROPERTIES TIMEOUT 180 LABELS "geometry;upstream")
    add_executable(contour_upstream_3mf_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_3mf.cpp")
    target_include_directories(contour_upstream_3mf_tests PRIVATE "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_upstream_3mf_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_upstream_3mf_tests PRIVATE libslic3r)
    add_test(NAME contour.upstream-3mf COMMAND contour_upstream_3mf_tests)
    set_tests_properties(contour.upstream-3mf PROPERTIES TIMEOUT 120 LABELS "format;upstream")
    add_executable(contour_upstream_voronoi_tests
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/main.cpp"
        "${CONTOUR_UPSTREAM_DIR}/tests/libslic3r/test_voronoi.cpp")
    target_include_directories(contour_upstream_voronoi_tests PRIVATE "${CONTOUR_UPSTREAM_DIR}/tests")
    target_compile_definitions(contour_upstream_voronoi_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        TEST_DATA_DIR="${CONTOUR_UPSTREAM_DIR}/tests/data")
    target_link_libraries(contour_upstream_voronoi_tests PRIVATE libslic3r)
    add_test(NAME contour.upstream-voronoi COMMAND contour_upstream_voronoi_tests
        "Voronoi missing edges - points 12067,Voronoi missing edges - Alessandro gapfill 12707,Voronoi weirdness,Voronoi division by zero 12903,Voronoi offset 5,Voronoi skeleton,Voronoi missing vertex 1,Voronoi missing vertex 2,Voronoi missing vertex 3,Voronoi missing vertex 4,Duplicate Voronoi vertices,Intersecting Voronoi edges,Non-planar voronoi diagram")
    set_tests_properties(contour.upstream-voronoi PROPERTIES
        TIMEOUT 180 LABELS "geometry;upstream;voronoi")
    add_test(NAME contour.triaged-geometry-mismatches
        COMMAND "${Python3_EXECUTABLE}"
            "${CONTOUR_UPSTREAM_DIR}/engine/tests/check_triaged_mismatches.py"
            "$<TARGET_FILE:contour_upstream_voronoi_tests>"
            "${CMAKE_CURRENT_BINARY_DIR}/triaged-mismatches")
    set_tests_properties(contour.triaged-geometry-mismatches PROPERTIES
        TIMEOUT 120 LABELS "known-limitations;geometry;upstream")
    # Expose missing initialization instead of relying on zeroed stack pages.
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-ftrivial-auto-var-init=pattern" CONTOUR_HAS_PATTERN_INIT)
    if(CONTOUR_HAS_PATTERN_INIT)
        target_compile_options(contour_engine PRIVATE -ftrivial-auto-var-init=pattern)
    endif()
    add_executable(contour_api_tests test_api.c)
    target_link_libraries(contour_api_tests PRIVATE contour_engine)
    add_test(NAME contour.c-api COMMAND contour_api_tests
        "${CMAKE_CURRENT_BINARY_DIR}/missing-c-api-model.stl"
        "${CMAKE_CURRENT_BINARY_DIR}/unused-c-api-output.gcode")
    set_tests_properties(contour.c-api PROPERTIES TIMEOUT 60 LABELS "pipeline;api")
    add_test(NAME contour.reliability-tools COMMAND "${Python3_EXECUTABLE}"
        "${CONTOUR_UPSTREAM_DIR}/engine/tests/test_reliability_tools.py")
    add_test(NAME contour.upstream-known-regression
        COMMAND "${Python3_EXECUTABLE}"
            "${CONTOUR_UPSTREAM_DIR}/engine/tests/check_upstream_regression.py"
            "$<TARGET_FILE:contour_upstream_tests>"
            "${CMAKE_CURRENT_BINARY_DIR}/upstream-known-regression.xml")
    set_tests_properties(contour.upstream-known-regression PROPERTIES
        TIMEOUT 150 LABELS "known-limitations;upstream")
    add_test(NAME contour.model-to-gcode
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_pipeline.py"
            "$<TARGET_FILE:contour-slice>")
    set_tests_properties(contour.model-to-gcode PROPERTIES TIMEOUT 180 LABELS "pipeline")
    add_test(NAME contour.library-model-to-gcode
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_pipeline.py"
            --library "$<TARGET_FILE:contour_engine>")
    set_tests_properties(contour.library-model-to-gcode PROPERTIES
        TIMEOUT 180 LABELS "pipeline;api"
        ENVIRONMENT "DISPLAY=;WAYLAND_DISPLAY=")
    add_test(NAME contour.slicing-features
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_features.py"
            "$<TARGET_FILE:contour-slice>")
    add_test(NAME contour.library-slicing-features
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_features.py"
            --library "$<TARGET_FILE:contour_engine>")
    set_tests_properties(contour.slicing-features contour.library-slicing-features PROPERTIES
        TIMEOUT 180 LABELS "pipeline;features"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        ENVIRONMENT "DISPLAY=;WAYLAND_DISPLAY=")

    add_executable(contour_filament_group_tests
        "${CONTOUR_UPSTREAM_DIR}/tests/filament_group/filament_group_regression_main.cpp")
    target_include_directories(contour_filament_group_tests PRIVATE
        "${CONTOUR_UPSTREAM_DIR}/src"
        "${CONTOUR_UPSTREAM_DIR}/tests"
        "${CONTOUR_UPSTREAM_DIR}/tests/filament_group")
    target_compile_definitions(contour_filament_group_tests PRIVATE
        CATCH_CONFIG_NO_POSIX_SIGNALS CATCH_CONFIG_FAST_COMPILE
        "FG_TEST_DATA_DIR=\"${CONTOUR_UPSTREAM_DIR}/tests/filament_group/data\""
        "FG_TEST_GOLDEN_DIR=\"${CONTOUR_UPSTREAM_DIR}/tests/filament_group/golden\"")
    target_link_libraries(contour_filament_group_tests PRIVATE libslic3r)
    add_test(NAME contour.filament-group-property
        COMMAND contour_filament_group_tests "[filament_group][property]")
    set_tests_properties(contour.filament-group-property PROPERTIES
        TIMEOUT 600 LABELS "multimaterial;filament-group;property")
    if(CONTOUR_ENABLE_COVERAGE)
        set_tests_properties(contour.current-support PROPERTIES TIMEOUT 2400)
        set_tests_properties(contour.current-print PROPERTIES TIMEOUT 2400)
        set_tests_properties(contour.filament-group-property PROPERTIES TIMEOUT 2400)
        target_compile_definitions(contour_filament_group_tests PRIVATE
            CONTOUR_COVERAGE_TEST)
        set_tests_properties(contour.slicing-features contour.library-slicing-features
            PROPERTIES TIMEOUT 2400)
        set_property(TEST contour.slicing-features contour.library-slicing-features
            APPEND PROPERTY ENVIRONMENT "CONTOUR_FEATURE_SLICE_TIMEOUT=300")
    endif()
endif()
