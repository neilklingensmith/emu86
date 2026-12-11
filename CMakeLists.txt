cmake_minimum_required(VERSION 3.20)
project(emu86 VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

find_program(NASM_EXECUTABLE nasm REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# ---------------------------------------------------------------- BIOS ROM
set(BIOS_DIR ${CMAKE_CURRENT_BINARY_DIR}/bios)
file(MAKE_DIRECTORY ${BIOS_DIR})
add_custom_command(
  OUTPUT ${BIOS_DIR}/bios.bin ${BIOS_DIR}/bios.lst ${BIOS_DIR}/bios.map
  COMMAND ${NASM_EXECUTABLE} -f bin -I ${CMAKE_CURRENT_SOURCE_DIR}/data/
          --before "[map all ${BIOS_DIR}/bios.map]"
          -l ${BIOS_DIR}/bios.lst -o ${BIOS_DIR}/bios.bin
          ${CMAKE_CURRENT_SOURCE_DIR}/bios/bios.asm
  DEPENDS bios/bios.asm data/font8x8.bin
  COMMENT "Assembling the BIOS")
add_custom_command(
  OUTPUT ${BIOS_DIR}/bios_rom.cpp
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/bin2c.py
          ${BIOS_DIR}/bios_rom.cpp ${BIOS_DIR}/bios.bin
          ${CMAKE_CURRENT_SOURCE_DIR}/bios/bios.asm ${BIOS_DIR}/bios.lst ${BIOS_DIR}/bios.map
  DEPENDS ${BIOS_DIR}/bios.bin ${BIOS_DIR}/bios.lst ${BIOS_DIR}/bios.map tools/bin2c.py
  COMMENT "Embedding the BIOS")

# ---------------------------------------------------------------- core library
add_library(emu86core STATIC
  src/core/cpu.cpp src/core/devices.cpp src/core/machine.cpp src/core/disasm.cpp
  src/core/sourcemap.cpp src/core/debugger.cpp src/core/assembler.cpp
  ${BIOS_DIR}/bios_rom.cpp)
target_include_directories(emu86core PUBLIC src/core)

# headless runner (also used by the tests)
add_executable(emu86-run src/run/main.cpp)
target_link_libraries(emu86-run emu86core)

# ---------------------------------------------------------------- GUI
find_package(Qt6 COMPONENTS Widgets Network)
if(Qt6_FOUND)
  set(CMAKE_AUTOMOC ON)
  set(CMAKE_AUTORCC ON)
  add_library(emu86gui STATIC src/common/asmhighlighter.cpp src/common/codeeditor.cpp src/common/paths.cpp)
  target_include_directories(emu86gui PUBLIC src/common)
  target_link_libraries(emu86gui PUBLIC Qt6::Widgets emu86core)
  target_compile_definitions(emu86gui PRIVATE EMU86_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

  add_executable(emu86 src/emu/main.cpp src/emu/mainwindow.cpp src/emu/screenwidget.cpp
                       src/emu/views.cpp src/emu/session.cpp src/emu/emu86.qrc)
  target_link_libraries(emu86 emu86gui Qt6::Network)

  add_executable(emu86-ide src/ide/main.cpp src/ide/idewindow.cpp)
  target_link_libraries(emu86-ide emu86gui Qt6::Network)
  install(TARGETS emu86 emu86-ide)
else()
  message(WARNING "Qt6 not found: only the headless emu86-run will be built")
endif()

install(TARGETS emu86-run)
install(DIRECTORY examples/ DESTINATION share/emu86/examples)

# ---------------------------------------------------------------- tests
enable_testing()
add_subdirectory(tests)
