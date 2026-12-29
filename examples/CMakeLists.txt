cmake_minimum_required(VERSION 3.16)
project(OpenDPlayExamples LANGUAGES C)

find_package(OpenDPlay 0.1 CONFIG REQUIRED)
add_executable(odp_peer peer.c)
target_link_libraries(odp_peer PRIVATE OpenDPlay::opendplay)

if(WIN32)
    # Independent comparison peer. Uses the system COM API only.
    add_executable(dplay_peer directplay.c)
    target_compile_features(dplay_peer PRIVATE c_std_11)
    target_link_libraries(dplay_peer PRIVATE ole32)
endif()
