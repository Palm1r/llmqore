get_filename_component(SOURCE_PATH "${CURRENT_PORT_DIR}/../../.." ABSOLUTE)

if("qt" IN_LIST FEATURES)
    set(qt_option -DQT_VERSION_MAJOR=6)
endif()

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        ${qt_option}
        -DLLMQORE_INSTALL=ON
        -DLLMQORE_BUILD_TESTS=OFF
        -DLLMQORE_BUILD_EXAMPLES=OFF
        -DLLMQORE_BUILD_MCP_BRIDGE=OFF
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/LLMQore)
vcpkg_copy_pdbs()
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
