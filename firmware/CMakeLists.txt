# ESP-IDF project for the 4S BMS control board (ESP32-S3-WROOM-1).
#   idf.py set-target esp32s3
#   idf.py build flash monitor
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(bms_firmware)
