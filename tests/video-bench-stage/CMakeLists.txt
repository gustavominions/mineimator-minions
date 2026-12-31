cmake_minimum_required(VERSION 3.18)
project(VideoBench LANGUAGES CXX)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
find_package(Qt5 5.15.19 EXACT CONFIG REQUIRED COMPONENTS Gui PATHS "${QT_ROOT}" NO_DEFAULT_PATH)
find_package(Threads REQUIRED)
add_executable(video_bench video_bench.cpp legacy_video.cpp ../../CppProject/Asset/Video.cpp)
target_compile_features(video_bench PRIVATE cxx_std_17)
target_compile_options(video_bench PRIVATE -UNDEBUG)
target_include_directories(video_bench PRIVATE ../../CppProject "${MEDIA_ROOT}/include")
target_link_libraries(video_bench PRIVATE
  "${MEDIA_ROOT}/lib/libavformat.a"
  "${MEDIA_ROOT}/lib/libavcodec.a"
  "${MEDIA_ROOT}/lib/libswresample.a"
  "${MEDIA_ROOT}/lib/libswscale.a"
  "${MEDIA_ROOT}/lib/libavutil.a"
  "${MEDIA_ROOT}/lib/libx264.a"
  Qt5::Gui Qt5::Core Threads::Threads ${CMAKE_DL_LIBS} m z
)
