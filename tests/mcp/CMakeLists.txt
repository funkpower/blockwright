# The MCP server (PLAN §9): what an agent may not do, one undo step a call,
# and a session over stdio.
add_executable(blockwright-mcp-tests test_mcp.cpp)
target_link_libraries(blockwright-mcp-tests PRIVATE blockwright_mcp Catch2::Catch2WithMain)
target_compile_definitions(blockwright-mcp-tests PRIVATE
  BW_CLI="$<TARGET_FILE:blockwright-cli>"
  BW_SAMPLES_SOURCE="${PROJECT_SOURCE_DIR}/samples")
add_dependencies(blockwright-mcp-tests blockwright-cli)
if(WIN32)
  bw_windows_resources(blockwright-mcp-tests)
endif()
catch_discover_tests(blockwright-mcp-tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
