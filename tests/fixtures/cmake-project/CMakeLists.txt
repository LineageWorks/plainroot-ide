cmake_minimum_required(VERSION 3.20)
project(PlainrootIDECMakeFixture LANGUAGES C)

add_executable(cmake-fixture main.c)
enable_testing()
add_test(NAME fixture.smoke COMMAND cmake-fixture "two words")
add_subdirectory(nested)
install(TARGETS cmake-fixture RUNTIME DESTINATION bin)
