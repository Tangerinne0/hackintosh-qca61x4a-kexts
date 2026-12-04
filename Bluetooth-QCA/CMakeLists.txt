cmake_minimum_required(VERSION 3.20)
project(QCABluetoothFirmware LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CMake target provided for IDE indexing / clangd navigation (CLion, VS Code, Xcode)
# Actual Mach-O MH_KEXT_BUNDLE production builds run via `make kext` or `QCABluetoothFirmware.xcodeproj`.
add_library(QCABluetoothFirmware OBJECT
    QCABluetoothFirmware/QCALog.hpp
    QCABluetoothFirmware/QCAProtocol.hpp
    QCABluetoothFirmware/QCAFirmwareStore.hpp
    QCABluetoothFirmware/QCAFirmwareStore.cpp
    QCABluetoothFirmware/QCARomeUSBController.hpp
    QCABluetoothFirmware/QCARomeUSBController.cpp
    QCABluetoothFirmware/QCABluetoothFirmware.hpp
    QCABluetoothFirmware/QCABluetoothFirmware.cpp
    QCABluetoothFirmware/kmod_info.c
)

target_include_directories(QCABluetoothFirmware PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/QCABluetoothFirmware
    ${CMAKE_CURRENT_SOURCE_DIR}/MacKernelSDK/Headers
)

target_compile_definitions(QCABluetoothFirmware PRIVATE
    KERNEL
    KERNEL_PRIVATE
    DRIVER_PRIVATE
    APPLE
    NeXT
    QCA_ALLOW_EMPTY_FW_FOR_SYNTAX_CHECK
)
