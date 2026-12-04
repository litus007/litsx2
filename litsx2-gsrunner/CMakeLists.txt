add_executable(litsx2-gsrunner)

if (PACKAGE_MODE)
	install(TARGETS litsx2-gsrunner DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
	install(TARGETS litsx2-gsrunner DESTINATION ${CMAKE_SOURCE_DIR}/bin)
endif()

target_sources(litsx2-gsrunner PRIVATE
	Main.cpp
)

target_include_directories(litsx2-gsrunner PRIVATE
	"${CMAKE_BINARY_DIR}/common/include"
	"${CMAKE_SOURCE_DIR}/litsx2"
)

target_link_libraries(litsx2-gsrunner PRIVATE
	LITSX2_FLAGS
	Litsx2
)
