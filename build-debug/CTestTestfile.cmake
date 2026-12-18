# CMake generated Testfile for 
# Source directory: /workspace/tiny-agent
# Build directory: /workspace/tiny-agent/build-debug
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test([=[tiny_agent_tests]=] "/workspace/tiny-agent/build-debug/tiny_agent_tests")
set_tests_properties([=[tiny_agent_tests]=] PROPERTIES  _BACKTRACE_TRIPLES "/workspace/tiny-agent/CMakeLists.txt;73;add_test;/workspace/tiny-agent/CMakeLists.txt;0;")
subdirs("_deps/httplib-build")
