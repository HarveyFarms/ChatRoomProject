cmake_minimum_required(VERSION 3.16)
project(ChatRoomProject LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets Network Sql Multimedia MultimediaWidgets)
find_package(PkgConfig REQUIRED)
pkg_check_modules(Argon2 REQUIRED IMPORTED_TARGET libargon2)

add_executable(chat_server
    src/server.cpp
    src/Channel.cpp
    src/ChatArchive.cpp
    src/Authentication.cpp
    src/ModerationManager.cpp
    src/User.cpp
    src/PasswordHasher.cpp
)
target_link_libraries(chat_server PRIVATE Qt6::Network Qt6::Sql PkgConfig::Argon2)

add_executable(chat_client WIN32 src/client.cpp src/MediaPreview.cpp)
target_link_libraries(chat_client PRIVATE Qt6::Widgets Qt6::Network Qt6::Multimedia Qt6::MultimediaWidgets)
