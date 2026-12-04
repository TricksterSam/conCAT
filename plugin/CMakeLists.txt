cmake_minimum_required(VERSION 3.22)
project(ReplacerPlugin VERSION 0.1.0 LANGUAGES C CXX)

# JUCE and clap-juce-extensions live outside the repo. Point these at your checkouts.
# In CI/CD (GitHub Actions), these are set via -DJUCE_DIR and -DCLAP_EXT_DIR
# For local builds, default to home directory
if(NOT JUCE_DIR)
  set(JUCE_DIR "$ENV{HOME}/src/JUCE" CACHE PATH "JUCE 8 checkout")
endif()
if(NOT CLAP_EXT_DIR)
  set(CLAP_EXT_DIR "$ENV{HOME}/src/clap-juce-extensions" CACHE PATH "clap-juce-extensions checkout")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(REPLACER_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(.. core)

# Only build plugins if JUCE and clap-juce-extensions directories exist
if(EXISTS "${JUCE_DIR}/CMakeLists.txt" AND EXISTS "${CLAP_EXT_DIR}/CMakeLists.txt")
  message(STATUS "Building plugins: JUCE found at ${JUCE_DIR}, clap-juce-extensions found at ${CLAP_EXT_DIR}")
  add_subdirectory(${JUCE_DIR} juce EXCLUDE_FROM_ALL)
  add_subdirectory(${CLAP_EXT_DIR} clap-ext EXCLUDE_FROM_ALL)

  juce_add_plugin(Replacer
      COMPANY_NAME "Replacer"
      PLUGIN_MANUFACTURER_CODE Rplc
      PLUGIN_CODE Rpl1
      FORMATS VST3 Standalone
      PRODUCT_NAME "Replacer"
      IS_SYNTH FALSE
      NEEDS_MIDI_INPUT FALSE
      NEEDS_MIDI_OUTPUT FALSE
      COPY_PLUGIN_AFTER_BUILD FALSE
      VST3_CATEGORIES Fx)

  target_sources(Replacer PRIVATE
      src/PluginProcessor.cpp
      src/PluginEditor.cpp)

  target_compile_definitions(Replacer PUBLIC
      JUCE_WEB_BROWSER=0
      JUCE_USE_CURL=0
      JUCE_VST3_CAN_REPLACE_VST2=0
      JUCE_DISPLAY_SPLASH_SCREEN=0
      JUCE_REPORT_APP_USAGE=0)

  target_link_libraries(Replacer
      PRIVATE
          replacer_core
          juce::juce_audio_utils
          juce::juce_dsp
      PUBLIC
          juce::juce_recommended_config_flags)

  clap_juce_extensions_plugin(TARGET Replacer
      CLAP_ID "org.replacer.replacer"
      CLAP_FEATURES audio-effect)

  # Headless processor test: ctest or ./build/ReplacerProcessorTest /path/to/bank.rdb
  juce_add_console_app(ReplacerProcessorTest PRODUCT_NAME "ReplacerProcessorTest")
  target_sources(ReplacerProcessorTest PRIVATE test/ProcessorTest.cpp src/PluginProcessor.cpp src/PluginEditor.cpp)
  target_compile_definitions(ReplacerProcessorTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1)
  target_link_libraries(ReplacerProcessorTest PRIVATE replacer_core juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)
else()
  if(NOT EXISTS "${JUCE_DIR}/CMakeLists.txt")
    message(WARNING "Skipping plugin build: JUCE not found at ${JUCE_DIR}")
  endif()
  if(NOT EXISTS "${CLAP_EXT_DIR}/CMakeLists.txt")
    message(WARNING "Skipping plugin build: clap-juce-extensions not found at ${CLAP_EXT_DIR}")
  endif()
endif()
