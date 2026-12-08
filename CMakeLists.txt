cmake_minimum_required(VERSION 3.22)

project(NodetoolInstruments VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.12
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

set(NODETOOL_PLUGINS
    grainy
    dreadx
    worldx
    physix
    choirx
    rhodex
    dxxx
    drumx
    impactx
    junox
    moogx
    prophetx
    bassx
    hammondx
    guitarx
)

foreach(plugin IN LISTS NODETOOL_PLUGINS)
    add_subdirectory("plugins/${plugin}")
endforeach()
