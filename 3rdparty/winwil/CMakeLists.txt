add_library(litsx2-wil INTERFACE)
target_include_directories(litsx2-wil INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_library(WIL::WIL ALIAS litsx2-wil)
