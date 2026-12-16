# Both standalone libraries embed the same syncframe reader. Importing it here
# does not configure the PCM decoder, its FFmpeg adapter or its tests.
include_guard(GLOBAL)
add_library(dekophony_eac3_reader OBJECT "${CMAKE_CURRENT_LIST_DIR}/../src/eac3_reader.cpp")
dekophony_component(dekophony_eac3_reader)
target_include_directories(dekophony_eac3_reader PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../include")
