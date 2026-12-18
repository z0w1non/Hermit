cmake_minimum_required(VERSION 3.20)
project(HermitConsumer LANGUAGES CXX)

find_package(Hermit CONFIG REQUIRED)
add_executable(hermit_consumer main.cpp)
target_link_libraries(hermit_consumer PRIVATE hermit::cpp)
