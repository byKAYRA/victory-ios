add_library(gta6rt_ios_jit STATIC JITAllocator.c)
target_include_directories(gta6rt_ios_jit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(gta6rt_ios_jit PUBLIC "-framework Foundation")
