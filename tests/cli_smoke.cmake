# ctest driver: run the gateway CLI on examples/session.txt and compare with examples/session.expected.
execute_process(COMMAND ${GATEWAY} INPUT_FILE ${SRC}/examples/session.txt
                OUTPUT_VARIABLE actual RESULT_VARIABLE rc)
file(READ ${SRC}/examples/session.expected expected)
string(REPLACE "\r\n" "\n" actual "${actual}")
string(REPLACE "\r\n" "\n" expected "${expected}")
if(NOT rc EQUAL 0 OR NOT actual STREQUAL expected)
  message(FATAL_ERROR "gateway CLI output differs (exit ${rc}):\n--- actual ---\n${actual}--- expected ---\n${expected}")
endif()
