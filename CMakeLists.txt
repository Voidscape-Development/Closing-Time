cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

# Closing Time draws its credit roll with QPainter and ships a Qt designer window, so both
# the frontend API and Qt are hard requirements rather than the template's opt-in features.
option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(ENABLE_BUILD_LEGACY "Enable legacy build" OFF)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(NOT ENABLE_FRONTEND_API OR NOT ENABLE_QT)
  message(FATAL_ERROR "Closing Time requires both ENABLE_FRONTEND_API and ENABLE_QT to be enabled.")
endif()

find_package(obs-frontend-api REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)

# Svg is here for the bridge and divider artwork: both are drawn from SVG tiles rather than
# from glyphs, so QSvgRenderer is part of the render path and not just an icon loader.
find_package(
  Qt6
  REQUIRED
  COMPONENTS Core Gui Widgets Svg Network
)
target_link_libraries(
  ${CMAKE_PROJECT_NAME}
  PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg Qt6::Network
)
target_compile_options(
  ${CMAKE_PROJECT_NAME}
  PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
)
set_target_properties(
  ${CMAKE_PROJECT_NAME}
  PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
)

# The document, the renderer and the parser. None of them carry Q_OBJECT or touch Qt Widgets,
# which is what lets the test harness compile them on their own -- so the list is shared between
# the two targets rather than written out twice and left to drift.
set(
  CLOSING_TIME_CORE_SOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/Background.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/Background.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/BridgeArt.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/BridgeArt.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/CreditsModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/CreditsModel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/DividerArt.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/DividerArt.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/Divider.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/DividerDesigns.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/DividerDesigns.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/EndingAction.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/EndingAction.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/FontBundle.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/FontBundle.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/Gradient.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/Gradient.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/Schema.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/StyleLibrary.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/model/StyleLibrary.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/AnimatedLogo.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/AnimatedLogo.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/BackgroundPainter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/BackgroundPainter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/BridgeArtRenderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ChunkPipeline.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ChunkPipeline.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/BridgeArtRenderer.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/DividerArtRenderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/DividerArtRenderer.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FileDependencies.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FileDependencies.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FontResolution.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FontResolution.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/QrArt.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/QrArt.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/icons/icons.qrc"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/Icons.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/Icons.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ImageEffects.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ImageEffects.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RenderThread.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RenderThread.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RollTimeline.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RollTimeline.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RollCompositor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RollCompositor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RollRenderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/RollRenderer.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/SvgArt.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/render/SvgArt.hpp"
  # Project Nayuki's QR Code generator, MIT licensed; see the notice at the top of each file.
  "${CMAKE_CURRENT_SOURCE_DIR}/src/third-party/qrcodegen/qrcodegen.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/third-party/qrcodegen/qrcodegen.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/util/CsvParser.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/util/CsvParser.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/util/FontFiles.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/util/FontFiles.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/util/NaturalOrder.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/util/NaturalOrder.hpp"
)

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    ${CLOSING_TIME_CORE_SOURCES}
    src/plugin-main.cpp
    src/source/CreditsSource.cpp
    src/source/CreditsSource.hpp
    src/source/GallerySource.cpp
    src/source/GallerySource.hpp
    src/source/RollControl.cpp
    src/source/RollControl.hpp
    src/third-party/obs-websocket-api.h
    src/util/ListSource.cpp
    src/util/ListSource.hpp
    src/ui/ActionListEditor.cpp
    src/ui/ActionListEditor.hpp
    src/ui/AddSectionGallery.cpp
    src/ui/AddSectionGallery.hpp
    src/ui/BackgroundControls.cpp
    src/ui/BackgroundControls.hpp
    src/ui/CollapsibleGroup.cpp
    src/ui/CollapsibleGroup.hpp
    src/ui/CsvImportDialog.cpp
    src/ui/CsvImportDialog.hpp
    src/ui/DesignerDialog.cpp
    src/ui/DesignerDialog.hpp
    src/ui/DesignerWidgets.cpp
    src/ui/DividerEditor.cpp
    src/ui/DividerEditor.hpp
    src/ui/DesignerWidgets.hpp
    src/ui/FontDialog.cpp
    src/ui/FontDialog.hpp
    src/ui/FontPickerDialog.cpp
    src/ui/FontPickerDialog.hpp
    src/ui/PreviewWidget.cpp
    src/ui/PreviewWidget.hpp
    src/ui/SectionEditor.cpp
    src/ui/SectionEditor.hpp
    src/ui/SectionTreeModel.cpp
    src/ui/SectionTreeModel.hpp
    src/ui/StyleControls.cpp
    src/ui/StyleControls.hpp
    src/ui/StyleLibraryDialog.cpp
    src/ui/StyleLibraryDialog.hpp
    src/ui/ToolButtons.cpp
    src/ui/ToolButtons.hpp
)

# Off by default so a plain plugin build is unchanged, and so nobody packaging the plugin has to
# have a test runner they never asked for. See tests/README.md for how to turn it on.
option(ENABLE_TESTS "Build the offscreen test harness" OFF)

if(ENABLE_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# The plugin loaded into a real libobs on a graphics device; Linux only. See tests/live/LiveHost.cpp.
option(ENABLE_LIVE_TESTS "Build the live libobs harness" OFF)

if(ENABLE_LIVE_TESTS)
  add_subdirectory(tests/live)
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
