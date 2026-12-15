qt_add_executable(tst_planner tst_planner.cpp)
target_link_libraries(tst_planner PRIVATE nebula_core Qt6::Test)
add_test(NAME planner COMMAND tst_planner)

qt_add_executable(tst_config tst_config.cpp)
target_link_libraries(tst_config PRIVATE nebula_core Qt6::Test)
add_test(NAME config COMMAND tst_config)

qt_add_executable(tst_audio tst_audio.cpp)
target_link_libraries(tst_audio PRIVATE nebula_core Qt6::Test)
add_test(NAME audio COMMAND tst_audio)

qt_add_executable(tst_output tst_output.cpp)
target_link_libraries(tst_output PRIVATE nebula_core Qt6::Test)
add_test(NAME output COMMAND tst_output)

qt_add_executable(tst_vr tst_vr.cpp)
target_link_libraries(tst_vr PRIVATE nebula_core Qt6::Test)
add_test(NAME vr COMMAND tst_vr)
set_tests_properties(vr PROPERTIES TIMEOUT 120)

qt_add_executable(tst_phase7 tst_phase7.cpp)
target_link_libraries(tst_phase7 PRIVATE nebula_core Qt6::Test)
add_test(NAME phase7_unit COMMAND tst_phase7)

qt_add_executable(tst_recovery tst_recovery.cpp)
target_link_libraries(tst_recovery PRIVATE nebula_core Qt6::Test)
target_compile_definitions(tst_recovery PRIVATE NEBULA_BIN="$<TARGET_FILE:nebula>")
add_dependencies(tst_recovery nebula)
add_test(NAME recovery COMMAND tst_recovery)

qt_add_executable(tst_p2 tst_p2.cpp)
target_link_libraries(tst_p2 PRIVATE nebula_core Qt6::Test)
add_test(NAME p2_contracts COMMAND tst_p2)
set_tests_properties(p2_contracts PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_stream tst_stream.cpp)
target_link_libraries(tst_stream PRIVATE nebula_core Qt6::Test)
add_test(NAME stream COMMAND tst_stream)
set_tests_properties(stream PROPERTIES TIMEOUT 120)

qt_add_executable(tst_recorder tst_recorder.cpp)
target_link_libraries(tst_recorder PRIVATE nebula_core Qt6::Test)
add_test(NAME recorder COMMAND tst_recorder)
set_tests_properties(recorder PROPERTIES TIMEOUT 240)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(NEBULA_CTEST_AUTH "${CMAKE_BINARY_DIR}/nebula-test-authorization.json")
    file(WRITE "${NEBULA_CTEST_AUTH}" "{\n  \"mode\": \"automated-testing\",\n  \"session_id\": \"ctest-${CMAKE_BUILD_TYPE}\",\n  \"project_dir\": \"${CMAKE_SOURCE_DIR}\",\n  \"expires_at\": \"2035-01-01T00:00:00Z\",\n  \"authorized_operations\": [\"recording\", \"streaming\", \"credentials\"],\n  \"temp_dirs\": [\"/tmp\", \"/var/tmp\"],\n  \"destinations\": [\"rtmp://127.0.0.1\", \"rtmp://localhost\"],\n  \"allow_build\": true,\n  \"allow_restart\": true,\n  \"allow_auto_fix\": true,\n  \"allow_git\": false,\n  \"allow_code_edits\": false\n}\n")
    file(CHMOD "${NEBULA_CTEST_AUTH}" PERMISSIONS OWNER_READ OWNER_WRITE)
    set(NEBULA_CTEST_ENV "QT_QPA_PLATFORM=offscreen;NEBULA_TEST_AUTHORIZATION=${NEBULA_CTEST_AUTH}")
    add_test(NAME mcp
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mcp_client.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(mcp PROPERTIES TIMEOUT 240 ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME audio_routing
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/audio_integration.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(audio_routing PROPERTIES TIMEOUT 360 ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME stream_integration
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/stream_integration.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(stream_integration PROPERTIES TIMEOUT 360
        ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME output_integration
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/output_integration.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(output_integration PROPERTIES TIMEOUT 480
        ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME vr_integration
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/vr_integration.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(vr_integration PROPERTIES TIMEOUT 420
        ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME phase7_integration
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/phase7_integration.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(phase7_integration PROPERTIES TIMEOUT 420
        ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME phase7_sustained
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/phase7_sustained.py
                --bin $<TARGET_FILE:nebula> --seconds 30)
    set_tests_properties(phase7_sustained PROPERTIES TIMEOUT 300
        ENVIRONMENT "${NEBULA_CTEST_ENV}")
    add_test(NAME p2_integration
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/p2_integration.py
                --bin $<TARGET_FILE:nebula>)
    set_tests_properties(p2_integration PROPERTIES TIMEOUT 240
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
