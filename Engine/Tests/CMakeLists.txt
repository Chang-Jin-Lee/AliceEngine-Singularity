# SPDX-License-Identifier: MIT
# 테스트는 모듈마다 파일 하나. 러너는 하나로 합친다(링크 시간이 훨씬 짧다).

set(ALICE_TEST_SOURCES
    TestFramework.h
    TestFramework.cpp
    Main.cpp
    Foundation_Tests.cpp
    Doc_Value_Tests.cpp
    Doc_Yaml_Tests.cpp
    Doc_Json_Tests.cpp
    Doc_RoundTrip_Tests.cpp
)

set(ALICE_TEST_DEPS Alice.Foundation Alice.Doc)

if(TARGET Alice.Editor.Model)
    list(APPEND ALICE_TEST_SOURCES Editor_Tests.cpp Editor_Layout_Tests.cpp Editor_Play_Tests.cpp Editor_Physics_Tests.cpp Terminal_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Editor.Model)
    if(WIN32)
        list(APPEND ALICE_TEST_DEPS Alice.Editor.Terminal)
    endif()
endif()

if(TARGET Alice.Runtime)
    list(APPEND ALICE_TEST_SOURCES Runtime_ECS_Tests.cpp Runtime_Scene_Tests.cpp Physics_Tests.cpp Runtime_FrameLoop_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Runtime)
endif()

if(TARGET Alice.Schema)
    list(APPEND ALICE_TEST_SOURCES Schema_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Schema)
endif()

if(TARGET Alice.Verbs)
    # 골든 진단은 파싱·스키마·동사 검사를 전부 거치므로 Verbs 가 있을 때만 붙는다.
    list(APPEND ALICE_TEST_SOURCES Verbs_Tests.cpp Diagnostics_Golden_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Verbs)
endif()

if(TARGET Alice.Play)
    list(APPEND ALICE_TEST_SOURCES Play_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Play)
    if(TARGET Alice.Runtime)
        list(APPEND ALICE_TEST_SOURCES Play_FrameLoop_Tests.cpp)
    endif()
endif()
if(TARGET Alice.Asset)
    list(APPEND ALICE_TEST_SOURCES Gltf_Tests.cpp AssetRef_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Asset)
endif()
if(TARGET Alice.Audio)
    list(APPEND ALICE_TEST_SOURCES Audio_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.Audio)
endif()

if(TARGET Alice.RHI)
    list(APPEND ALICE_TEST_SOURCES RHI_Tests.cpp)
    list(APPEND ALICE_TEST_DEPS Alice.RHI)
endif()

alice_executable(Alice.Tests
    FOLDER "Tests"
    SOURCES ${ALICE_TEST_SOURCES}
    DEPS    ${ALICE_TEST_DEPS}
)

# 게임 폴더(Games/)를 읽는 테스트가 저장소 위치를 안다.
target_compile_definitions(Alice.Tests PRIVATE ALICE_REPO_DIR="${PROJECT_SOURCE_DIR}")

add_test(NAME Alice.Tests COMMAND Alice.Tests)

if(TARGET alice)
    add_test(NAME Alice.Platformer.Content COMMAND alice check "${PROJECT_SOURCE_DIR}/Testing/PlatformerDemo" --json)
    add_test(NAME Alice.Platformer.Format COMMAND alice fmt "${PROJECT_SOURCE_DIR}/Testing/PlatformerDemo" --check)
endif()

if(TARGET Alice.Editor)
    add_test(NAME Alice.Editor.Smoke COMMAND Alice.Editor --smoke-test --project "${PROJECT_SOURCE_DIR}/Samples/CubePlayground")
    set_tests_properties(Alice.Editor.Smoke PROPERTIES TIMEOUT 20)
    add_test(NAME Alice.Editor.PlatformerSmoke COMMAND Alice.Editor --smoke-test --project "${PROJECT_SOURCE_DIR}/Testing/PlatformerDemo")
    set_tests_properties(Alice.Editor.PlatformerSmoke PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE)
    set_tests_properties(Alice.Editor.Smoke PROPERTIES RUN_SERIAL TRUE)
endif()

# CI 와 AI 도구는 JSON 결과를 읽는다.
add_test(NAME Alice.Tests.Json COMMAND Alice.Tests --json)
set_tests_properties(Alice.Tests.Json PROPERTIES DISABLED TRUE)

# Explicit target keeps measurements separate from correctness tests.
if(TARGET Alice.Runtime)
    target_sources(Alice.Tests PRIVATE "${PROJECT_SOURCE_DIR}/Testing/PlatformerDemo/CustomPhysicsExample.cpp")
    add_executable(Alice.PhysicsBench "${PROJECT_SOURCE_DIR}/Testing/PlatformerDemo/Benchmark.cpp")
    alice_apply_common_settings(Alice.PhysicsBench)
    target_link_libraries(Alice.PhysicsBench PRIVATE Alice.Runtime)
endif()
