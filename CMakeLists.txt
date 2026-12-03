cmake_minimum_required(VERSION 3.20)
project(NucleusGraphicsWrapper VERSION 1.0.0 LANGUAGES C CXX)

if(NOT WIN32)
  message(FATAL_ERROR "This project requires a Windows target (x64 or x86)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
  add_compile_options(/utf-8)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(MINHOOK_HDE third_party/minhook/src/hde/hde64.c)
  set(D3D8TO9_SRCS "")
else()
  set(MINHOOK_HDE third_party/minhook/src/hde/hde32.c)
  set(D3D8TO9_SRCS
    third_party/d3d8to9/source/d3d8to9_base.cpp
    third_party/d3d8to9/source/d3d8to9_device.cpp
    third_party/d3d8to9/source/d3d8to9_index_buffer.cpp
    third_party/d3d8to9/source/d3d8to9_surface.cpp
    third_party/d3d8to9/source/d3d8to9_swap_chain.cpp
    third_party/d3d8to9/source/d3d8to9_texture.cpp
    third_party/d3d8to9/source/d3d8to9_vertex_buffer.cpp
    third_party/d3d8to9/source/d3d8to9_volume.cpp
    third_party/d3d8to9/source/d3d8types.cpp
    third_party/d3d8to9/source/interface_query.cpp
  )
endif()

add_library(minhook STATIC
  third_party/minhook/src/buffer.c
  third_party/minhook/src/hook.c
  third_party/minhook/src/trampoline.c
  ${MINHOOK_HDE}
)
target_include_directories(minhook PUBLIC third_party/minhook/include)

add_library(NucleusGraphicsWrapper SHARED
  src/log.cpp
  src/config.cpp
  src/fps_limiter.cpp
  src/window_hooks.cpp
  src/dxgi_hooks.cpp
  src/d3d9_hooks.cpp
  src/d3d8_hooks.cpp
  src/d3d8_to9_bridge.cpp
  src/ddraw_hooks.cpp
  src/ddraw_to9.cpp
  src/dinput_hooks.cpp
  src/opengl_hooks.cpp
  src/xinput_hooks.cpp
  src/main.cpp
  ${D3D8TO9_SRCS}
)
target_include_directories(NucleusGraphicsWrapper PRIVATE src third_party/d3d8to9/source)
target_link_libraries(NucleusGraphicsWrapper PRIVATE minhook user32 gdi32 winmm dxguid)
target_compile_definitions(NucleusGraphicsWrapper PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE D3D8TO9NOLOG)
set_target_properties(NucleusGraphicsWrapper PROPERTIES PREFIX "" SUFFIX ".asi")

if(MSVC)
  target_compile_options(NucleusGraphicsWrapper PRIVATE /W4 /EHsc)
endif()
