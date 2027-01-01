cmake_minimum_required(VERSION 4.2)
project(TaskMambler VERSION 0.1.0 LANGUAGES CXX RC)

include(FetchContent)
FetchContent_Declare(Dcl
    GIT_REPOSITORY https://github.com/DOCaCola/DCL.git
    GIT_TAG df8d24771bff3663d23aff11e3e1c31414b7c785 # v0.1.0
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(Dcl)

add_executable(task_mambler WIN32
    src/app/app_history_view.cpp
    src/app/clipboard.cpp
    src/app/command_bar.cpp
    src/app/command_line.cpp
    src/app/compact_view.cpp
    src/app/details_view.cpp
    src/app/dialog_layout.cpp
    src/app/dump_dialogs.cpp
    src/app/list_page.cpp
    src/app/live_dump_dialogs.cpp
    src/app/main.cpp
    src/app/main_form.cpp
    src/app/measurement.cpp
    src/app/options_form.cpp
    src/app/page_views.cpp
    src/app/performance_view.cpp
    src/app/process_icons.cpp
    src/app/process_menu.cpp
    src/app/processes_view.cpp
    src/app/recovery_form.cpp
    src/app/select_columns_form.cpp
    src/app/select_items_form.cpp
    src/app/send_message_form.cpp
    src/app/services_view.cpp
    src/app/shell_commands.cpp
    src/app/single_instance.cpp
    src/app/snapshot_worker.cpp
    src/app/startup_view.cpp
    src/app/table_page.cpp
    src/app/task_commands.cpp
    src/app/usage.cpp
    src/app/users_view.cpp
    src/app/wait_chain_form.cpp
    src/controls/accessibility.cpp
    src/controls/caption_bar.cpp
    src/controls/command_icons.cpp
    src/controls/painting.cpp
    src/controls/palette.cpp
    src/controls/performance_list.cpp
    src/controls/performance_graph.cpp
    src/controls/engine_graphs.cpp
    src/controls/processor_graphs.cpp
    src/controls/resource_table.cpp
    src/controls/resource_table_peer.cpp
    src/controls/segment_bar.cpp
    src/controls/stat_table.cpp
    src/model/format.cpp
    src/model/monitor_model.cpp
    src/model/process_changes.cpp
    src/model/process_tree.cpp
    src/model/search.cpp
    src/model/settings.cpp
    src/model/text.cpp
    src/model/ui_text.cpp
    src/model/wait_chain.cpp
    src/sample/sample_system.cpp
    src/system/administrator_start.cpp
    src/system/app_history_collector.cpp
    src/system/app_tile.cpp
    src/system/device_collector.cpp
    src/system/hardware_sample.cpp
    src/system/hardware_worker.cpp
    src/system/file_version.cpp
    src/system/inventory_collector.cpp
    src/system/live_kernel_dump.cpp
    src/system/network_monitor.cpp
    src/system/perf_query.cpp
    src/system/process_collector.cpp
    src/system/refresh_trace.cpp
    src/system/recovery_source.cpp
    src/system/srum.cpp
    src/system/standard_access.cpp
    src/system/system_collector.cpp
    src/system/task_manager.cpp
    src/system/windows_system.cpp
    resources/TaskMambler.rc)
dcl_use_static_runtime(task_mambler)
# rc /n ends every text of the string table with a null character (src/model/ui_text.hpp).
set_source_files_properties(resources/TaskMambler.rc resources/strings.rc PROPERTIES COMPILE_OPTIONS /n)
# Generated form headers live in the build tree, one directory per configuration. The rule
# regenerates them when the form or DCL's generator change.
set(generated_root "${PROJECT_BINARY_DIR}/generated/$<CONFIG>")
dcl_generate_form_header(task_mambler
    FORM forms/RecoveryForm.dclForm
    OUTPUT "${generated_root}/RecoveryForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/MainForm.dclForm
    OUTPUT "${generated_root}/MainForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/SendMessageForm.dclForm
    OUTPUT "${generated_root}/SendMessageForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/OptionsForm.dclForm
    OUTPUT "${generated_root}/OptionsForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/SelectItemsForm.dclForm
    OUTPUT "${generated_root}/SelectItemsForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/SelectColumnsForm.dclForm
    OUTPUT "${generated_root}/SelectColumnsForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/DumpProgressForm.dclForm
    OUTPUT "${generated_root}/DumpProgressForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/DumpResultForm.dclForm
    OUTPUT "${generated_root}/DumpResultForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/WaitChainForm.dclForm
    OUTPUT "${generated_root}/WaitChainForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/LiveDumpProgressForm.dclForm
    OUTPUT "${generated_root}/LiveDumpProgressForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/LiveDumpResultForm.dclForm
    OUTPUT "${generated_root}/LiveDumpResultForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/LiveDumpRetryForm.dclForm
    OUTPUT "${generated_root}/LiveDumpRetryForm.hpp")
dcl_generate_form_header(task_mambler
    FORM forms/LiveDumpMessageForm.dclForm
    OUTPUT "${generated_root}/LiveDumpMessageForm.hpp")
set_target_properties(task_mambler PROPERTIES
    OUTPUT_NAME TaskMambler
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
target_compile_options(task_mambler PRIVATE /W4 /permissive- /utf-8)
# Release builds also write a program database for crash analysis and profiling. /OPT:REF and
# /OPT:ICF keep the linker's Release optimizations, which /DEBUG would turn off.
set_property(TARGET task_mambler PROPERTY MSVC_DEBUG_INFORMATION_FORMAT
    "$<$<CONFIG:Debug,RelWithDebInfo,Release>:ProgramDatabase>")
target_link_options(task_mambler PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
target_compile_definitions(task_mambler PRIVATE
    TASK_MAMBLER_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    TASK_MAMBLER_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    TASK_MAMBLER_VERSION_PATCH=${PROJECT_VERSION_PATCH})
target_include_directories(task_mambler PRIVATE src "${generated_root}")
target_link_libraries(task_mambler PRIVATE
    msimg32 uxtheme comctl32 ntdll version powrprof setupapi cfgmgr32 iphlpapi ws2_32 dwmapi advapi32 shlwapi propsys
    windowscodecs runtimeobject xmllite taskschd
    wtsapi32 netapi32 wlanapi credui secur32 dbghelp ktmw32 delayimp)
# Only computers with wireless adapters load the WLAN client, only Create dump file loads
# the debug helper, and the credential, account and logon libraries load with the Users
# page's commands and account names.
target_link_options(task_mambler PRIVATE /DELAYLOAD:wlanapi.dll /DELAYLOAD:dbghelp.dll /DELAYLOAD:credui.dll
    /DELAYLOAD:netapi32.dll /DELAYLOAD:secur32.dll /DELAYLOAD:ktmw32.dll)
target_include_directories(task_mambler SYSTEM PRIVATE third_party)

enable_testing()
# Unit tests of the model.
add_executable(model_tests
    tests/model_tests.cpp
    src/system/hardware_sample.cpp
    src/system/hardware_worker.cpp
    src/system/refresh_trace.cpp
    src/app/command_line.cpp
    src/app/usage.cpp
    src/controls/painting.cpp
    src/controls/palette.cpp
    src/model/format.cpp
    src/model/process_changes.cpp
    src/model/process_tree.cpp
    src/model/settings.cpp
    src/model/text.cpp
    src/model/ui_text.cpp
    src/model/wait_chain.cpp
    src/system/task_manager.cpp
    resources/strings.rc)
dcl_use_static_runtime(model_tests)
set_target_properties(model_tests PROPERTIES CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
target_compile_options(model_tests PRIVATE /W4 /permissive- /utf-8)
target_include_directories(model_tests PRIVATE src)
target_include_directories(model_tests SYSTEM PRIVATE third_party)
target_link_libraries(model_tests PRIVATE ole32 uxtheme msimg32 runtimeobject advapi32 ktmw32)
add_test(NAME model_tests COMMAND model_tests)
# Selection tests of TResourceTable in a hidden form.
add_executable(table_tests
    tests/table_tests.cpp
    src/controls/accessibility.cpp
    src/controls/painting.cpp
    src/controls/palette.cpp
    src/controls/resource_table.cpp
    src/controls/resource_table_peer.cpp
    src/model/format.cpp
    src/model/text.cpp
    src/model/ui_text.cpp
    resources/strings.rc)
dcl_use_static_runtime(table_tests)
set_target_properties(table_tests PROPERTIES CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
target_compile_options(table_tests PRIVATE /W4 /permissive- /utf-8)
target_include_directories(table_tests PRIVATE src)
target_link_libraries(table_tests PRIVATE uxtheme msimg32 runtimeobject)
add_test(NAME table_tests COMMAND table_tests)

# The budgets hold for the Release build only.
find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
# The machine's start-to-first-paint floor, which the first paint budget is measured against.
add_executable(first_paint_floor WIN32 tools/first_paint_floor.cpp)
set_target_properties(first_paint_floor PROPERTIES CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
target_compile_features(first_paint_floor PRIVATE cxx_std_20)
target_compile_definitions(first_paint_floor PRIVATE UNICODE _UNICODE)
target_link_libraries(first_paint_floor PRIVATE comctl32)
target_link_options(first_paint_floor PRIVATE
    "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'")
add_test(NAME resource_budgets
    COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/check_budgets.py" "$<TARGET_FILE:task_mambler>"
        --floor "$<TARGET_FILE:first_paint_floor>"
    CONFIGURATIONS Release)
set_tests_properties(resource_budgets PROPERTIES LABELS budget TIMEOUT 600 RUN_SERIAL TRUE)

# The UI Automation trees of the pages against the recorded ones in tests/uia. Run
# tools/check_uia_trees.py with --update to record them.
add_executable(uia_tree_dump tools/uia_tree_dump.cpp)
set_target_properties(uia_tree_dump PROPERTIES CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
target_compile_features(uia_tree_dump PRIVATE cxx_std_20)
target_compile_options(uia_tree_dump PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(uia_tree_dump PRIVATE UNICODE _UNICODE)
target_link_libraries(uia_tree_dump PRIVATE ole32 oleaut32 uiautomationcore)
add_test(NAME uia_trees
    COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/check_uia_trees.py" "$<TARGET_FILE:task_mambler>"
        --dump "$<TARGET_FILE:uia_tree_dump>" --trees "${PROJECT_SOURCE_DIR}/tests/uia")
set_tests_properties(uia_trees PROPERTIES LABELS uia TIMEOUT 300 RUN_SERIAL TRUE)

# Screenshots of the pages on a private desktop against the recorded ones in
# tests/screenshots/<dpi>. Run tools/check_screenshots.py with --update to record them.
add_executable(desktop_capture tools/desktop_capture.cpp)
set_target_properties(desktop_capture PROPERTIES CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
target_compile_features(desktop_capture PRIVATE cxx_std_20)
target_compile_options(desktop_capture PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(desktop_capture PRIVATE UNICODE _UNICODE)
add_test(NAME screenshots
    COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/check_screenshots.py" "$<TARGET_FILE:task_mambler>"
        --capture "$<TARGET_FILE:desktop_capture>" --pictures "${PROJECT_SOURCE_DIR}/tests/screenshots")
set_tests_properties(screenshots PROPERTIES LABELS screenshots TIMEOUT 300 RUN_SERIAL TRUE)

# Packaging is optional. The normal build also works without Inno Setup.
find_program(INNO_SETUP_7_COMPILER ISCC
    HINTS "$ENV{LOCALAPPDATA}/Programs/Inno Setup 7" "$ENV{ProgramFiles}/Inno Setup 7"
    NO_DEFAULT_PATH)
if(INNO_SETUP_7_COMPILER)
    add_custom_target(task_mambler_setup
        COMMAND "${INNO_SETUP_7_COMPILER}" "--output-dir=${PROJECT_BINARY_DIR}/setup/$<CONFIG>"
                "--define=AppVersion=${PROJECT_VERSION}" "--define=AppBinary=$<TARGET_FILE:task_mambler>"
                "${PROJECT_SOURCE_DIR}/installer/TaskMambler.iss"
        DEPENDS task_mambler
        VERBATIM)
endif()
