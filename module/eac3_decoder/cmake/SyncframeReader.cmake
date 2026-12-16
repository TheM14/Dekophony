# Both standalone libraries embed the same syncframe reader. Importing it here
# does not configure the PCM decoder, its FFmpeg adapter or its tests.
include_guard(GLOBAL)
add_library(joc_eac3_reader OBJECT "${CMAKE_CURRENT_LIST_DIR}/../src/eac3_reader.cpp")
joc_component(joc_eac3_reader)
target_include_directories(joc_eac3_reader PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../include")
