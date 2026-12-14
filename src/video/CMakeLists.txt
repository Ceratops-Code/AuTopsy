# One source owner for standalone checks and the host's native test targets.
set(autopsy_video_playback_test_sources EditVideoContent.cpp RenderVideoComposition.cpp JoinVideoClips.cpp TestVideoPlayback.cpp)
set(autopsy_video_edits_test_sources EditVideoContent.cpp RenderVideoComposition.cpp JoinVideoClips.cpp PlanVideoEdits.cpp TestVideoEdits.cpp)
set(autopsy_video_composition_test_sources EditVideoContent.cpp JoinVideoClips.cpp PlanVideoEdits.cpp
   EvaluateVideoTimeline.cpp RenderVideoComposition.cpp PlanVideoExport.cpp PlanVideoTransitions.cpp TestVideoComposition.cpp)
set(autopsy_video_captions_test_sources EditCaptionCues.cpp EditVideoContent.cpp
   RenderVideoComposition.cpp JoinVideoClips.cpp TestVideoCaptions.cpp)

#[[
AuTopsy video tracks and synchronized preview. The SDK is an external libmpv development
package; its DLL stays beside this build's executable, never in system folders.
]]

# The owned timing/transport models can be checked without configuring the
# upstream application, downloading its audio SDKs, or opening a desktop window.
# Both CI and local contributors use this same CMake/CTest entry point.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
   cmake_minimum_required(VERSION 3.16)
   project(AuTopsyVideoCoreChecks LANGUAGES CXX)
   enable_testing()
   # An explicit native session is a separate test scope. Reconfiguration
   # without these inputs restores the portable source checks for CI/promotion.
   if(DEFINED ENV{AUTOPSY_VIDEO_BUILD_DIR} AND DEFINED ENV{AUTOPSY_VIDEO_TEST_NAME})
      add_test(NAME fork-native-media-session COMMAND uv run --project
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked
         python "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/build/build_video_installer.py"
         --test-existing-build --build-dir "$ENV{AUTOPSY_VIDEO_BUILD_DIR}"
         --test-name "$ENV{AUTOPSY_VIDEO_TEST_NAME}")
      set_tests_properties(fork-native-media-session PROPERTIES RUN_SERIAL TRUE TIMEOUT 660)
      return()
   endif()
   include("${CMAKE_CURRENT_LIST_DIR}/../../cmake-proxies/cmake-modules/AudacityTesting.cmake")
   file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_collection-tests")
   add_executable(media-collection-test ../media/CollectMediaFiles.cpp ../media/TestMediaCollection.cpp)
   target_compile_features(media-collection-test PRIVATE cxx_std_17)
   target_link_libraries(media-collection-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(media-collection-test TEST_PREFIX "media-collection::" PROPERTIES TIMEOUT 30
      ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_collection-tests")
   add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../libraries/lib-project-file-io/tests"
      "${CMAKE_BINARY_DIR}/project-storage")
   add_executable(media-clip-selection-test ../clip-groups/TestMediaClipSelection.cpp)
   target_compile_features(media-clip-selection-test PRIVATE cxx_std_17)
   target_link_libraries(media-clip-selection-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(media-clip-selection-test TEST_PREFIX "media-clip-selection::" PROPERTIES TIMEOUT 30)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../track-groups" "${CMAKE_BINARY_DIR}/track-groups")
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../recording" "${CMAKE_BINARY_DIR}/recording")
   add_executable(video-playback-test ${autopsy_video_playback_test_sources})
   target_compile_features(video-playback-test PRIVATE cxx_std_17)
   target_link_libraries(video-playback-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(video-playback-test TEST_PREFIX "video-playback::"
      PROPERTIES TIMEOUT 30)
   add_executable(video-edits-test ${autopsy_video_edits_test_sources})
   target_compile_features(video-edits-test PRIVATE cxx_std_17)
   target_link_libraries(video-edits-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(video-edits-test TEST_PREFIX "video-edits::" PROPERTIES TIMEOUT 30)
   add_executable(video-composition-test ${autopsy_video_composition_test_sources})
   target_compile_features(video-composition-test PRIVATE cxx_std_17)
   target_link_libraries(video-composition-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(video-composition-test TEST_PREFIX "video-composition::" PROPERTIES TIMEOUT 30)
   add_executable(video-captions-test ${autopsy_video_captions_test_sources})
   target_compile_features(video-captions-test PRIVATE cxx_std_17)
   target_link_libraries(video-captions-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(video-captions-test TEST_PREFIX "video-captions::" PROPERTIES TIMEOUT 30)
   add_executable(product-branding-core-test
      ../../libraries/lib-strings/tests/TestProductBranding.cpp)
   target_compile_features(product-branding-core-test PRIVATE cxx_std_17)
   target_compile_definitions(product-branding-core-test PRIVATE AUTOPSY_BRANDING_CORE_ONLY=1)
   target_link_libraries(product-branding-core-test PRIVATE Catch2::Catch2WithMain)
   catch_discover_tests(product-branding-core-test TEST_PREFIX "product-branding-core::"
      PROPERTIES TIMEOUT 30)
   find_package(Python3 QUIET COMPONENTS Interpreter)
   if(Python3_Interpreter_FOUND)
      file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_installer-tests" "${CMAKE_BINARY_DIR}/_selection-tests"
         "${CMAKE_BINARY_DIR}/_consumer-tests")
      add_test(NAME fork-audacity-consumer-runtime COMMAND uv run --project
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest discover
         -s "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/piped-work" -p test_run_audacity_consumer.py)
      set_tests_properties(fork-audacity-consumer-runtime PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_consumer-tests")
      add_test(NAME fork-audacity-consumer-cache COMMAND uv run --project
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest discover
         -s "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/piped-work" -p test_prepare_audacity_consumer.py)
      set_tests_properties(fork-audacity-consumer-cache PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_consumer-tests")
      add_test(NAME native-test-results COMMAND uv run --project
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest discover
         -s "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" -p test_native_test_results.py)
      set_tests_properties(native-test-results PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_selection-tests")
      add_test(NAME native-test-sessions COMMAND uv run --project
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest discover
         -s "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" -p test_native_test_sessions.py)
      set_tests_properties(native-test-sessions PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_selection-tests")
      add_test(NAME affected-test-selection COMMAND uv run --project
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest discover
         -s "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" -p test_run_affected_tests.py)
      set_tests_properties(affected-test-selection PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_selection-tests")
       add_test(NAME fork-installer-download COMMAND uv run --project
          "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest test_build_video_installer.InstallerDownloadTests)
       set_tests_properties(fork-installer-download PROPERTIES
          WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/build/windows"
          ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_installer-tests")
       if(CMAKE_HOST_WIN32)
          add_test(NAME fork-installer-build COMMAND uv run --project
             "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts" --locked python -m unittest test_build_video_installer.InstallerBuildTests)
          set_tests_properties(fork-installer-build PROPERTIES
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/build/windows"
             ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_installer-tests")
       endif()
      add_test(NAME fork-display-policy COMMAND "${Python3_EXECUTABLE}"
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/piped-work/test_fork_features.py"
         --case display-policy)
      add_test(NAME fork-worker-lifecycle COMMAND "${Python3_EXECUTABLE}"
         "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/piped-work/test_fork_features.py"
         --case worker-lifecycle --work-root "${CMAKE_BINARY_DIR}/_fork-tests")
   endif()
   return()
endif()

if(NOT audacity_has_video_preview)
   return()
endif()

if(WIN32)
   set(audacity_video_mpv_sdk "" CACHE PATH "Extracted libmpv development package")
   find_path(audacity_video_mpv_include mpv/client.h HINTS "${audacity_video_mpv_sdk}/include")
   find_file(audacity_video_mpv_library libmpv-2.dll HINTS "${audacity_video_mpv_sdk}" NO_DEFAULT_PATH)
   if(NOT audacity_video_mpv_include OR NOT audacity_video_mpv_library)
      message(FATAL_ERROR "Set audacity_video_mpv_sdk to the extracted libmpv Windows SDK.")
   endif()
else()
   find_path(audacity_video_mpv_include NAMES mpv/render.h REQUIRED)
   find_package(CURL 8.4 REQUIRED)
   find_package(X11 REQUIRED COMPONENTS Xrandr)
endif()

if(audacity_use_ffmpeg STREQUAL "off")
   message(FATAL_ERROR "Video soundtrack import requires audacity_use_ffmpeg=loaded.")
endif()
find_package(ffmpeg CONFIG REQUIRED)

target_sources(Audacity PRIVATE EditVideoContent.cpp EditVideoContent.h JoinVideoClips.cpp JoinVideoClips.h
   EditCaptionCues.cpp EditCaptionCues.h GenerateVideoCaptions.cpp GenerateVideoCaptions.h
   PrepareCaptionModels.cpp PrepareCaptionModels.h
   ../media/CollectMediaFiles.cpp ../media/CollectMediaFiles.h
   ../media/CollectProjectMedia.cpp ../media/CollectProjectMedia.h
   ShowVideoPreview.cpp SyncVideoPlayback.h ChoosePreviewQuality.h PlayVideoMedia.cpp PlayVideoMedia.h
   ExportVideoMix.cpp ExportVideoMix.h EditVideoTimeline.cpp EditVideoTimeline.h
   PlanVideoEdits.cpp PlanVideoEdits.h EvaluateVideoTimeline.cpp EvaluateVideoTimeline.h
   RenderVideoComposition.cpp RenderVideoComposition.h EditVideoComposition.cpp EditVideoComposition.h
   ShowVideoCrop.cpp ShowVideoCrop.h
   EditVideoClipAppearance.cpp EditVideoClipAppearance.h
   PrepareVideoEffects.cpp PrepareVideoEffects.h
   PrepareGeneratedVideo.cpp PrepareGeneratedVideo.h
   ../update/CheckProductUpdates.cpp ../update/CheckProductUpdates.h ../update/ChooseProductUpdate.h
   EditVideoFades.cpp EditVideoFades.h
   SlipVideoPicture.cpp SlipVideoPicture.h ../clip-groups/NavigateClipFlags.h
   PlanVideoExport.cpp PlanVideoExport.h
   PlanVideoTransitions.cpp PlanVideoTransitions.h
   PrepareVideoPreview.cpp PrepareVideoPreview.h ShowVideoTrack.cpp ShowVideoTrack.h
   CreateVideoTrack.cpp CreateVideoTrack.h ChooseVideoExport.cpp ChooseVideoExport.h RelinkVideoMedia.cpp RelinkVideoMedia.h
   ../clip-groups/LinkMediaClips.cpp ../clip-groups/LinkMediaClips.h
   ../clip-groups/ApplyRippleDeletion.cpp ../clip-groups/ApplyRippleDeletion.h
   ../clip-groups/PlanRippleDeletion.h
   ../clip-groups/EditClipMarkers.cpp ../clip-groups/EditClipMarkers.h)
target_include_directories(Audacity PRIVATE "${audacity_video_mpv_include}")
target_link_libraries(Audacity PRIVATE lib-crypto ffmpeg::avformat ffmpeg::avcodec ffmpeg::avfilter ffmpeg::avutil)
if(WIN32)
   target_link_libraries(Audacity PRIVATE winhttp)
   set(_media_tools "$<TARGET_FILE_DIR:Audacity>")
else()
   target_compile_definitions(Audacity PRIVATE AUTOPSY_MEDIA_RUNTIME_DIRECTORY="${_PKGLIB}")
   target_link_libraries(Audacity PRIVATE CURL::libcurl X11::Xrandr ${CMAKE_DL_LIBS})
   set(_media_tools "${_DEST}/${_PKGLIB}")
   install(PROGRAMS "${_media_tools}/ffmpeg" "${_media_tools}/ffprobe" DESTINATION "${_PKGLIB}")
   install(FILES "${_media_tools}/FFmpeg-LICENSE.txt" DESTINATION "${_DATADIR}/doc/${AUDACITY_NAME}")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/BuildSpeechEngine.cmake")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/autopsy-release.json" _autopsy_release_metadata)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
   "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/autopsy-release.json")
string(JSON _autopsy_product_version GET "${_autopsy_release_metadata}" version)
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../update/CheckProductUpdates.cpp"
   TARGET_DIRECTORY Audacity APPEND PROPERTY COMPILE_DEFINITIONS
   "AUTOPSY_PRODUCT_VERSION=\"${_autopsy_product_version}\"")
# Only the enabled video build changes the numeric-runtime requirement. Keep
# this definition on the owning translation unit rather than every app source.
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../prefs/GUISettings.cpp"
   TARGET_DIRECTORY Audacity APPEND PROPERTY COMPILE_DEFINITIONS
   AUTOPSY_HAS_VIDEO_PREVIEW=1)
set_property(SOURCE
   "${CMAKE_CURRENT_SOURCE_DIR}/../AudacityApp.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/../menus/HelpMenus.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/../AboutDialog.cpp"
   "${CMAKE_CURRENT_SOURCE_DIR}/../menus/EditMenus.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../clip-groups/GroupAudioClips.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../clip-groups/SelectMediaClips.cpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/../clip-groups/OpenClipActions.cpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/../clip-groups/EditClipPlacement.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../tracks/playabletrack/wavetrack/ui/WaveClipAdjustBorderHandle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../tracks/playabletrack/wavetrack/ui/WaveTrackAffordanceControls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../tracks/playabletrack/wavetrack/ui/WaveClipUIUtilities.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../tracks/ui/CommonTrackControls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../tracks/ui/BackgroundCell.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../ProjectFileManager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../ProjectAudioManager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../TransportUtilities.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../toolbars/ControlToolBar.cpp"
   TARGET_DIRECTORY Audacity APPEND PROPERTY COMPILE_DEFINITIONS
   AUTOPSY_HAS_VIDEO_PREVIEW=1)

# A dependency target runs even when the executable needs no relink, restoring
# a removed runtime and applying a replacement SDK on every app build.
get_target_property(_video_executable_dir Audacity RUNTIME_OUTPUT_DIRECTORY)
if(CMAKE_CONFIGURATION_TYPES)
   string(APPEND _video_executable_dir "/$<CONFIG>")
endif()
if(WIN32)
add_custom_target(copy-video-player
   COMMAND "${CMAKE_COMMAND}" -E make_directory "${_video_executable_dir}"
   COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${audacity_video_mpv_library}" "${_video_executable_dir}/libmpv-2.dll"
   VERBATIM)
add_dependencies(Audacity copy-video-player)
endif()

add_unit_test(
   NAME video-playback
   SOURCES ${autopsy_video_playback_test_sources}
)
add_unit_test(NAME video-edits SOURCES ${autopsy_video_edits_test_sources})
add_unit_test(NAME video-composition SOURCES ${autopsy_video_composition_test_sources})
add_unit_test(NAME video-captions SOURCES ${autopsy_video_captions_test_sources})
add_unit_test(NAME media-clip-selection SOURCES ../clip-groups/TestMediaClipSelection.cpp)
if(TARGET video-playback-test)
   add_test(NAME video-timeline COMMAND video-playback-test "[video-timeline]")
   find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
      file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_installer-tests" "${CMAKE_BINARY_DIR}/_consumer-tests")
      add_test(NAME fork-audacity-consumer-runtime COMMAND uv run --project
         "${CMAKE_SOURCE_DIR}/scripts" --locked python -m unittest discover
         -s "${CMAKE_SOURCE_DIR}/scripts/piped-work" -p test_run_audacity_consumer.py)
      set_tests_properties(fork-audacity-consumer-runtime PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_consumer-tests")
      add_test(NAME fork-audacity-consumer-cache COMMAND uv run --project
         "${CMAKE_SOURCE_DIR}/scripts" --locked python -m unittest discover
         -s "${CMAKE_SOURCE_DIR}/scripts/piped-work" -p test_prepare_audacity_consumer.py)
      set_tests_properties(fork-audacity-consumer-cache PROPERTIES TIMEOUT 180
         ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_consumer-tests")
       add_test(NAME fork-installer-download COMMAND uv run --project
          "${CMAKE_SOURCE_DIR}/scripts" --locked python -m unittest test_build_video_installer.InstallerDownloadTests)
       set_tests_properties(fork-installer-download PROPERTIES
          WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/scripts/build/windows"
          ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_installer-tests")
       if(CMAKE_HOST_WIN32)
          add_test(NAME fork-installer-build COMMAND uv run --project
             "${CMAKE_SOURCE_DIR}/scripts" --locked python -m unittest test_build_video_installer.InstallerBuildTests)
          set_tests_properties(fork-installer-build PROPERTIES
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/scripts/build/windows"
             ENVIRONMENT "AUTOPSY_TEST_TEMP_ROOT=${CMAKE_BINARY_DIR}/_installer-tests")
       endif()
       add_test(NAME fork-display-policy COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_SOURCE_DIR}/scripts/piped-work/test_fork_features.py" --case display-policy)
       add_test(NAME fork-worker-lifecycle COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_SOURCE_DIR}/scripts/piped-work/test_fork_features.py"
          --case worker-lifecycle --work-root "${CMAKE_BINARY_DIR}/_fork-tests")
       if(CMAKE_HOST_WIN32)
       add_test(NAME fork-display-rejection COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_SOURCE_DIR}/scripts/piped-work/test_fork_features.py"
          --executable "$<TARGET_FILE:Audacity>" --work-root "${CMAKE_BINARY_DIR}/_fork-tests"
          --case branding --reject-display)
       set_tests_properties(fork-display-rejection PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
       endif()
       # The behavior runner owns case identities; adding a test must not
       # require changing the application's CMake source and rebuilding it.
       if(WIN32)
          set(_native_platform windows)
       else()
          set(_native_platform ubuntu)
       endif()
       execute_process(COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_SOURCE_DIR}/scripts/piped-work/test_fork_features.py" --list-native-cases --native-platform "${_native_platform}"
          RESULT_VARIABLE autopsy_cases_status OUTPUT_VARIABLE autopsy_native_cases
          ERROR_VARIABLE autopsy_cases_error OUTPUT_STRIP_TRAILING_WHITESPACE)
       if(NOT autopsy_cases_status EQUAL 0 OR NOT autopsy_native_cases)
          message(FATAL_ERROR "Native case catalogue failed (${autopsy_cases_status}): ${autopsy_cases_error}")
       endif()
       foreach(_case IN LISTS autopsy_native_cases)
         add_test(NAME fork-${_case}
            COMMAND "${Python3_EXECUTABLE}"
               "${CMAKE_SOURCE_DIR}/scripts/piped-work/test_fork_features.py"
               --executable "$<TARGET_FILE:Audacity>"
               --work-root "${CMAKE_BINARY_DIR}/_fork-tests"
               --case "${_case}"
               --ffmpeg "${_media_tools}/ffmpeg${CMAKE_EXECUTABLE_SUFFIX}"
               --ffprobe "${_media_tools}/ffprobe${CMAKE_EXECUTABLE_SUFFIX}")
         set_tests_properties(fork-${_case} PROPERTIES RUN_SERIAL TRUE TIMEOUT 300)
      endforeach()
      if(CMAKE_HOST_WIN32)
         set_tests_properties(fork-preview-soak PROPERTIES TIMEOUT 360)
         set_tests_properties(fork-project-compatibility PROPERTIES TIMEOUT 600)
      endif()
   endif()
endif()
