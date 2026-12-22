file(READ "${CMAKE_CURRENT_LIST_DIR}/pack.json" PACK_JSON)
string(JSON PACK_NAME GET "${PACK_JSON}" name)

include("${RIGKIT_ROOT}/cmake/ImVarFontCore.cmake")

add_library(${PACK_NAME} STATIC
	src/rigLayout.cpp
	src/rigLayout.h
	src/LayoutCompose.cpp
	src/LayoutCompose.h
	src/LayoutComposeInternal.h
	src/LayoutComposeMasters.cpp
	src/LayoutComposePlace.cpp
	src/LayoutComposeStyles.cpp
	src/LayoutComposeWrap.cpp
	src/LayoutConditions.cpp
	src/LayoutConditions.h
	src/LayoutCover.cpp
	src/LayoutCover.h
	src/LayoutGrid.cpp
	src/LayoutGrid.h
	src/LayoutHyphen.cpp
	src/LayoutHyphen.h
	src/LayoutMasters.cpp
	src/LayoutMasters.h
	src/LayoutMeasure.cpp
	src/LayoutMeasure.h
	src/LayoutOps.cpp
	src/LayoutOps.h
	src/LayoutOpsImages.cpp
	src/LayoutSerializers.cpp
	src/LayoutSerializers.h
	src/LayoutWrapObstacles.cpp
	src/LayoutWrapObstacles.h
	src/SerializerHelpers.h
	src/StorySerializers.cpp
	src/StorySerializers.h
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
if(NOT TARGET rigStoryComponent)
	if(DEFINED RIGKIT_ROOT AND NOT RIGKIT_ROOT STREQUAL "")
		set(_dep "${RIGKIT_ROOT}/packs/rigStoryComponent")
	else()
		set(_dep "${CMAKE_SOURCE_DIR}/packs/rigStoryComponent")
	endif()
	if(EXISTS "${_dep}/CMakeLists.txt")
		add_subdirectory("${_dep}" "${CMAKE_BINARY_DIR}/packs/rigStoryComponent")
	endif()
endif()
if(TARGET rigStoryComponent)
	target_link_libraries(${PACK_NAME} PUBLIC rigStoryComponent)
endif()
if(TARGET rigLayoutComponent)
	target_link_libraries(${PACK_NAME} PUBLIC rigLayoutComponent)
endif()
if(NOT TARGET rigColorspace)
	if(DEFINED RIGKIT_ROOT AND NOT RIGKIT_ROOT STREQUAL "")
		set(_dep "${RIGKIT_ROOT}/packs/rigColorspace")
	else()
		set(_dep "${CMAKE_SOURCE_DIR}/packs/rigColorspace")
	endif()
	if(EXISTS "${_dep}/CMakeLists.txt")
		add_subdirectory("${_dep}" "${CMAKE_BINARY_DIR}/packs/rigColorspace")
	endif()
endif()
if(TARGET rigColorspace)
	target_link_libraries(${PACK_NAME} PUBLIC rigColorspace)
endif()
if(NOT TARGET rigImage)
	if(DEFINED RIGKIT_ROOT AND NOT RIGKIT_ROOT STREQUAL "")
		set(_dep "${RIGKIT_ROOT}/packs/rigImage")
	else()
		set(_dep "${CMAKE_SOURCE_DIR}/packs/rigImage")
	endif()
	if(EXISTS "${_dep}/CMakeLists.txt")
		add_subdirectory("${_dep}" "${CMAKE_BINARY_DIR}/packs/rigImage")
	endif()
endif()
if(TARGET rigImage)
	target_link_libraries(${PACK_NAME} PUBLIC rigImage)
endif()
target_include_directories(${PACK_NAME} PUBLIC
	$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/src>
)
message(STATUS "Configured pack: ${PACK_NAME}")
