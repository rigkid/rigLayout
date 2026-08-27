file(READ "${CMAKE_CURRENT_LIST_DIR}/pack.json" PACK_JSON)
string(JSON PACK_NAME GET "${PACK_JSON}" name)

include("${RIGKIT_ROOT}/cmake/ImVarFontCore.cmake")

add_library(${PACK_NAME} STATIC
	src/rigLayout.cpp
	src/rigLayout.h
	src/LayoutCompose.cpp
	src/LayoutCompose.h
	src/LayoutMeasure.cpp
	src/LayoutMeasure.h
)
target_link_libraries(${PACK_NAME} PUBLIC rigkit)
if(TARGET imvarfont_core)
	target_link_libraries(${PACK_NAME} PUBLIC imvarfont_core)
endif()
if(TARGET rigComponent)
	target_link_libraries(${PACK_NAME} PUBLIC rigComponent)
endif()
if(TARGET rigProject)
	target_link_libraries(${PACK_NAME} PUBLIC rigProject)
endif()
if(TARGET rigStoryComponent)
	target_link_libraries(${PACK_NAME} PUBLIC rigStoryComponent)
endif()
if(TARGET rigLayoutComponent)
	target_link_libraries(${PACK_NAME} PUBLIC rigLayoutComponent)
endif()
target_include_directories(${PACK_NAME} PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/src>
)
message(STATUS "Configured pack: ${PACK_NAME}")
