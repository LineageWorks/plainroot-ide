add_custom_target(fixture-data
  COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_BINARY_DIR}/generated.txt")
add_test(NAME fixture.nested COMMAND cmake-fixture)
