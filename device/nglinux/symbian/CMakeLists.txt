cmake_minimum_required(VERSION 3.10)
project(hello CXX)
# With the N-Gage toolchain: cmake -G Ninja -B out -DCMAKE_TOOLCHAIN_FILE=$NGAGESDK/cmake/ngage-toolchain.cmake
add_executable(hello hello.cpp)
target_link_options(hello PRIVATE "SHELL:-s UID1=0x1000007a" "SHELL:-s UID2=0x100039ce" "SHELL:-s UID3=0x1000c55f")
target_link_libraries(hello euser)
