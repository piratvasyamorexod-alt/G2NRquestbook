cmake_minimum_required(VERSION 3.21)
project(QuestBookTests LANGUAGES CXX RC)
enable_testing()

add_executable(list-navigation list_navigation.cpp)
target_compile_features(list-navigation PRIVATE cxx_std_17)
add_test(NAME list-navigation COMMAND list-navigation)

add_executable(mouse-input mouse_input.cpp ../src/quest_cursor.rc)
target_include_directories(mouse-input PRIVATE ../src)
target_compile_features(mouse-input PRIVATE cxx_std_17)
add_test(NAME mouse-input COMMAND mouse-input)

add_executable(log-recency log_recency.cpp)
target_compile_features(log-recency PRIVATE cxx_std_17)
add_test(NAME log-recency COMMAND log-recency)

add_executable(mouse-direct-input mouse_direct_input.cpp)
target_compile_features(mouse-direct-input PRIVATE cxx_std_17)
add_test(NAME mouse-direct-input COMMAND mouse-direct-input)

add_executable(archolos-text archolos_text.cpp)
target_compile_features(archolos-text PRIVATE cxx_std_17)
add_test(NAME archolos-text COMMAND archolos-text)

add_executable(native-snapshot native_snapshot.cpp)
target_compile_features(native-snapshot PRIVATE cxx_std_17)
add_test(NAME native-snapshot COMMAND native-snapshot)
add_test(NAME no-native-vm-hook COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/no_native_vm_hook.cmake)

add_executable(journal-input journal_input.cpp)
target_compile_features(journal-input PRIVATE cxx_std_17)
add_test(NAME journal-input COMMAND journal-input)

add_executable(bounty-layout bounty_layout.cpp)
target_compile_features(bounty-layout PRIVATE cxx_std_17)
add_test(NAME bounty-layout COMMAND bounty-layout)
