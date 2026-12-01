# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-transport tst_transport.cpp)
target_link_libraries(tst-transport PRIVATE A2uiTransport Qt6::Test)
if(A2UI_WITH_WEBSOCKETS AND TARGET Qt6::WebSockets)
    target_link_libraries(tst-transport PRIVATE Qt6::WebSockets)
endif()
target_compile_definitions(tst-transport PRIVATE A2UI_AGENT_RUNNER="${PROJECT_SOURCE_DIR}/samples/agent/run.sh")
a2ui_target_defaults(tst-transport)
add_test(NAME transport-unit COMMAND tst-transport sessionQueuedOrigins sessionQueuedPeerReplies sessionDeletedLocalOrigins sessionUnrelatedLocalErrorDuringInput sessionLocalCallRefused singleDeferredCreateStaysOrdered receiveWaitsForCleanupCompletion sessionEndpointHandoff failedSendKeepsReplacement websocketFailureKeepsReplacement websocketEmptyInputBound sessionRejectsExistingListener sessionAttachmentConflict sessionPreservesLocalSurface sessionKeepsLocalSurfaceTraffic stoppedSessionCannotClearReplacement sessionHandoffDuringCancellation sessionReadyProperty sessionReadyReentrancy sessionContainsSendExceptions websocketInvalidReplacement websocketReplacement jsonlStartResult jsonlFairnessAndEof websocketFinalFrames websocketInputBound fragmented garbage eof limits backpressure teardown sessionHandshake sessionTeardown sessionRpcRoundTrips sessionRpcDisconnectReconnect sessionRpcDisconnectInsideSend sessionRpcSendDataModelMetadata disconnectCompletionDestroysSession stopCompletionDestroysSession disconnectCompletionDestroysProcessor deferredCleanupPreservesNextPeer nestedCleanupDoesNotPoll deferredFramesStayOrdered frameDuringDeferredDeliveryWaits deferredFramesAreBounded deferredFramesDropOnEpochChange stdioDevice websocket)
add_test(NAME transport-scripted-stdio COMMAND tst-transport scripted:stdio)
if(A2UI_WITH_WEBSOCKETS AND TARGET Qt6::WebSockets)
    add_test(NAME transport-scripted-websocket COMMAND tst-transport scripted:websocket)
endif()
add_test(NAME transport-agent-sdk COMMAND "${CMAKE_COMMAND}" -E env
    "UV_PROJECT_ENVIRONMENT=${PROJECT_SOURCE_DIR}/build/agent/venv"
    "UV_CACHE_DIR=${PROJECT_SOURCE_DIR}/build/agent/cache" "PYTHONDONTWRITEBYTECODE=1"
    "PYTHONPATH=${PROJECT_SOURCE_DIR}/third_party/a2ui/python/a2ui_agent/src:${PROJECT_SOURCE_DIR}/third_party/a2ui/python/a2ui_core/src"
    "${UV_EXECUTABLE}" run --frozen --project "${PROJECT_SOURCE_DIR}/samples/agent" python "${CMAKE_CURRENT_SOURCE_DIR}/test_agent.py")
set_tests_properties(transport-agent-sdk PROPERTIES LABELS transport TIMEOUT 90)
set_tests_properties(transport-unit transport-scripted-stdio PROPERTIES LABELS transport TIMEOUT 90)
if(A2UI_WITH_WEBSOCKETS AND TARGET Qt6::WebSockets)
    set_tests_properties(transport-scripted-websocket PROPERTIES LABELS transport TIMEOUT 90)
endif()

qt_add_executable(tst-cockpit-acceptance tst_cockpit_acceptance.cpp tst_cockpit_acceptance.h)
target_link_libraries(tst-cockpit-acceptance PRIVATE A2uiCockpitHost Qt6::Test)
target_compile_definitions(tst-cockpit-acceptance PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
    A2UI_COCKPIT_DIR="${PROJECT_SOURCE_DIR}/samples/cockpit"
    A2UI_AGENT_RUNNER="${PROJECT_SOURCE_DIR}/samples/agent/run.sh")
a2ui_target_defaults(tst-cockpit-acceptance)
add_dependencies(tst-cockpit-acceptance A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME cockpit-acceptance COMMAND tst-cockpit-acceptance)
set_tests_properties(cockpit-acceptance PROPERTIES LABELS "transport;acceptance" TIMEOUT 90
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
