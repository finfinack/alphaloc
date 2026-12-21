cmake_minimum_required(VERSION 3.16.0)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# When a paired camera reports a missing key, NimBLE would pair again without
# asking. ble_client.c decides whether that is allowed. There is no Kconfig option.
idf_build_set_property(COMPILE_DEFINITIONS "MYNEWT_VAL_BLE_RESTART_PAIR=0" APPEND)
project(alphaloc)
