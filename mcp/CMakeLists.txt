# The MCP server's tools, and the piece a file holds (PLAN §9): what
# `blockwright-cli mcp` serves over stdio.
add_library(blockwright_mcp STATIC file_piece.cpp server.cpp tools.cpp)
target_include_directories(blockwright_mcp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(blockwright_mcp PUBLIC blockwright_cli_io blockwright::core blockwright::render Qt6::Core PRIVATE Qt6::Gui)
target_compile_options(blockwright_mcp PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>)
