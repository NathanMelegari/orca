cmake_minimum_required(VERSION 3.28)
project(Orca VERSION 0.1)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(orca)

set(ORCA_HTTP_HEADER
	http/orca_http.h
)

set(ORCA_HTTP_SOURCES
	http/app.c
	http/server.c
	http/request.c
	http/response.c
	http/router.c
	http/utils.c
)

target_sources(orca
	PRIVATE
		${ORCA_HTTP_SOURCES}
	PUBLIC
		FILE_SET HEADERS
		BASE_DIRS http
		FILES
			${ORCA_HTTP_HEADER}
)

target_compile_features(orca PUBLIC cxx_std_20)
