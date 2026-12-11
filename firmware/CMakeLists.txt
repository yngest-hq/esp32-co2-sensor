# Copyright 2026 The yngest Authors
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
# The project is a solution on top of the yngest SDK: main/idf_component.yml pulls yngest/yngest
# from the ESP Component Registry, the same way your own copy does. The first `idf.py build`
# downloads it. Everything about the sensor lives in this project, the SDK only connects it.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32_co2_sensor)
