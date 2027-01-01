# The MCP server's tools, and the piece a file holds (PLAN §9): what
# `blockwright-cli mcp` serves over stdio, and the socket it reaches the editor
# on.
add_library(blockwright_mcp STATIC file_piece.cpp link.cpp link.h server.cpp tools.cpp)
set_target_properties(blockwright_mcp PROPERTIES AUTOMOC ON)
target_include_directories(blockwright_mcp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(blockwright_mcp PUBLIC blockwright_cli_io blockwright::core blockwright::render Qt6::Core Qt6::Network PRIVATE Qt6::Gui)
target_compile_options(blockwright_mcp PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>)
