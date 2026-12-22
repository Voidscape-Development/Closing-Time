# The offscreen harness. Compiles model/, render/ and util/ directly rather than linking the
# plugin module: none of them carry Q_OBJECT, so the harness needs no moc and no Qt Widgets, and a
# rebuild after a renderer edit is a handful of files rather than the whole plugin.

add_executable(closing-time-tests)

target_sources(
  closing-time-tests
  PRIVATE
    harness/Fixtures.cpp
    harness/Fixtures.hpp
    harness/Harness.cpp
    harness/Harness.hpp
    harness/Probe.cpp
    harness/Probe.hpp
    harness/main.cpp
    suites/Actions.cpp
    suites/AnimatedLogos.cpp
    suites/Backgrounds.cpp
    suites/BridgedRows.cpp
    suites/Containers.cpp
    suites/Dividers.cpp
    suites/Fonts.cpp
    suites/Layers.cpp
    suites/Layout.cpp
    suites/LogoRows.cpp
    suites/NaturalOrder.cpp
    suites/NewSectionTypes.cpp
    suites/Playback.cpp
    suites/Persistence.cpp
    suites/StickyBlocks.cpp
    suites/StyleLibrary.cpp
    suites/RenderQueue.cpp
    suites/Resources.cpp
    suites/SectionTree.cpp
    suites/SectionTypes.cpp
    suites/SubtitleHeadings.cpp
    suites/Timeline.cpp
    ${CLOSING_TIME_CORE_SOURCES}
    # The one piece of the designer that is no window: the section list's model, which needs no moc.
    "${CMAKE_SOURCE_DIR}/src/ui/SectionTreeModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/SectionTreeModel.hpp"
)

# `src` for the plugin's own headers, `tests` so a suite includes "harness/Probe.hpp" by the same
# path from wherever it sits.
target_include_directories(closing-time-tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")

# Svg is here for the same reason the plugin needs it: bridge and divider artwork are SVG tiles.
# Widgets is deliberately absent -- nothing under test opens a window.
target_link_libraries(
  closing-time-tests
  PRIVATE OBS::libobs OBS::obs-frontend-api Qt6::Core Qt6::Gui Qt6::Svg
)

# Qt's own model checker, where Qt Test is installed; the section tree suite runs without it otherwise.
find_package(Qt6 QUIET COMPONENTS Test)
if(TARGET Qt6::Test)
  target_link_libraries(closing-time-tests PRIVATE Qt6::Test)
  target_compile_definitions(closing-time-tests PRIVATE CLOSING_TIME_HAVE_QT_TEST)
endif()

if(TARGET plugin-support)
  target_link_libraries(closing-time-tests PRIVATE plugin-support)
endif()

set_target_properties(
  closing-time-tests
  PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
)

# One CTest entry for the whole run: the suites share a process and a font database, and the
# harness already reports which of them failed. `--verbose` so a passing run still lists them.
add_test(NAME closing-time-tests COMMAND closing-time-tests --verbose)

# Offscreen is set in main() as well, but a stray platform plugin in the environment would be
# picked up before that; setting it here means `ctest` cannot inherit one.
set_tests_properties(closing-time-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
