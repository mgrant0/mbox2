# ASIO driver for a full-size Mbox 2 on Avid's own firmware, and its test host, and the virtual USB device:
#   cmake -S src/mbox2full -B build-full && cmake --build build-full --config Release
# src/asio holds the COM shell, log and test host taken unchanged or nearly so from the Mini's driver; names, driver and
# engine are in asio/ here.
cmake_minimum_required(VERSION 3.20)
project(mbox2full LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(/W4 /permissive- /utf-8)

get_filename_component(REPO ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
include_directories(${CMAKE_CURRENT_SOURCE_DIR} ${REPO}/src ${REPO}/third_party/asiosdk/common)
add_compile_definitions(UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(mbox2fullasio SHARED ${REPO}/src/asio/dll.cpp ${REPO}/src/asio/log.cpp
  asio/driver.cpp asio/link.cpp mbox2fullasio.def)
target_compile_definitions(mbox2fullasio PRIVATE WIN32_LEAN_AND_MEAN)
target_link_libraries(mbox2fullasio PRIVATE ole32 avrt winmm shell32 advapi32 user32)

# The virtual USB device (src/mbox2usb, see docs/mbox2-full/HANDOFF.md), on the same engine.
set(USB ${REPO}/src/mbox2usb)
add_library(mbox2usbparts OBJECT ${USB}/main.cpp ${USB}/auto.cpp ${USB}/server.cpp ${USB}/bridge.cpp ${USB}/share.cpp asio/engine.cpp ${REPO}/src/asio/log.cpp ${REPO}/src/mbox2probe/usb.cpp)
target_compile_definitions(mbox2usbparts PRIVATE WIN32_LEAN_AND_MEAN)
add_executable(mbox2usb)
add_executable(mbox2usbw WIN32)  # the installed one: the same without a console window
target_link_options(mbox2usbw PRIVATE /ENTRY:mainCRTStartup)
foreach(target mbox2usb mbox2usbw)
  target_link_libraries(${target} PRIVATE mbox2usbparts ws2_32 avrt winmm shell32 advapi32 setupapi cfgmgr32 ole32 powrprof)
endforeach()

add_executable(asiotest ${REPO}/src/asio/asiotest.cpp)
target_link_libraries(asiotest PRIVATE ole32)

add_executable(resampletest ${USB}/resampletest.cpp)

add_executable(sharetest ${USB}/sharetest.cpp ${USB}/share.cpp asio/link.cpp ${REPO}/src/asio/log.cpp)
target_compile_definitions(sharetest PRIVATE MBOX2_SHARED_NAME=L"test")
target_link_libraries(sharetest PRIVATE avrt winmm shell32 advapi32 ole32)

add_executable(miditest miditest.cpp asio/midi_ports.cpp)
target_link_libraries(miditest PRIVATE winmm)

add_executable(winplay ${USB}/winplay.cpp)
target_link_libraries(winplay PRIVATE ole32 avrt)

add_executable(winrec ${USB}/winrec.cpp)
target_link_libraries(winrec PRIVATE ole32 avrt)
