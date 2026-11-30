cmake_minimum_required(VERSION 3.10)
project(QtCompat)

# Header only: what differs between the Qt versions MultiMC builds with (see QtCompat.h)
add_library(QtCompat INTERFACE)
target_include_directories(QtCompat INTERFACE include)
