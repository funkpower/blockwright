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

# The live link: the command on the window's open document.
add_executable(blockwright-agent-link-tests test_agent_link.cpp)
target_link_libraries(blockwright-agent-link-tests PRIVATE blockwright_app Catch2::Catch2)
target_compile_definitions(blockwright-agent-link-tests PRIVATE BW_CLI="$<TARGET_FILE:blockwright-cli>")
add_dependencies(blockwright-agent-link-tests blockwright-cli)
if(WIN32)
  bw_windows_resources(blockwright-agent-link-tests)
endif()
add_test(NAME agent_link COMMAND blockwright-agent-link-tests)
set_tests_properties(agent_link PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
