add_executable(disasm_tool disasm/disasm_tool.cpp)
target_link_libraries(disasm_tool emu86core)
find_program(NDISASM ndisasm)
if(NDISASM)
  add_test(NAME disasm_vs_ndisasm
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/disasm/compare_ndisasm.py
                   $<TARGET_FILE:disasm_tool> 3000)
endif()

add_test(NAME example_programs
         COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/programs/test_examples.py
                 $<TARGET_FILE:emu86-run> ${CMAKE_SOURCE_DIR}/examples)

find_program(QEMU_I386 qemu-system-i386)
if(QEMU_I386)
  add_test(NAME cpu_vs_qemu
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/cpu/cputest.py
                   $<TARGET_FILE:emu86-run> --seed 1 --runs 4 --count 380 --qemu ${QEMU_I386})
endif()
