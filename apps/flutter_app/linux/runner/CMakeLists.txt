cmake_minimum_required(VERSION 3.13)
project(runner LANGUAGES CXX)

# Define the application target. To change its name, change BINARY_NAME in the
# top-level CMakeLists.txt, not the value here, or `flutter run` will no longer
# work.
#
# Any new source files that you add to the application should be added here.
add_executable(${BINARY_NAME}
  "main.cc"
  "my_application.cc"
  "${FLUTTER_MANAGED_DIR}/generated_plugin_registrant.cc"
)

# Apply the standard set of build settings. This can be removed for applications
# that need different build settings.
apply_standard_settings(${BINARY_NAME})

# Add preprocessor definitions for the application ID.
add_definitions(-DAPPLICATION_ID="${APPLICATION_ID}")

# Add dependency libraries. Add any application-specific dependencies here.
target_link_libraries(${BINARY_NAME} PRIVATE flutter)
target_link_libraries(${BINARY_NAME} PRIVATE PkgConfig::GTK)

target_include_directories(${BINARY_NAME} PRIVATE "${CMAKE_SOURCE_DIR}")

# What the user starts is the launcher; it looks for the libraries of the system first. The app itself lies beside it, for it looks for its data there.
set_target_properties(${BINARY_NAME} PROPERTIES OUTPUT_NAME "${BINARY_NAME}.bin")
add_executable(launcher "launcher.cc")
apply_standard_settings(launcher)
set_target_properties(launcher PROPERTIES OUTPUT_NAME "${BINARY_NAME}" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/intermediates_do_not_run" SKIP_BUILD_RPATH ON INSTALL_RPATH "")
target_link_libraries(launcher PRIVATE ${CMAKE_DL_LIBS})
target_link_options(launcher PRIVATE -static-libgcc -static-libstdc++ -Wl,--as-needed)
